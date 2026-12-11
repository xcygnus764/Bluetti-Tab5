// BLE client — see bluetti_ble.h.
//
// Scans continuously; every BLUETTI found (service FF00 or AORA/BLUETTI name)
// that isn't already connected is given a free Link slot and connected. Per
// link: exchange MTU, discover FF00/FF01(notify)/FF02(write), subscribe, run
// the bluetti_crypto V2 handshake, then a poll task reads Modbus registers
// (encrypted) and fills that slot's live snapshot.
#include "bluetti_ble.h"

#include <cstring>
#include <cstdio>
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

static const char *T = "bluetti_ble";
using bluetti::Bytes;

static const ble_uuid16_t UUID_SVC = BLE_UUID16_INIT(0xFF00);
static const ble_uuid16_t UUID_NOTIFY = BLE_UUID16_INIT(0xFF01);
static const ble_uuid16_t UUID_WRITE = BLE_UUID16_INIT(0xFF02);
static const ble_uuid16_t UUID_CCCD = BLE_UUID16_INIT(0x2902);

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

// ---- public accessors ----
int bluetti_ble_unit_count(void) {
  int n = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (L[i].in_use) n++;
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
static bool already_have(const ble_addr_t *a) {
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (L[i].in_use && memcmp(L[i].addr.val, a->val, 6) == 0) return true;
  return false;
}
static Link *alloc_link(const ble_addr_t *a) {
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    if (!L[i].in_use) {
      L[i].in_use = true;
      L[i].addr = *a;
      L[i].conn = BLE_HS_CONN_HANDLE_NONE;
      L[i].notify_h = L[i].write_h = L[i].cccd_h = L[i].svc_start = L[i].svc_end = 0;
      L[i].handshake_done = false;
      L[i].session_has_data = false;
      xSemaphoreTake(L[i].crypto_lock, portMAX_DELAY);
      L[i].crypto->reset();
      xSemaphoreGive(L[i].crypto_lock);
      xSemaphoreTake(L[i].live_lock, portMAX_DELAY);
      memset(&L[i].live, 0, sizeof(L[i].live));
      L[i].live.tempC = -100;
      xSemaphoreGive(L[i].live_lock);
      set_live(L[i], false, true);
      return &L[i];
    }
  }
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
static int free_slots(void) {
  int n = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (!L[i].in_use) n++;
  return n;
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
  p.filter_duplicates = 1;
  int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &p, scan_gap_event, NULL);
  s_scanning = (rc == 0);
  if (rc == 0)
    ESP_LOGI(T, "scanning (%d slot(s) free)...", free_slots());
  else
    ESP_LOGE(T, "scan start failed rc=%d", rc);
}
static void maybe_scan(void) {
  if (!s_scanning && !s_connecting && free_slots() > 0) start_scan();
}

static bool adv_is_bluetti(const struct ble_gap_disc_desc *d) {
  struct ble_hs_adv_fields f;
  if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0) return false;
  for (int i = 0; i < f.num_uuids16; i++)
    if (f.uuids16[i].value == 0xFF00) return true;
  if (f.name && f.name_len > 0) {
    char n[32] = {0};
    int k = f.name_len < 31 ? f.name_len : 31;
    memcpy(n, f.name, k);
    if (strstr(n, "AORA") || strstr(n, "BLUETTI")) return true;
  }
  return false;
}

// ---- per-link GATT discovery ----
static int on_subscribed(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg) {
  ESP_LOGI(T, "[conn %u] subscribed (status=%d) — waiting for challenge", conn, err->status);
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
      ble_gattc_disc_all_dscs(conn, lk->notify_h, dend, on_dsc, lk);
    } else {
      ESP_LOGE(T, "[conn %u] FF01/FF02 not found", conn);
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
    if (lk->svc_end) ble_gattc_disc_all_chrs(conn, lk->svc_start ? lk->svc_start : 1, lk->svc_end, on_chr, lk);
    else ESP_LOGE(T, "[conn %u] service FF00 not found", conn);
  }
  return 0;
}
static int on_mtu(uint16_t conn, const struct ble_gatt_error *err, uint16_t mtu, void *arg) {
  Link *lk = (Link *)arg;
  ESP_LOGI(T, "[conn %u] MTU=%u — discovering services", conn, mtu);
  ble_gattc_disc_svc_by_uuid(conn, &UUID_SVC.u, on_svc, lk);
  return 0;
}

// ---- notifications ----
static void handle_notify(Link &lk, const uint8_t *data, uint16_t len) {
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
static bool transact(Link &lk, const Bytes &req, Bytes &frame) {
  Frame junk;
  while (xQueueReceive(lk.resp_q, &junk, 0) == pdTRUE) {}
  xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
  lk.crypto->clearBuffer();
  Bytes enc = lk.crypto->encrypt(req);
  xSemaphoreGive(lk.crypto_lock);
  if (write_chr(lk, enc.data(), enc.size()) != 0) return false;

  TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(3000);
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
  if (!m.empty()) { strncpy(lk.live.model, m.c_str(), sizeof(lk.live.model) - 1); lk.live.model[sizeof(lk.live.model) - 1] = 0; }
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
    lk.live.tempC = (traw >= 1 && traw <= 120) ? traw - 41 : -100;
  }
  int soc = lk.live.soc, ai = lk.live.acIn, ao = lk.live.acOut;
  xSemaphoreGive(lk.live_lock);
  lk.dirty = true;
  ESP_LOGI(T, "[conn %u] poll ok: SOC=%d%% AC in/out=%d/%d", lk.conn, soc, ai, ao);
}

static void poll_task(void *arg) {
  ESP_LOGI(T, "poll task started");
  TickType_t pack_at[BLUETTI_MAX_UNITS] = {0};
  for (;;) {
    bool any = false;
    for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
      if (L[i].in_use && L[i].handshake_done && L[i].conn != BLE_HS_CONN_HANDLE_NONE) {
        poll_one(L[i], pack_at[i]);
        any = true;
      }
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
        ble_gattc_exchange_mtu(lk->conn, on_mtu, lk);
      } else {
        ESP_LOGW(T, "connect failed status=%d", event->connect.status);
        free_link(*lk);
      }
      maybe_scan();
      return 0;
    case BLE_GAP_EVENT_DISCONNECT: {
      Link *dl = link_for_conn(event->disconnect.conn.conn_handle);
      if (dl) {
        ESP_LOGW(T, "[conn %u] disconnected (reason=%d)", dl->conn, event->disconnect.reason);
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
  if (s_connecting || free_slots() == 0) return 0;
  if (!adv_is_bluetti(&event->disc)) return 0;
  if (already_have(&event->disc.addr)) return 0;

  Link *lk = alloc_link(&event->disc.addr);
  if (!lk) return 0;
  const uint8_t *a = event->disc.addr.val;
  ESP_LOGI(T, "found BLUETTI %02x:%02x:%02x:%02x:%02x:%02x — connecting", a[5], a[4], a[3], a[2], a[1], a[0]);
  s_connecting = true;
  ble_gap_disc_cancel();
  s_scanning = false;
  ble_addr_t addr = event->disc.addr;
  int rc = ble_gap_connect(s_own_addr_type, &addr, 30000, NULL, conn_gap_event, lk);
  if (rc != 0) {
    ESP_LOGE(T, "connect start failed rc=%d", rc);
    free_link(*lk);
    s_connecting = false;
    maybe_scan();
  }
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

void bluetti_ble_start(void) {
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
