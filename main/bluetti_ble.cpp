// BLE client — see bluetti_ble.h.
//
// Scans continuously; every BLUETTI found (service FF00, or a BLUETTI model
// name: AORA/BLUETTI/Elite/Apex, or AC/EB/EP/PR + digits e.g. AC60, EB3A)
// that isn't already connected is given a free Link slot and connected. Per
// link: exchange MTU, discover FF00/FF01(notify)/FF02(write), subscribe, run
// the bluetti_crypto V2 handshake, then a poll task reads Modbus registers
// (encrypted) and fills that slot's live snapshot.
#include "bluetti_ble.h"

#include <cstring>
#include <cstdio>
#include <cctype>
#include <cstdarg>
#include "esp_timer.h"
#include <string>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_att.h"
#include "host/ble_uuid.h"

#include "bluetti_crypto.h"
#include "bluetti_modbus.h"

#include "nvs.h"
#include "esp_timer.h"
#include <cctype>

static const char *T = "bluetti_ble";
using bluetti::Bytes;

static const ble_uuid16_t UUID_SVC = BLE_UUID16_INIT(0xFF00);
static const ble_uuid16_t UUID_NOTIFY = BLE_UUID16_INIT(0xFF01);
static const ble_uuid16_t UUID_WRITE = BLE_UUID16_INIT(0xFF02);
static const ble_uuid16_t UUID_CCCD = BLE_UUID16_INIT(0x2902);

// ---- in-RAM connection log, served by the web page (no SD writes from the BLE task) ----
static char s_clog[4096];
static size_t s_clen = 0;
static SemaphoreHandle_t s_clog_mtx = nullptr;
static void conn_log(const char *fmt, ...) {
  if (!s_clog_mtx) return;
  char line[200];
  uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000);
  int p = snprintf(line, sizeof line, "%u.%03u  ", (unsigned)(ms / 1000), (unsigned)(ms % 1000));
  if (p < 0 || p >= (int)sizeof(line)) p = 0;
  va_list ap;
  va_start(ap, fmt);
  int q = vsnprintf(line + p, sizeof(line) - p - 2, fmt, ap);
  va_end(ap);
  if (q < 0) return;
  p += q;
  if (p > (int)sizeof(line) - 2) p = sizeof(line) - 2;
  line[p++] = '\n';
  line[p] = 0;
  xSemaphoreTake(s_clog_mtx, portMAX_DELAY);
  if (s_clen + (size_t)p >= sizeof s_clog) {  // full: keep the most recent half (recent attempts survive)
    size_t keep = sizeof(s_clog) / 2;
    if (s_clen > keep) { memmove(s_clog, s_clog + (s_clen - keep), keep); s_clen = keep; }
    else s_clen = 0;
    s_clog[s_clen] = 0;
  }
  if (s_clen + (size_t)p < sizeof s_clog) { memcpy(s_clog + s_clen, line, p); s_clen += p; s_clog[s_clen] = 0; }
  xSemaphoreGive(s_clog_mtx);
}
int bluetti_ble_conn_log(char *out, int maxn) {
  if (!out || maxn <= 0) return 0;
  if (!s_clog_mtx) { out[0] = 0; return 0; }
  xSemaphoreTake(s_clog_mtx, portMAX_DELAY);
  int n = (int)s_clen;
  if (n > maxn - 1) n = maxn - 1;
  memcpy(out, s_clog, n);
  out[n] = 0;
  xSemaphoreGive(s_clog_mtx);
  return n;
}

static const uint16_t REG_LED = 2007, REG_AC = 2011, REG_DC = 2012;

struct Frame {
  uint16_t len;
  uint8_t data[300];
};
struct Cmd {
  uint16_t reg, val;
};

// one BLUETTI connection
struct Link {
  bool in_use;
  uint16_t conn;
  ble_addr_t addr;
  uint16_t notify_h, write_h, cccd_h, svc_start, svc_end;
  BluettiCrypto *crypto;
  SemaphoreHandle_t crypto_lock;
  bool handshake_done, session_has_data;
  bool encrypted;       // true = V2 crypto session; false = V1 plaintext Modbus
  bool plain_tried;     // V1 plaintext probe already attempted this connection
  int64_t sub_us;       // esp_timer time at subscribe, 0 = not subscribed yet
  uint16_t rawlen;      // bytes buffered in rawbuf (V1 plaintext reassembly)
  uint8_t rawbuf[320];
  QueueHandle_t resp_q;
  QueueHandle_t cmd_q;
  SemaphoreHandle_t live_lock;
  bluetti_live_t live;
  volatile bool dirty;
};

static Link L[BLUETTI_MAX_UNITS];
static uint8_t s_own_addr_type = 0;
static volatile bool s_scanning = false;
static volatile bool s_connecting = false;  // one connect attempt at a time
static SemaphoreHandle_t s_wake = nullptr;   // wakes the poll loop when a cmd is queued

// ---- registered slots (persisted) + nearby scan list ----
struct Slot {
  bool valid;
  uint8_t mac[6];
  uint8_t type;
  char name[24];   // cleaned model name
  int capWh;       // rated capacity, 0 = default by model
  int sbAC, sbDC;  // standby watts while AC / DC is on
  int expWh;       // expansion-battery capacity Wh (0 = none); kept LAST for NVS back-compat
};
static Slot slots[BLUETTI_MAX_UNITS];

struct Nearby {
  uint8_t mac[6];
  uint8_t type;
  char name[24];
  int rssi;
  int64_t seen;
};
#define NEARBY_MAX 12
static Nearby nearby[NEARBY_MAX];
static int nearby_n = 0;
static SemaphoreHandle_t s_reg_lock = nullptr;  // guards slots[] and nearby[]

// "AORA300xxxxxxxxxxxxx" -> "AORA300" (strip a trailing 13-digit serial)
static void model_of(const char *in, char *out, int n) {
  char t[32] = {0};
  int len = 0;
  for (; in && in[len] && len < 31; len++) t[len] = in[len];
  if (len > 13) {
    bool dig = true;
    for (int i = len - 13; i < len; i++)
      if (!isdigit((unsigned char)t[i])) dig = false;
    if (dig) len -= 13;
  }
  while (len > 0 && t[len - 1] == ' ') len--;
  t[len] = 0;
  snprintf(out, n, "%s", t);
}

static void save_slots(void) {
  nvs_handle_t h;
  if (nvs_open("btslots", NVS_READWRITE, &h) != ESP_OK) return;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    char k[8];
    snprintf(k, sizeof(k), "s%d", i);
    nvs_set_blob(h, k, &slots[i], sizeof(Slot));
  }
  nvs_commit(h);
  nvs_close(h);
}
static void load_slots(void) {
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) slots[i].valid = false;
  nvs_handle_t h;
  if (nvs_open("btslots", NVS_READONLY, &h) != ESP_OK) return;
  const size_t OLD = sizeof(Slot) - sizeof(int);  // layout from before expWh was appended
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    char k[8];
    snprintf(k, sizeof(k), "s%d", i);
    Slot tmp;
    memset(&tmp, 0, sizeof(tmp));  // an old-format blob lacks expWh -> leaves it 0
    size_t sz = sizeof(Slot);
    if (nvs_get_blob(h, k, &tmp, &sz) == ESP_OK && (sz == sizeof(Slot) || sz == OLD))
      slots[i] = tmp;
    else
      slots[i].valid = false;
  }
  nvs_close(h);
}
static int slot_of(const uint8_t *mac) {
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (slots[i].valid && memcmp(slots[i].mac, mac, 6) == 0) return i;
  return -1;
}
static void nearby_update(const uint8_t *mac, uint8_t type, const char *name, int rssi) {
  int64_t now = esp_timer_get_time();
  for (int i = 0; i < nearby_n; i++) {
    if (memcmp(nearby[i].mac, mac, 6) == 0) {
      nearby[i].rssi = rssi;
      nearby[i].seen = now;
      if (name && name[0]) snprintf(nearby[i].name, sizeof(nearby[i].name), "%s", name);
      return;
    }
  }
  if (nearby_n < NEARBY_MAX) {
    Nearby &x = nearby[nearby_n++];
    memcpy(x.mac, mac, 6);
    x.type = type;
    x.rssi = rssi;
    x.seen = now;
    x.name[0] = 0;
    if (name && name[0]) snprintf(x.name, sizeof(x.name), "%s", name);
  }
}

// ---- public accessors ----
int bluetti_ble_unit_count(void) {  // number of registered slots
  int n = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (slots[i].valid) n++;
  return n;
}
void bluetti_ble_get_live(int idx, bluetti_live_t *out) {
  // live_lock is NULL until bluetti_ble_start() runs; the UI draws before then.
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].live_lock) {
    memset(out, 0, sizeof(*out));
    out->tempC = -100;
    return;
  }
  xSemaphoreTake(L[idx].live_lock, portMAX_DELAY);
  *out = L[idx].live;
  xSemaphoreGive(L[idx].live_lock);
  // present reflects registration, not the live connection; show the stored
  // name until the first poll fills in the model.
  out->present = slots[idx].valid;
  if (out->model[0] == 0 && slots[idx].valid && slots[idx].name[0]) {
    snprintf(out->model, sizeof(out->model), "%s", slots[idx].name);
  }
}
bool bluetti_ble_dirty_take(int idx) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS) return false;
  bool d = L[idx].dirty;
  L[idx].dirty = false;
  return d;
}
void bluetti_ble_set_output(int idx, int which, bool on) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].cmd_q) return;
  Cmd c;
  c.reg = which == 0 ? REG_AC : which == 1 ? REG_DC : REG_LED;
  c.val = on ? 1 : 0;
  xQueueSend(L[idx].cmd_q, &c, 0);
  if (s_wake) xSemaphoreGive(s_wake);  // act now, don't wait for the next poll
}
void bluetti_ble_set_led_mode(int idx, int mode) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].cmd_q) return;
  if (mode < 0) mode = 0;
  if (mode > 3) mode = 3;
  Cmd c;
  c.reg = REG_LED;
  c.val = (uint16_t)mode;
  xQueueSend(L[idx].cmd_q, &c, 0);
  if (s_wake) xSemaphoreGive(s_wake);
}
bool bluetti_ble_get_mac(int idx, char *buf, int n) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].in_use) {
    if (n > 0) buf[0] = 0;
    return false;
  }
  const uint8_t *a = L[idx].addr.val;
  snprintf(buf, n, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
  return true;
}
void bluetti_ble_disconnect(int idx) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS) return;
  if (L[idx].in_use && L[idx].conn != BLE_HS_CONN_HANDLE_NONE)
    ble_gap_terminate(L[idx].conn, BLE_ERR_REM_USER_CONN_TERM);
}

// ---- helpers ----
static void set_live(Link &lk, bool connected, bool handshaking) {
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  lk.live.present = lk.in_use;
  lk.live.connected = connected;
  lk.live.handshaking = handshaking;
  xSemaphoreGive(lk.live_lock);
  lk.dirty = true;
}
static Link *link_for_conn(uint16_t conn) {
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (L[i].in_use && L[i].conn == conn) return &L[i];
  return nullptr;
}
static void free_link(Link &lk) {
  lk.in_use = false;
  lk.conn = BLE_HS_CONN_HANDLE_NONE;
  lk.handshake_done = false;
  Frame junk;
  while (xQueueReceive(lk.resp_q, &junk, 0) == pdTRUE) {}
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  memset(&lk.live, 0, sizeof(lk.live));
  lk.live.tempC = -100;
  xSemaphoreGive(lk.live_lock);
  lk.dirty = true;
}
// Connect registered slot i to the advertising address (L[i] serves slot i).
static int conn_gap_event(struct ble_gap_event *event, void *arg);
static void maybe_scan(void);
static void connect_slot(int i, const ble_addr_t *addr) {
  Link &lk = L[i];
  lk.in_use = true;
  lk.addr = *addr;
  lk.conn = BLE_HS_CONN_HANDLE_NONE;
  lk.notify_h = lk.write_h = lk.cccd_h = lk.svc_start = lk.svc_end = 0;
  lk.handshake_done = false;
  lk.session_has_data = false;
  lk.encrypted = true;
  lk.plain_tried = false;
  lk.sub_us = 0;
  lk.rawlen = 0;
  xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
  lk.crypto->reset();
  xSemaphoreGive(lk.crypto_lock);
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  memset(&lk.live, 0, sizeof(lk.live));
  lk.live.tempC = -100;
  xSemaphoreGive(lk.live_lock);
  set_live(lk, false, true);
  s_connecting = true;
  ble_gap_disc_cancel();
  s_scanning = false;
  ble_addr_t a = *addr;
  const uint8_t *m = a.val;
  ESP_LOGI(T, "slot %d: connecting %02x:%02x:%02x:%02x:%02x:%02x", i, m[5], m[4], m[3], m[2], m[1], m[0]);
  conn_log("==== connect: slot %d [%s]  %02x:%02x:%02x:%02x:%02x:%02x", i, slots[i].name, m[5], m[4], m[3], m[2], m[1], m[0]);
  int rc = ble_gap_connect(s_own_addr_type, &a, 30000, NULL, conn_gap_event, &lk);
  if (rc != 0) {
    ESP_LOGE(T, "connect start failed rc=%d", rc);
    free_link(lk);
    s_connecting = false;
    maybe_scan();
  }
}

static int write_chr(Link &lk, const uint8_t *data, uint16_t len) {
  if (lk.conn == BLE_HS_CONN_HANDLE_NONE || !lk.write_h) return BLE_HS_ENOTCONN;
  return ble_gattc_write_no_rsp_flat(lk.conn, lk.write_h, data, len);
}

// ---- scan ----
static int scan_gap_event(struct ble_gap_event *event, void *arg);
static int conn_gap_event(struct ble_gap_event *event, void *arg);

static void start_scan(void) {
  ble_hs_id_infer_auto(0, &s_own_addr_type);
  struct ble_gap_disc_params p;
  memset(&p, 0, sizeof(p));
  p.passive = 0;
  // no duplicate filter: a device registered after its first advert must still
  // get fresh adverts so connect_slot() can fire.
  p.filter_duplicates = 0;
  int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &p, scan_gap_event, NULL);
  s_scanning = (rc == 0);
  if (rc != 0) ESP_LOGE(T, "scan start failed rc=%d", rc);
}
static void maybe_scan(void) {
  // keep scanning to refresh the nearby list and reconnect registered slots
  if (!s_scanning && !s_connecting) start_scan();
}

static bool starts_ci(const char *s, const char *p) {
  for (; *p; s++, p++)
    if (std::tolower((unsigned char)*s) != std::tolower((unsigned char)*p)) return false;
  return true;
}

// Recognize a BLUETTI power station by its advertised name. BLUETTI names are a
// model code followed by a numeric serial (e.g. AC60xxxxxxxx, AC180xxxx, EB3Axxxx,
// EP500xxxx, PR30xxxx), plus the AORA series and the Elite / Apex lines.
static bool looks_like_bluetti(const char *n) {
  if (!n || !n[0]) return false;
  if (std::strstr(n, "AORA") || std::strstr(n, "BLUETTI")) return true;
  if (starts_ci(n, "ELITE") || starts_ci(n, "APEX")) return true;
  static const char *pfx[] = {"AC", "EB", "EP", "PR"};
  for (const char *p : pfx) {
    size_t l = std::strlen(p);
    if (starts_ci(n, p) && std::isdigit((unsigned char)n[l])) return true;  // e.g. AC60, EB3A
  }
  return false;
}

// True if the advert is a BLUETTI; if so, copies its advertised name into out.
static bool adv_bluetti_name(const struct ble_gap_disc_desc *d, char *out, int outn) {
  if (out && outn > 0) out[0] = 0;
  struct ble_hs_adv_fields f;
  if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0) return false;
  char n[32] = {0};
  if (f.name && f.name_len > 0) {
    int k = f.name_len < 31 ? f.name_len : 31;
    memcpy(n, f.name, k);
  }
  bool is = false;
  for (int i = 0; i < f.num_uuids16; i++)
    if (f.uuids16[i].value == 0xFF00) is = true;
  if (!is && looks_like_bluetti(n)) is = true;
  // Manufacturer data company ID 0x424C ("BL") — every BLUETTI advertises it.
  if (!is && n[0] && f.mfg_data && f.mfg_data_len >= 2 &&
      f.mfg_data[0] == 0x4C && f.mfg_data[1] == 0x42)
    is = true;
  if (is && out && outn > 0) snprintf(out, outn, "%s", n);
  return is;
}

// ---- per-link GATT discovery ----
static int on_subscribed(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg) {
  ESP_LOGI(T, "[conn %u] subscribed (status=%d) — waiting for challenge", conn, err->status);
  conn_log("subscribed (status=%d) — waiting for crypto challenge", err->status);
  Link *lk = (Link *)arg;
  if (lk) lk->sub_us = esp_timer_get_time();
  return 0;
}
static int on_dsc(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg) {
  Link *lk = (Link *)arg;
  if (err->status == 0 && dsc && !lk->cccd_h && ble_uuid_cmp(&dsc->uuid.u, &UUID_CCCD.u) == 0)
    lk->cccd_h = dsc->handle;
  if (err->status == BLE_HS_EDONE) {
    if (lk->cccd_h) {
      uint8_t v[2] = {0x01, 0x00};
      ble_gattc_write_flat(conn, lk->cccd_h, v, sizeof(v), on_subscribed, lk);
    } else {
      ESP_LOGE(T, "[conn %u] no CCCD on FF01", conn);
      conn_log("ERROR: no CCCD (0x2902) on FF01 — cannot subscribe");
    }
  }
  return 0;
}
static int on_chr(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg) {
  Link *lk = (Link *)arg;
  if (err->status == 0 && chr) {
    if (ble_uuid_cmp(&chr->uuid.u, &UUID_NOTIFY.u) == 0) lk->notify_h = chr->val_handle;
    else if (ble_uuid_cmp(&chr->uuid.u, &UUID_WRITE.u) == 0) lk->write_h = chr->val_handle;
  }
  if (err->status == BLE_HS_EDONE) {
    if (lk->notify_h && lk->write_h) {
      uint16_t dend = (lk->write_h > lk->notify_h) ? (lk->write_h - 1) : lk->svc_end;
      conn_log("FF01(notify)+FF02(write) found — reading descriptors");
      ble_gattc_disc_all_dscs(conn, lk->notify_h, dend, on_dsc, lk);
    } else {
      ESP_LOGE(T, "[conn %u] FF01/FF02 not found", conn);
      conn_log("ERROR: FF01/FF02 characteristics not found (notify=%u write=%u) — AC60 may use different UUIDs", lk->notify_h, lk->write_h);
    }
  }
  return 0;
}
static int on_svc(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg) {
  Link *lk = (Link *)arg;
  if (err->status == 0 && svc) {  // svc is NULL on the final (EDONE) callback
    lk->svc_start = svc->start_handle;
    lk->svc_end = svc->end_handle;
  }
  if (err->status == BLE_HS_EDONE) {
    if (lk->svc_end) {
      conn_log("service FF00 found (handles %u-%u) — discovering characteristics", lk->svc_start, lk->svc_end);
      ble_gattc_disc_all_chrs(conn, lk->svc_start ? lk->svc_start : 1, lk->svc_end, on_chr, lk);
    } else {
      ESP_LOGE(T, "[conn %u] service FF00 not found", conn);
      conn_log("ERROR: service FF00 not found on this device");
    }
  }
  return 0;
}
static int on_mtu(uint16_t conn, const struct ble_gatt_error *err, uint16_t mtu, void *arg) {
  Link *lk = (Link *)arg;
  ESP_LOGI(T, "[conn %u] MTU=%u — discovering services", conn, mtu);
  conn_log("MTU=%u — discovering services", mtu);
  ble_gattc_disc_svc_by_uuid(conn, &UUID_SVC.u, on_svc, lk);
  return 0;
}

// ---- notifications ----
static void handle_notify(Link &lk, const uint8_t *data, uint16_t len) {
  if (!lk.encrypted) {  // V1 plaintext: reassemble raw Modbus frames into resp_q
    if ((size_t)lk.rawlen + len > sizeof(lk.rawbuf)) lk.rawlen = 0;  // overflow: resync
    memcpy(lk.rawbuf + lk.rawlen, data, len);
    lk.rawlen += len;
    while (lk.rawlen >= 1 && lk.rawbuf[0] != 0x01)  // drop stray bytes before a frame start
      memmove(lk.rawbuf, lk.rawbuf + 1, --lk.rawlen);
    for (;;) {
      if (lk.rawlen < 3) break;
      size_t expected = (lk.rawbuf[1] & 0x80) ? 5 : (size_t)3 + lk.rawbuf[2] + 2;
      if (lk.rawlen < expected) break;
      Frame f;
      f.len = expected < sizeof(f.data) ? expected : sizeof(f.data);
      memcpy(f.data, lk.rawbuf, f.len);
      lk.session_has_data = true;
      xQueueSend(lk.resp_q, &f, 0);
      memmove(lk.rawbuf, lk.rawbuf + expected, lk.rawlen - expected);
      lk.rawlen -= expected;
    }
    return;
  }
  Bytes out;
  xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
  BluettiCrypto::Result r = lk.crypto->feed(data, len, out);
  xSemaphoreGive(lk.crypto_lock);
  switch (r) {
    case BluettiCrypto::Result::Reply:
      write_chr(lk, out.data(), out.size());
      break;
    case BluettiCrypto::Result::Ready:
      ESP_LOGI(T, "[conn %u] handshake complete", lk.conn);
      conn_log("crypto handshake complete — session secured, polling");
      lk.handshake_done = true;
      set_live(lk, true, false);
      break;
    case BluettiCrypto::Result::Data: {
      Frame f;
      f.len = out.size() < sizeof(f.data) ? out.size() : sizeof(f.data);
      memcpy(f.data, out.data(), f.len);
      lk.session_has_data = true;
      xQueueSend(lk.resp_q, &f, 0);
      break;
    }
    case BluettiCrypto::Result::Error:
      ESP_LOGW(T, "[conn %u] handshake/decrypt error", lk.conn);
      ble_gap_terminate(lk.conn, BLE_ERR_REM_USER_CONN_TERM);
      break;
    default:
      break;
  }
}

// ---- one encrypted transaction ----
static uint32_t s_resp_ms = 3000;  // reply timeout; the register survey shortens it
static bool transact(Link &lk, const Bytes &req, Bytes &frame) {
  Frame junk;
  while (xQueueReceive(lk.resp_q, &junk, 0) == pdTRUE) {}
  Bytes tx;
  if (lk.encrypted) {
    xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
    lk.crypto->clearBuffer();
    tx = lk.crypto->encrypt(req);
    xSemaphoreGive(lk.crypto_lock);
  } else {
    lk.rawlen = 0;  // drop any stale partial frame before a new request
    tx = req;
  }
  if (write_chr(lk, tx.data(), tx.size()) != 0) return false;

  TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(s_resp_ms);
  for (;;) {
    TickType_t now = xTaskGetTickCount();
    if (now >= deadline) return false;
    Frame f;
    if (xQueueReceive(lk.resp_q, &f, deadline - now) != pdTRUE) return false;
    frame.assign(f.data, f.data + f.len);
    if (frame.size() >= 5 && frame[0] == req[0] && (frame[1] & 0x7f) == req[1]) return true;
  }
}
static bool read_regs(Link &lk, uint16_t addr, uint16_t count, Bytes &payload) {
  Bytes frame;
  if (!transact(lk, bluetti::buildRead(addr, count), frame)) return false;
  return bluetti::parseRead(frame, count, payload);
}
static bool write_reg(Link &lk, uint16_t addr, uint16_t value) {
  Bytes frame;
  if (!transact(lk, bluetti::buildWrite(addr, value), frame)) return false;
  return bluetti::parseWrite(frame, value);
}

static void poll_one(Link &lk, TickType_t &pack_at) {
  Cmd c;
  while (xQueueReceive(lk.cmd_q, &c, 0) == pdTRUE) write_reg(lk, c.reg, c.val);

  Bytes a, b, e, d;
  bool okA = read_regs(lk, 100, 20, a);
  bool okB = okA && read_regs(lk, 140, 8, b);
  bool okC = okA && read_regs(lk, REG_LED, 6, e);
  bool okD = false;
  if (okA && (pack_at == 0 || xTaskGetTickCount() - pack_at > pdMS_TO_TICKS(60000))) {
    pack_at = xTaskGetTickCount();
    okD = read_regs(lk, 6005, 5, d);
  }
  if (!okA) { ESP_LOGW(T, "[conn %u] poll failed", lk.conn); return; }

  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  std::string m = bluetti::swapString(a, (110 - 100) * 2, 12);
  if (!m.empty()) snprintf(lk.live.model, sizeof(lk.live.model), "%s", m.c_str());
  lk.live.packV = bluetti::u16(a, 100, 100);
  lk.live.packI = (int16_t)bluetti::u16(a, 100, 101);
  lk.live.soc = bluetti::u16(a, 100, 102);
  lk.live.chgState = bluetti::u16(a, 100, 103);
  lk.live.minFull = bluetti::u16(a, 100, 104);
  lk.live.minEmpty = bluetti::u16(a, 100, 105);
  if (okB) {
    lk.live.dcOut = bluetti::u16(b, 140, 140);
    lk.live.acOut = bluetti::u16(b, 140, 142);
    lk.live.dcIn = bluetti::u16(b, 140, 144);
    lk.live.acIn = bluetti::u16(b, 140, 146);
  }
  if (okC) {
    int lm = (int)bluetti::u16(e, REG_LED, REG_LED);
    lk.live.ledMode = (lm >= 0 && lm <= 3) ? lm : 0;
    lk.live.ledOn = lk.live.ledMode != 0;
    lk.live.acOn = bluetti::u16(e, REG_LED, REG_AC) != 0;
    lk.live.dcOn = bluetti::u16(e, REG_LED, REG_DC) != 0;
  }
  if (okD) {
    int traw = bluetti::u16(d, 6005, 6007);
    if (traw < 1 || traw > 120) {  // AORA30mini (and others) report temp at 6305, not 6007
      Bytes t;
      if (read_regs(lk, 6300, 6, t)) traw = bluetti::u16(t, 6300, 6305);
    }
    lk.live.tempC = (traw >= 1 && traw <= 120) ? traw - 41 : -100;
  }
  int soc = lk.live.soc, ai = lk.live.acIn, ao = lk.live.acOut;
  xSemaphoreGive(lk.live_lock);
  lk.dirty = true;
  ESP_LOGI(T, "[conn %u] poll ok: SOC=%d%% AC in/out=%d/%d", lk.conn, soc, ai, ao);
}

// ---- register survey (read-only) ----
// Reads every holding register 0-7999 of one station with function 0x03 and
// saves the ones that answer to /sdcard/REGDUMPn.TXT (n = unit number), so the
// register map of an unknown model can be collected without a PC: the file is
// then downloaded from http://bluetti.local/sd or taken off the card.
// Same line format as the CoreS3 serial dump: "R<first register>: v v v ...".
static const uint16_t DUMP_END = 8000, DUMP_BLOCK = 20, DUMP_SUB = 5;
static volatile int s_dump_req = -1;     // slot waiting to be surveyed, -1 = none
static volatile bool s_dump_stop = false;
static volatile int s_dump_state = 0;    // 0 idle, 1 running, 2 done, 3 SD error, 4 stopped / link lost
static volatile int s_dump_pct = 0;

static bool link_live(const Link &lk) {
  return lk.in_use && lk.handshake_done && lk.conn != BLE_HS_CONN_HANDLE_NONE;
}
static void dump_line(FILE *f, uint16_t addr, const Bytes &p) {
  fprintf(f, "R%u:", (unsigned)addr);
  for (size_t i = 0; i + 1 < p.size(); i += 2) fprintf(f, " %u", (unsigned)((p[i] << 8) | p[i + 1]));
  fprintf(f, "\n");
}
static void do_dump(int idx) {
  Link &lk = L[idx];
  char fn[40];
  snprintf(fn, sizeof(fn), "/sdcard/REGDUMP%d.TXT", idx + 1);
  FILE *f = fopen(fn, "w");
  if (!f) {
    ESP_LOGW(T, "[dump] cannot create %s (no SD card?)", fn);
    s_dump_state = 3;
    return;
  }
  char model[24];
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  snprintf(model, sizeof(model), "%s", lk.live.model);
  xSemaphoreGive(lk.live_lock);
  fprintf(f, "==== DUMP No.%d %s ====\n", idx + 1, model);
  fprintf(f, "format: R<first register>: values (decimal) ...\n");
  ESP_LOGI(T, "[dump] No.%d %s -> %s", idx + 1, model, fn);

  s_resp_ms = 800;
  int okBlocks = 0;
  bool stopped = false;
  TickType_t t0 = xTaskGetTickCount();
  for (uint32_t a = 0; a < DUMP_END; a += DUMP_BLOCK) {
    s_dump_pct = (int)(a * 100 / DUMP_END);
    if (s_dump_stop || !link_live(lk)) { stopped = true; break; }
    Bytes p;
    TickType_t t = xTaskGetTickCount();
    if (read_regs(lk, (uint16_t)a, DUMP_BLOCK, p)) {
      dump_line(f, (uint16_t)a, p);
      okBlocks++;
    } else if (xTaskGetTickCount() - t > pdMS_TO_TICKS(500)) {
      vTaskDelay(pdMS_TO_TICKS(150));  // no answer at all: skip the block, let a late reply drain
    } else {
      // a quick refusal (exception) may mean only part of the block is valid
      for (uint32_t b = a; b < a + DUMP_BLOCK; b += DUMP_SUB) {
        Bytes q;
        if (read_regs(lk, (uint16_t)b, DUMP_SUB, q)) dump_line(f, (uint16_t)b, q);
      }
    }
    if ((a / DUMP_BLOCK) % 10 == 9) fflush(f);
  }
  s_resp_ms = 3000;
  unsigned secs = (unsigned)((xTaskGetTickCount() - t0) / configTICK_RATE_HZ);
  fprintf(f, "==== DUMP END No.%d: %d blocks, %u s%s ====\n", idx + 1, okBlocks, secs,
          stopped ? " (stopped before the end)" : "");
  fclose(f);
  ESP_LOGI(T, "[dump] end: %d blocks, %u s%s", okBlocks, secs, stopped ? " (stopped)" : "");
  s_dump_pct = stopped ? s_dump_pct : 100;
  s_dump_state = stopped ? 4 : 2;
}

bool bluetti_ble_dump_start(int idx) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || s_dump_state == 1) return false;
  if (!link_live(L[idx])) return false;
  s_dump_stop = false;
  s_dump_pct = 0;
  s_dump_state = 1;
  s_dump_req = idx;
  if (s_wake) xSemaphoreGive(s_wake);
  return true;
}
void bluetti_ble_dump_stop(void) { s_dump_stop = true; }
int bluetti_ble_dump_state(int *pct) {
  if (pct) *pct = s_dump_pct;
  return s_dump_state;
}

// A crypto challenge never arrived: the unit may be an older V1 (plaintext
// Modbus) model such as AC60/AC70/EB3A. Switch to plaintext and probe once; a
// structurally valid reply (register data or a Modbus exception) proves the
// channel is unencrypted, after which polling runs without crypto.
static bool try_plain_v1(Link &lk) {
  lk.plain_tried = true;
  lk.encrypted = false;
  lk.rawlen = 0;
  conn_log("no crypto challenge in 3s — trying V1 plaintext Modbus read");
  Bytes frame;
  if (transact(lk, bluetti::buildRead(100, 1), frame)) {
    lk.handshake_done = true;
    set_live(lk, true, false);
    conn_log("V1 plaintext reply (%u bytes) — unencrypted session open, polling", (unsigned)frame.size());
    return true;
  }
  lk.encrypted = true;  // no answer: revert so a late V2 challenge can still land
  lk.rawlen = 0;
  conn_log("no V1 plaintext reply — reverting to V2 handshake wait");
  return false;
}

static void poll_task(void *arg) {
  ESP_LOGI(T, "poll task started");
  TickType_t pack_at[BLUETTI_MAX_UNITS] = {0};
  for (;;) {
    int dq = s_dump_req;
    if (dq >= 0) {  // a register survey was requested: run it before the normal polling
      s_dump_req = -1;
      do_dump(dq);
    }
    bool any = false;
    for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
      Link &lk = L[i];
      if (!lk.in_use || lk.conn == BLE_HS_CONN_HANDLE_NONE) continue;
      if (!lk.handshake_done) {
        // No V2 challenge after 3s? Try an unencrypted (V1) Modbus read once.
        if (lk.encrypted && !lk.plain_tried && lk.sub_us != 0 &&
            esp_timer_get_time() - lk.sub_us > 3000000)
          try_plain_v1(lk);
        continue;
      }
      poll_one(lk, pack_at[i]);
      any = true;
    }
    // wake early when a control command is queued (AC/DC/LED), else poll on cadence
    if (s_wake) xSemaphoreTake(s_wake, pdMS_TO_TICKS(any ? 5000 : 500));
    else vTaskDelay(pdMS_TO_TICKS(any ? 5000 : 500));
  }
}

// ---- GAP events ----
static int conn_gap_event(struct ble_gap_event *event, void *arg) {
  Link *lk = (Link *)arg;
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      s_connecting = false;
      if (event->connect.status == 0) {
        lk->conn = event->connect.conn_handle;
        set_live(*lk, false, true);
        ESP_LOGI(T, "[conn %u] connected — exchanging MTU", lk->conn);
        conn_log("connected — exchanging MTU");
        ble_gattc_exchange_mtu(lk->conn, on_mtu, lk);
      } else {
        ESP_LOGW(T, "connect failed status=%d", event->connect.status);
        conn_log("ERROR: GAP connect failed (status=%d)", event->connect.status);
        free_link(*lk);
      }
      maybe_scan();
      return 0;
    case BLE_GAP_EVENT_DISCONNECT: {
      Link *dl = link_for_conn(event->disconnect.conn.conn_handle);
      if (dl) {
        ESP_LOGW(T, "[conn %u] disconnected (reason=%d)", dl->conn, event->disconnect.reason);
        conn_log("DISCONNECTED (reason=0x%02x=%d)%s", event->disconnect.reason, event->disconnect.reason,
                 dl->handshake_done ? "" : " — before handshake completed");
        free_link(*dl);
      }
      maybe_scan();
      return 0;
    }
    case BLE_GAP_EVENT_NOTIFY_RX: {
      Link *nl = link_for_conn(event->notify_rx.conn_handle);
      if (!nl || event->notify_rx.attr_handle != nl->notify_h) return 0;
      uint8_t buf[300];
      uint16_t len = 0;
      if (ble_hs_mbuf_to_flat(event->notify_rx.om, buf, sizeof(buf), &len) == 0)
        handle_notify(*nl, buf, len);
      return 0;
    }
    default:
      return 0;
  }
}

static int scan_gap_event(struct ble_gap_event *event, void *arg) {
  if (event->type != BLE_GAP_EVENT_DISC) return 0;
  char name[24] = {0};
  if (!adv_bluetti_name(&event->disc, name, sizeof(name))) return 0;

  const uint8_t *mac = event->disc.addr.val;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  nearby_update(mac, event->disc.addr.type, name, event->disc.rssi);
  int si = slot_of(mac);
  xSemaphoreGive(s_reg_lock);

  // only registered slots connect; skip if already connected/connecting
  if (si >= 0 && !L[si].in_use && !s_connecting)
    connect_slot(si, &event->disc.addr);
  return 0;
}

static void on_sync(void) {
  ble_hs_util_ensure_addr(0);
  ble_att_set_preferred_mtu(256);
  ESP_LOGI(T, "NimBLE synced with controller (C6 link OK)");
  start_scan();
}
static void on_reset(int reason) { ESP_LOGW(T, "NimBLE reset, reason=%d", reason); }

static void host_task(void *param) {
  ESP_LOGI(T, "NimBLE host task running");
  nimble_port_run();
  nimble_port_freertos_deinit();
}

// ---- registered-slot & nearby API ----
int bluetti_ble_nearby_count(void) {
  if (!s_reg_lock) return 0;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  int n = nearby_n;
  xSemaphoreGive(s_reg_lock);
  return n;
}
bool bluetti_ble_nearby_get(int i, char *mac, int macn, char *name, int namen, int *rssi, bool *registered) {
  if (!s_reg_lock) return false;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  if (i < 0 || i >= nearby_n) { xSemaphoreGive(s_reg_lock); return false; }
  const Nearby &x = nearby[i];
  if (mac) snprintf(mac, macn, "%02X:%02X:%02X:%02X:%02X:%02X", x.mac[5], x.mac[4], x.mac[3], x.mac[2], x.mac[1], x.mac[0]);
  if (name) { char m[24]; model_of(x.name, m, sizeof(m)); snprintf(name, namen, "%s", m[0] ? m : "BLUETTI"); }
  if (rssi) *rssi = x.rssi;
  if (registered) *registered = slot_of(x.mac) >= 0;
  xSemaphoreGive(s_reg_lock);
  return true;
}
int bluetti_ble_register_nearby(int i) {
  if (!s_reg_lock) return -1;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  if (i < 0 || i >= nearby_n) { xSemaphoreGive(s_reg_lock); return -1; }
  int ex = slot_of(nearby[i].mac);
  if (ex >= 0) { xSemaphoreGive(s_reg_lock); return ex; }
  int s = -1;
  for (int k = 0; k < BLUETTI_MAX_UNITS; k++)
    if (!slots[k].valid) { s = k; break; }
  if (s < 0) { xSemaphoreGive(s_reg_lock); return -1; }
  slots[s].valid = true;
  memcpy(slots[s].mac, nearby[i].mac, 6);
  slots[s].type = nearby[i].type;
  model_of(nearby[i].name, slots[s].name, sizeof(slots[s].name));
  slots[s].capWh = 0;
  slots[s].expWh = 0;
  slots[s].sbAC = 10;
  slots[s].sbDC = 5;
  save_slots();
  xSemaphoreGive(s_reg_lock);
  ESP_LOGI(T, "registered slot %d (%s)", s, slots[s].name);
  maybe_scan();  // picks the device up and connects it
  return s;
}
void bluetti_ble_unregister(int slot) {
  if (!s_reg_lock || slot < 0 || slot >= BLUETTI_MAX_UNITS) return;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  slots[slot].valid = false;
  slots[slot].name[0] = 0;
  memset(slots[slot].mac, 0, 6);
  save_slots();
  xSemaphoreGive(s_reg_lock);
  if (L[slot].in_use && L[slot].conn != BLE_HS_CONN_HANDLE_NONE)
    ble_gap_terminate(L[slot].conn, BLE_ERR_REM_USER_CONN_TERM);
  else if (L[slot].in_use)
    free_link(L[slot]);
}
bool bluetti_ble_slot_valid(int slot) {
  return slot >= 0 && slot < BLUETTI_MAX_UNITS && slots[slot].valid;
}
bool bluetti_ble_slot_name(int slot, char *name, int n) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS || !slots[slot].valid) { if (n > 0) name[0] = 0; return false; }
  snprintf(name, n, "%s", slots[slot].name);
  return true;
}
int bluetti_ble_slot_cap_wh(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS && slots[slot].valid) ? slots[slot].capWh : 0;
}
void bluetti_ble_slot_set_cap_wh(int slot, int wh) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS || !slots[slot].valid) return;
  if (wh < 0) wh = 0;
  slots[slot].capWh = wh;
  save_slots();
}
int bluetti_ble_slot_exp_wh(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS && slots[slot].valid) ? slots[slot].expWh : 0;
}
void bluetti_ble_slot_set_exp_wh(int slot, int wh) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS || !slots[slot].valid) return;
  if (wh < 0) wh = 0;
  slots[slot].expWh = wh;
  save_slots();
}
int bluetti_ble_slot_sb_ac(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS && slots[slot].valid) ? slots[slot].sbAC : 0;
}
int bluetti_ble_slot_sb_dc(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS && slots[slot].valid) ? slots[slot].sbDC : 0;
}
void bluetti_ble_slot_set_standby(int slot, int ac, int dc) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS || !slots[slot].valid) return;
  slots[slot].sbAC = ac < 0 ? 0 : ac;
  slots[slot].sbDC = dc < 0 ? 0 : dc;
  save_slots();
}

void bluetti_ble_start(void) {
  if (!s_clog_mtx) s_clog_mtx = xSemaphoreCreateMutex();
  esp_log_level_set("NimBLE", ESP_LOG_WARN);
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    L[i].in_use = false;
    L[i].conn = BLE_HS_CONN_HANDLE_NONE;
    L[i].crypto = new BluettiCrypto();
    L[i].crypto_lock = xSemaphoreCreateMutex();
    L[i].live_lock = xSemaphoreCreateMutex();
    L[i].resp_q = xQueueCreate(8, sizeof(Frame));
    L[i].cmd_q = xQueueCreate(8, sizeof(Cmd));
    memset(&L[i].live, 0, sizeof(L[i].live));
    L[i].live.tempC = -100;
    L[i].dirty = false;
  }
  s_wake = xSemaphoreCreateBinary();
  s_reg_lock = xSemaphoreCreateMutex();
  load_slots();  // registered stations from flash
  {
    int rc = 0;
    for (int i = 0; i < BLUETTI_MAX_UNITS; i++) rc += slots[i].valid ? 1 : 0;
    ESP_LOGI(T, "%d registered slot(s) loaded", rc);
  }

  esp_err_t e = nimble_port_init();
  if (e != ESP_OK) {
    ESP_LOGE(T, "nimble_port_init failed (%d) — is Hosted BT enabled and the C6 link up?", (int)e);
    return;
  }
  ble_hs_cfg.sync_cb = on_sync;
  ble_hs_cfg.reset_cb = on_reset;
  nimble_port_freertos_init(host_task);
  // priority 1 == the LVGL/UI task: polling never preempts the UI, so touch and
  // screen transitions stay responsive while BLE runs in the background.
  xTaskCreate(poll_task, "bluetti_poll", 6144, nullptr, 1, nullptr);
  ESP_LOGI(T, "BLE client started (max %d units)", BLUETTI_MAX_UNITS);
}
