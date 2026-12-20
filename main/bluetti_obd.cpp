// OBD-II over a Bluetooth LE ELM327 adapter, for the Prius (ZVW30) hybrid
// battery: investigation build. See bluetti_obd.h for the rules.
//
// What it does now:
//  - finds the adapter by its advertised name (NEXAS NexLink and the usual
//    ELM327 BLE names), opens a link when the Tab5's own radio has room,
//    finds its serial-over-BLE characteristics (notify + write) and
//    initialises the ELM327;
//  - reads ATRV (the adapter's own 12 V reading, no CAN traffic) every 30 s;
//  - while the car is READY (12 V system charging, >= 13.2 V): the first time
//    in each drive, and on request from /obd, runs one probe sweep: standard
//    mode 01 PIDs on 7DF, and Toyota mode 21 local ids on the hybrid ECU (7E2)
//    and the HV battery ECU (7E3). Every answer goes, raw, to /sdcard/OBDLOG.TXT
//    and to the /obd page, so the block voltages etc. can be located;
//  - parked (12 V not charging) for 2 minutes: lets go of the adapter and looks
//    again only every 5 minutes, so neither the adapter nor the car is kept awake.
#include "bluetti_obd.h"
#include "bluetti_weather.h"
#include "sdkconfig.h"
#include "mbedtls/sha256.h"
#include "mbedtls/md.h"
#include "esp_random.h"
#include "nvs.h"

#include <cstring>
#include <cstdio>
#include <cstdarg>
#include <cctype>
#include <ctime>
#include <string>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_uuid.h"

static const char *T = "obd";

// bluetti_ble.cpp
bool bluetti_ble_ext_connect(const ble_addr_t *addr, ble_gap_event_fn *cb, void *arg);
void bluetti_ble_ext_done(bool connecting_done);

// ---- state ----
enum { ST_SEARCH = 0, ST_CONNECTING = 1, ST_READY = 2, ST_REST = 3 };
static volatile int s_state = ST_SEARCH;
static volatile bool s_linked = false;  // GAP link up (discovery may still run)
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static ble_addr_t s_addr;
static char s_name[32] = "";
static uint16_t s_notify_h = 0, s_write_h = 0, s_cccd_h = 0, s_notify_end = 0;
static bool s_write_rsp = false;  // the write characteristic wants a write with response
static bool s_notify_ind = false; // the reply characteristic only indicates
static volatile bool s_subscribed = false;
static int64_t s_rest_until = 0;  // ST_REST: no new link before this time
static volatile int s_volt100 = -1;
static volatile bool s_ready_car = false;
static volatile int s_sweeps = 0;
static volatile bool s_sweeping = false;
static volatile bool s_probe_req = false;
static volatile bool s_enabled = false;  // hidden PRIUS mode (NVS "obd"/"on")
// "My car": the adapter's address and a fingerprint of the VIN (HMAC with a
// random key made on this Tab5 - the VIN itself is never stored or logged).
struct CarReg {
  uint8_t used;
  ble_addr_t mac;
  uint8_t has_vin;
  uint8_t fp[32];
  char tail[5];  // last 4 characters of the VIN, for the screen
};
static CarReg s_car = {};
static uint8_t s_hkey[16];
static volatile int s_car_state = 0;  // 0 not checked, 1 match, 2 another car, 3 the car gave no VIN
static bool s_cur_has = false;        // VIN read on this link
static uint8_t s_cur_fp[32];
static char s_cur_tail[5] = "";
static volatile bool s_quiet = false;  // planned reconnect: no connection chatter in the log
static volatile bool s_released = false;  // the pocket remote took the adapter: start over afterwards
static int s_silent = 0;  // commands in a row with no answer at all
static volatile int s_door_req = 0;    // 1 lock, 2 unlock (from the screen)
static volatile int s_door_state = 0;  // bluetti_obd_door_state()
static volatile int s_door_what = 0;   // last command: 1 lock, 2 unlock
static volatile int s_door_nrc = 0;    // the car's reason when it refused (7F 30 xx)
static bluetti_prius_t s_pr;
static int64_t s_pr_us = 0;  // time of the last block reading
static int64_t s_tmp_us = 0;  // time outside / cabin was last read (READY)
static portMUX_TYPE s_pr_mux = portMUX_INITIALIZER_UNLOCKED;
static const char *SD_CSV = "/sdcard/PRIUS.CSV";
static const long SD_CSV_MAX = 16L * 1024 * 1024;

// chars found during discovery: pick the serial pair afterwards
struct Chr {
  uint16_t def_h, val_h;
  uint8_t props;
  ble_uuid_any_t uuid;
};
static Chr s_chrs[24];
static int s_nchr = 0;

// ---- received text (ELM327 answers end with the '>' prompt) ----
static SemaphoreHandle_t s_rx_lock = nullptr;
static char s_rx[3072];  // 21D0 (block voltages) comes back in many frames
static volatile int s_rxn = 0;
static volatile bool s_prompt = false;

// ---- recent lines for /obd, and the SD log ----
static SemaphoreHandle_t s_log_lock = nullptr;
static char *s_log = nullptr;  // ring of text, PSRAM
static const int LOG_MAX = 12000;
static int s_logn = 0;
static const char *SD_LOG = "/sdcard/OBDLOG.TXT";
static const long SD_LOG_MAX = 512 * 1024;
static const char *SD_LOG_OLD = "/sdcard/OBDLOG1.TXT";  // the previous full log
// Lines also wait here for the OBD task to append them to the SD card: many
// come from the Bluetooth host task, which must never wait on the card.
static char *s_pend = nullptr;
static const int PEND_MAX = 6000;
static int s_pendn = 0;

static void obd_log(const char *fmt, ...) {
  char line[400];
  int64_t s = esp_timer_get_time() / 1000000;
  int n = snprintf(line, sizeof(line), "[%5lld] ", (long long)s);
  va_list ap;
  va_start(ap, fmt);
  n += vsnprintf(line + n, sizeof(line) - n, fmt, ap);
  va_end(ap);
  if (n > (int)sizeof(line) - 2) n = sizeof(line) - 2;
  line[n++] = '\n';
  line[n] = 0;
  ESP_LOGI(T, "%s", line);
  if (s_log && s_log_lock && xSemaphoreTake(s_log_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
    if (s_logn + n > LOG_MAX) {  // drop the oldest half
      int cut = s_logn / 2;
      while (cut < s_logn && s_log[cut] != '\n') cut++;
      if (cut < s_logn) cut++;
      memmove(s_log, s_log + cut, s_logn - cut);
      s_logn -= cut;
    }
    memcpy(s_log + s_logn, line, n);
    s_logn += n;
    if (s_pend) {  // wall-clock stamp for the SD copy
      time_t now = time(nullptr);
      struct tm tmv;
      localtime_r(&now, &tmv);
      char ts[24];
      int tn = (int)strftime(ts, sizeof(ts), "%m/%d %H:%M:%S ", &tmv);
      if (s_pendn + tn + n <= PEND_MAX) {
        memcpy(s_pend + s_pendn, ts, tn);
        memcpy(s_pend + s_pendn + tn, line, n);
        s_pendn += tn + n;
      }
    }
    xSemaphoreGive(s_log_lock);
  }
}

// OBD task only: append the waiting lines to the card (no card: dropped, the page keeps them)
static void sd_flush(void) {
  static char *buf = nullptr;  // PSRAM: the P4's internal RAM is short
  if (!buf) buf = (char *)heap_caps_malloc(PEND_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buf) return;
  int n = 0;
  xSemaphoreTake(s_log_lock, portMAX_DELAY);
  if (s_pend && s_pendn) {
    memcpy(buf, s_pend, s_pendn);
    n = s_pendn;
    s_pendn = 0;
  }
  xSemaphoreGive(s_log_lock);
  if (!n) return;
  FILE *f = fopen(SD_LOG, "a");
  if (!f) return;
  if (ftell(f) >= SD_LOG_MAX) {  // full: keep it as OBDLOG1.TXT (one older file) and start a new one
    fclose(f);
    remove(SD_LOG_OLD);
    rename(SD_LOG, SD_LOG_OLD);
    f = fopen(SD_LOG, "a");
    if (!f) return;
  }
  fwrite(buf, 1, n, f);
  fclose(f);
}

// ---- adapter recognition ----
static bool name_is_obd(const char *n) {
  if (!n[0]) return false;
  static const char *const K[] = {"NEXAS", "NEXLINK", "OBD", "ELM", "VLINK", "V-LINK", "VEEPEAK", "ICAR", "VGATE", "KONNWEI"};
  char up[32];
  int k = 0;
  for (; n[k] && k < 31; k++) up[k] = (char)toupper((unsigned char)n[k]);
  up[k] = 0;
  for (const char *w : K)
    if (strstr(up, w)) return true;
  return false;
}

static int gap_cb(struct ble_gap_event *event, void *arg);

bool bluetti_obd_on_adv(const struct ble_gap_disc_desc *d) {
  struct ble_hs_adv_fields f;
  if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0) return false;
  char n[32] = {0};
  if (f.name && f.name_len > 0) memcpy(n, f.name, f.name_len < 31 ? f.name_len : 31);
  if (!s_enabled) return false;  // hidden mode off: not ours, not even looked at
  if (!name_is_obd(n)) return false;
  if (s_car.used && (d->addr.type != s_car.mac.type || memcmp(d->addr.val, s_car.mac.val, 6) != 0))
    return true;  // someone else's adapter: never connect
  if (s_state == ST_REST && esp_timer_get_time() < s_rest_until) return true;
  if (s_state != ST_SEARCH && s_state != ST_REST) return true;  // already ours
  if (bluetti_ble_ext_connect(&d->addr, gap_cb, nullptr)) {
    s_addr = d->addr;
    snprintf(s_name, sizeof(s_name), "%s", n);
    s_state = ST_CONNECTING;
    if (!s_quiet)
      obd_log("adapter %s %02X:%02X:%02X:%02X:%02X:%02X (rssi %d): connecting", n, d->addr.val[5], d->addr.val[4],
              d->addr.val[3], d->addr.val[2], d->addr.val[1], d->addr.val[0], d->rssi);
  }
  return true;
}

int bluetti_obd_links(void) { return (s_state == ST_CONNECTING || s_linked) ? 1 : 0; }

// ---- GATT: find the serial-over-BLE pair ----
static bool uuid16_is(const ble_uuid_any_t &u, uint16_t v) {
  return u.u.type == BLE_UUID_TYPE_16 && u.u16.value == v;
}
// Microchip BM78 (inside the NexLink) "transparent UART": 49535343-...
static bool uuid128_head(const ble_uuid_any_t &u, uint32_t head) {
  if (u.u.type != BLE_UUID_TYPE_128) return false;
  const uint8_t *b = u.u128.value;  // little-endian: the first group is the last 4 bytes
  uint32_t h = ((uint32_t)b[15] << 24) | ((uint32_t)b[14] << 16) | ((uint32_t)b[13] << 8) | b[12];
  uint16_t h2 = ((uint16_t)b[11] << 8) | b[10];
  return h == 0x49535343 && h2 == head;
}
static void pick_pair(void) {
  int ni = -1, wi = -1;
  // 1) known pairs
  for (int i = 0; i < s_nchr; i++) {
    const Chr &c = s_chrs[i];
    if (uuid128_head(c.uuid, 0x1E4D) || uuid16_is(c.uuid, 0xFFF1) || uuid16_is(c.uuid, 0xFFE1) || uuid16_is(c.uuid, 0x2AF0))
      if (ni < 0 && (c.props & (BLE_GATT_CHR_PROP_NOTIFY | BLE_GATT_CHR_PROP_INDICATE))) ni = i;
    if (uuid128_head(c.uuid, 0x8841) || uuid16_is(c.uuid, 0xFFF2) || uuid16_is(c.uuid, 0xFFE1) || uuid16_is(c.uuid, 0x2AF1))
      if (wi < 0 && (c.props & (BLE_GATT_CHR_PROP_WRITE | BLE_GATT_CHR_PROP_WRITE_NO_RSP))) wi = i;
  }
  // 2) otherwise: the first notify and the first write outside the standard 0x2Axx range
  for (int i = 0; i < s_nchr && (ni < 0 || wi < 0); i++) {
    const Chr &c = s_chrs[i];
    bool std16 = c.uuid.u.type == BLE_UUID_TYPE_16 && (c.uuid.u16.value & 0xFF00) == 0x2A00;
    if (std16) continue;
    if (ni < 0 && (c.props & (BLE_GATT_CHR_PROP_NOTIFY | BLE_GATT_CHR_PROP_INDICATE))) ni = i;
    if (wi < 0 && (c.props & (BLE_GATT_CHR_PROP_WRITE | BLE_GATT_CHR_PROP_WRITE_NO_RSP))) wi = i;
  }
  if (ni < 0 || wi < 0) return;
  s_notify_h = s_chrs[ni].val_h;
  s_notify_ind = !(s_chrs[ni].props & BLE_GATT_CHR_PROP_NOTIFY);
  s_notify_end = 0xFFFF;
  for (int i = 0; i < s_nchr; i++)  // descriptors run up to the next characteristic
    if (s_chrs[i].def_h > s_chrs[ni].val_h && s_chrs[i].def_h - 1 < s_notify_end) s_notify_end = s_chrs[i].def_h - 1;
  s_write_h = s_chrs[wi].val_h;
  s_write_rsp = !(s_chrs[wi].props & BLE_GATT_CHR_PROP_WRITE_NO_RSP);
}

// Experiment: the adapter stops answering about 30 s after every connect.
// (1) its own characteristics (FFD2-4, FFE1 ...) are read once and logged,
// (2) the link is encrypted (Just Works, no bonding) - some adapters only keep
// talking to a client that paired. If the adapter refuses, it is not tried again.
static bool s_try_enc = false;  // tried in v5.6: encryption works but does not stop the silence
static volatile int64_t s_link_us = 0;   // when the serial pair was subscribed (link usable)
static volatile bool s_fresh_link = false;  // a new link: check whether the ELM327 kept its settings
static int on_vendor_read(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg);
// one read at a time: the vendor characteristics (handle above 40), in order
static void read_next_vendor(uint16_t conn, int after) {
  for (int i = after + 1; i < s_nchr; i++)
    if ((s_chrs[i].props & BLE_GATT_CHR_PROP_READ) && s_chrs[i].val_h > 40) {
      if (ble_gattc_read(conn, s_chrs[i].val_h, on_vendor_read, (void *)(intptr_t)i) != 0) return;
      return;
    }
}
static int on_vendor_read(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg) {
  int idx = (int)(intptr_t)arg;
  int h = s_chrs[idx].val_h;
  if (err->status != 0 || !attr) {
    if (err->status != BLE_HS_EDONE) obd_log("  read handle %d: status %d", h, err->status);
    if (err->status != BLE_HS_EDONE) read_next_vendor(conn, idx);
    return 0;
  }
  uint8_t b[64];
  uint16_t n = 0;
  ble_hs_mbuf_to_flat(attr->om, b, sizeof(b), &n);
  char hex[3 * 64 + 1] = {0}, asc[65] = {0};
  for (int i = 0; i < n && i < 64; i++) {
    snprintf(hex + 3 * i, 4, "%02X ", b[i]);
    asc[i] = (b[i] >= 32 && b[i] < 127) ? (char)b[i] : '.';
  }
  obd_log("  read handle %d (%d bytes): %s| %s", h, n, hex, asc);
  read_next_vendor(conn, idx);
  return 0;
}
static int on_subscribed(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg) {
  s_subscribed = err->status == 0;
  if (!s_quiet) obd_log("subscribed (status %d)", err->status);
  if (err->status == 0) {
    s_link_us = esp_timer_get_time();
    s_fresh_link = true;
    if (s_try_enc) read_next_vendor(conn, -1);
    if (s_try_enc) {
      int rc = ble_gap_security_initiate(conn);
      obd_log("encryption: asked (rc %d)", rc);
    }
  }
  return 0;
}
static int on_dsc(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg) {
  if (err->status == 0 && dsc && !s_cccd_h && uuid16_is(dsc->uuid, 0x2902)) s_cccd_h = dsc->handle;
  if (err->status == BLE_HS_EDONE) {
    uint16_t h = s_cccd_h ? s_cccd_h : (uint16_t)(s_notify_h + 1);  // usual place if not listed
    uint8_t v[2] = {(uint8_t)(s_notify_ind ? 0x02 : 0x01), 0x00};  // indications if that is all it has
    ble_gattc_write_flat(conn, h, v, sizeof(v), on_subscribed, nullptr);
  }
  return 0;
}
static int on_chr(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg) {
  if (err->status == 0 && chr && s_nchr < (int)(sizeof(s_chrs) / sizeof(s_chrs[0]))) {
    Chr &c = s_chrs[s_nchr++];
    c.def_h = chr->def_handle;
    c.val_h = chr->val_handle;
    c.props = chr->properties;
    c.uuid = chr->uuid;
    char us[BLE_UUID_STR_LEN];
    if (!s_quiet) obd_log("  chr %s handle %u props 0x%02x", ble_uuid_to_str(&chr->uuid.u, us), chr->val_handle, chr->properties);
  }
  if (err->status == BLE_HS_EDONE) {
    pick_pair();
    if (s_notify_h && s_write_h) {
      if (!s_quiet) obd_log("serial pair: notify %u, write %u (%s)", s_notify_h, s_write_h, s_write_rsp ? "with response" : "no response");
      ble_gattc_disc_all_dscs(conn, s_notify_h, s_notify_end, on_dsc, nullptr);
    } else {
      obd_log("ERROR: no notify + write pair found - not an ELM327 serial adapter?");
      ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
  }
  return 0;
}
static int on_mtu(uint16_t conn, const struct ble_gatt_error *err, uint16_t mtu, void *arg) {
  if (!s_quiet) obd_log("MTU %u - discovering characteristics", mtu);
  s_nchr = 0;
  ble_gattc_disc_all_chrs(conn, 1, 0xFFFF, on_chr, nullptr);
  return 0;
}

static int gap_cb(struct ble_gap_event *event, void *arg) {
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (event->connect.status == 0 && s_state == ST_REST && esp_timer_get_time() < s_rest_until) {
        // released to the pocket remote while this connect was under way
        ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        bluetti_ble_ext_done(true);
        return 0;
      }
      if (event->connect.status == 0) {
        s_conn = event->connect.conn_handle;
        s_linked = true;
        s_notify_h = s_write_h = s_cccd_h = 0;
        s_subscribed = false;
        if (!s_quiet) obd_log("connected - exchanging MTU");
        ble_gattc_exchange_mtu(s_conn, on_mtu, nullptr);
      } else {
        obd_log("connect failed (status %d)", event->connect.status);
        s_state = ST_SEARCH;
      }
      bluetti_ble_ext_done(true);
      return 0;
    case BLE_GAP_EVENT_DISCONNECT:
      if (!s_quiet) obd_log("disconnected (reason %d)", event->disconnect.reason);
      s_conn = BLE_HS_CONN_HANDLE_NONE;
      s_linked = false;
      s_subscribed = false;
      if (s_state != ST_REST) s_state = ST_SEARCH;
      bluetti_ble_ext_done(false);
      return 0;
    case BLE_GAP_EVENT_NOTIFY_RX: {
      if (event->notify_rx.conn_handle != s_conn || event->notify_rx.attr_handle != s_notify_h) return 0;
      uint8_t buf[260];
      uint16_t len = 0;
      if (ble_hs_mbuf_to_flat(event->notify_rx.om, buf, sizeof(buf), &len) != 0) return 0;
      if (xSemaphoreTake(s_rx_lock, pdMS_TO_TICKS(20)) == pdTRUE) {
        for (int i = 0; i < len; i++) {
          if (buf[i] == '>') s_prompt = true;
          if (s_rxn < (int)sizeof(s_rx) - 1) { s_rx[s_rxn] = (char)buf[i]; s_rxn = s_rxn + 1; }
        }
        xSemaphoreGive(s_rx_lock);
      }
      return 0;
    }
    // The adapter went silent about 30 s after every connect, with the link
    // still up: the time at which BLE peripherals typically ask for slower
    // connection parameters. Keep the link quick and without peripheral
    // latency (the adapter may otherwise sleep through our requests), and log
    // what it asked for.
    case BLE_GAP_EVENT_CONN_UPDATE_REQ:
    case BLE_GAP_EVENT_L2CAP_UPDATE_REQ: {
      const ble_gap_upd_params *pp = event->conn_update_req.peer_params;
      ble_gap_upd_params *sp = event->conn_update_req.self_params;
      if (!s_quiet) obd_log("adapter asks: interval %d-%d x1.25 ms, latency %d, timeout %d x10 ms", pp->itvl_min, pp->itvl_max,
              pp->latency, pp->supervision_timeout);
      if (sp) {
        sp->itvl_min = pp->itvl_min < 24 ? pp->itvl_min : 24;  // at most 30 ms
        sp->itvl_max = pp->itvl_max < 40 ? pp->itvl_max : 40;  // at most 50 ms
        if (sp->itvl_max < sp->itvl_min) sp->itvl_max = sp->itvl_min;
        sp->latency = 0;
        sp->supervision_timeout = 400;  // 4 s
        sp->min_ce_len = pp->min_ce_len;
        sp->max_ce_len = pp->max_ce_len;
        if (!s_quiet) obd_log("  -> using interval %d-%d, latency 0, timeout 400", sp->itvl_min, sp->itvl_max);
      }
      return 0;
    }
    case BLE_GAP_EVENT_CONN_UPDATE: {
      ble_gap_conn_desc d;
      if (ble_gap_conn_find(event->conn_update.conn_handle, &d) == 0)
        if (!s_quiet) obd_log("link parameters now: interval %d x1.25 ms, latency %d, timeout %d x10 ms (status %d)", d.conn_itvl,
                d.conn_latency, d.supervision_timeout, event->conn_update.status);
      return 0;
    }
    case BLE_GAP_EVENT_ENC_CHANGE:
      obd_log("encryption: %s (status %d)", event->enc_change.status == 0 ? "on" : "failed", event->enc_change.status);
      if (event->enc_change.status != 0) s_try_enc = false;
      return 0;
    case BLE_GAP_EVENT_MTU:
    case BLE_GAP_EVENT_NOTIFY_TX:
      return 0;
    default:
      if (!s_quiet) obd_log("gap event %d", event->type);
      return 0;
  }
}

// ---- commands: a fixed, read-only list ----
// AT: only setup and the voltage reading. OBD: mode 01 (current data) and
// Toyota 21 (read data by local id). Anything else - clearing
// codes (04 / 14), output control (2F / 30), routines (31), writes (2E / 3B) -
// is refused here, whoever asks.
static bool s_door_window = false;  // true only inside door_send()
static bool allowed(const char *c) {
  // The one write: door lock / unlock to the body ECU (750, extended address 40),
  // Techstream's active test. Only these exact commands, only from door_send().
  if (s_door_window) {
    static const char *const D[] = {"ATSH750", "ATCEA40", "ATCER40", "ATCEA", "ATCRA758", "ATCRA", "ATFCSM0",
                                    "3011068000", "3011064000"};
    for (const char *d : D)
      if (strcmp(c, d) == 0) return true;
  }
  static const char *const AT[] = {"ATZ", "ATE0", "ATL0", "ATS0", "ATS1", "ATH0", "ATH1", "ATSP6", "ATRV", "ATI",
                                   "ATDPN", "ATCAF1", "ATAT1", "ATST64", "ATSH7DF", "ATSH7E0", "ATSH7E2", "ATSH7E3",
                                   // receive filter and flow control: only change how the adapter
                                   // listens and asks for the rest of a long answer
                                   "ATCRA", "ATCRA7E8", "ATCRA7EA", "ATCRA7EB", "ATFCSH7E2", "ATFCSH7E3", "ATFCSD300000",
                                   "ATFCSM0", "ATFCSM1",
                                   // body ECU (750, extended address 40, answers on 758): reads only
                                   "ATSH750", "ATCRA758", "ATCEA40", "ATCEA", "ATCERF1", "ATCER40",
                                   // A/C amplifier (7C4, answers on 7CC): room temperature, read only
                                   "ATSH7C4", "ATCRA7CC"};
  for (const char *a : AT)
    if (strcmp(c, a) == 0) return true;
  size_t n = strlen(c);
  if (n != 4) return false;
  for (size_t i = 0; i < n; i++)
    if (!isxdigit((unsigned char)c[i])) return false;
  if (strcmp(c, "0900") == 0 || strcmp(c, "0902") == 0) return true;  // which car is this (VIN), read only
  if (strcmp(c, "1A90") == 0) return true;  // the same, Toyota's own way (read ECU identification: VIN)
  return (c[0] == '0' && c[1] == '1') || (c[0] == '2' && c[1] == '1');
}

// Send one command, wait for the '>' prompt. The answer (prompt and echo
// stripped) goes to out. False on timeout, refusal or a lost link.
// The adapter went quiet ~30 s after every connect: it sends GATT requests
// to us, and without a GATT server NimBLE never answered them (ATT 30 s
// transaction timeout). sdkconfig now has ROLE_PERIPHERAL + GATT_SERVER, and
// the link stays up (tested 2026-12-20: 8+ minutes on one link). The
// "silent - reconnecting" rescue below remains as a safety net.

static bool cmd(const char *c, std::string &out, int timeout_ms = 3000) {
  out.clear();
  if (!allowed(c)) {
    obd_log("REFUSED (not on the read-only list): %s", c);
    return false;
  }
  if (!s_linked || !s_subscribed) return false;
  if (s_silent >= 3) return false;  // dead: the task starts the link over, a sweep stops here
  xSemaphoreTake(s_rx_lock, portMAX_DELAY);
  s_rxn = 0;
  s_prompt = false;
  xSemaphoreGive(s_rx_lock);
  char line[24];
  int n = snprintf(line, sizeof(line), "%s\r", c);
  int rc = s_write_rsp ? ble_gattc_write_flat(s_conn, s_write_h, line, n, nullptr, nullptr)
                       : ble_gattc_write_no_rsp_flat(s_conn, s_write_h, line, n);
  if (rc != 0) {
    obd_log("%s: write failed (%d)", c, rc);
    return false;
  }
  int64_t t0 = esp_timer_get_time();
  while (!s_prompt) {
    if (!s_linked || esp_timer_get_time() - t0 > (int64_t)timeout_ms * 1000) {
      // A late answer would land in the next command's buffer and every read
      // after it would be one behind. Give it 0.8 s more to finish, then drop it.
      int64_t t1 = esp_timer_get_time();
      while (s_linked && !s_prompt && esp_timer_get_time() - t1 < 800000) vTaskDelay(pdMS_TO_TICKS(20));
      obd_log("%s: no answer%s", c, s_prompt ? " (came late, dropped)" : "");
      if (!s_prompt) s_silent++;
      return false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  s_silent = 0;
  xSemaphoreTake(s_rx_lock, portMAX_DELAY);
  for (int i = 0; i < s_rxn; i++) {
    char ch = s_rx[i];
    if (ch == '>') break;
    if (ch == '\r' || ch == '\n') {
      if (!out.empty() && out.back() != ' ') out += " | ";
      continue;
    }
    out += ch;
  }
  xSemaphoreGive(s_rx_lock);
  while (!out.empty() && (out.back() == ' ' || out.back() == '|')) out.pop_back();
  return true;
}

static bool cmd_log(const char *c, int timeout_ms = 3000, std::string *keep = nullptr) {
  std::string a;
  bool ok = cmd(c, a, timeout_ms);
  if (ok) {
    // long answers (many frames) are written in pieces, the log line has a limit
    const size_t PIECE = 300;
    if (a.size() <= PIECE) obd_log("%s -> %s", c, a.c_str());
    else
      for (size_t i = 0; i < a.size(); i += PIECE)
        obd_log("%s %s %s", c, i ? "  ..." : "->", a.substr(i, PIECE).c_str());
  }
  if (keep) *keep = a;
  return ok && a.find("ERROR") == std::string::npos;
}

// "7EB 06 61 00 BE 3F A8 13" (or a multi-frame answer): the 4 bytes after
// "61 <id>". False when the ECU did not give them.
static bool bitmask(const std::string &a, int id, uint8_t m[4]) {
  char key[8];
  snprintf(key, sizeof(key), "61 %02X", id);
  size_t p = a.find(key);
  if (p == std::string::npos) return false;
  p += 5;
  for (int i = 0; i < 4; i++) {
    while (p < a.size() && !isxdigit((unsigned char)a[p])) p++;
    if (p + 1 >= a.size() || !isxdigit((unsigned char)a[p + 1])) return false;
    m[i] = (uint8_t)strtol(a.substr(p, 2).c_str(), nullptr, 16);
    p += 2;
  }
  return true;
}

// One Toyota ECU: mode 21 asks "which ids do you have" at 00, 20, ... E0
// (a 32-bit list each), then every id it lists. A few known ones are always
// asked too (30 Prius HV battery: CE SOC, CF temperatures, D0 block voltages).
static void sweep_ecu(const char *sh, const char *cra, const char *fcsh, const uint8_t *always, int nalways) {
  obd_log("---- %s ----", sh + 4);
  cmd_log(sh);
  cmd_log(cra);
  cmd_log(fcsh);
  cmd_log("ATFCSD300000");  // "send the rest, no wait" (30 00 00)
  cmd_log("ATFCSM1");
  bool want[256] = {};
  for (int i = 0; i < nalways; i++) want[always[i]] = true;
  int listed = 0;
  for (int base = 0x00; base <= 0xE0; base += 0x20) {
    if (!s_ready_car || !s_linked) break;
    char c[8];
    snprintf(c, sizeof(c), "21%02X", base);
    std::string a;
    cmd_log(c, 3000, &a);
    uint8_t m[4];
    if (!bitmask(a, base, m)) continue;
    for (int b = 0; b < 32; b++)
      if (m[b / 8] & (0x80 >> (b % 8))) {
        int id = base + 1 + b;
        if (id <= 0xFF && (id & 0x1F)) { want[id] = true; listed++; }
      }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  obd_log("%s lists %d ids", sh + 4, listed);
  int asked = 0;
  for (int id = 1; id <= 0xFF && asked < 64; id++) {
    if (!want[id] || !(id & 0x1F)) continue;
    if (!s_ready_car || !s_linked) break;
    char c[8];
    snprintf(c, sizeof(c), "21%02X", id);
    cmd_log(c, 4000);
    asked++;
    sd_flush();
    vTaskDelay(pdMS_TO_TICKS(50));  // leave the radio to the stations in between
  }
  cmd_log("ATFCSM0");
  cmd_log("ATCRA");
}

static bool elm_init(void) {
  obd_log("ELM327 init");
  s_silent = 0;
  if (!cmd_log("ATZ", 5000)) return false;
  vTaskDelay(pdMS_TO_TICKS(300));
  cmd_log("ATE0");
  cmd_log("ATL0");
  cmd_log("ATS1");   // spaces between bytes: easier to read in the log
  cmd_log("ATH1");   // show which ECU answered (7E8 / 7EA / 7EB)
  cmd_log("ATI");
  cmd_log("ATSP6");  // ISO 15765-4 CAN 11 bit 500 k (Prius ZVW30)
  cmd_log("ATST64"); // answer timeout 400 ms
  return true;
}

static void read_volts(void) {
  std::string a;
  // An idle ELM327 may doze off (NexLink: "auto-sleep"): the first character
  // only wakes it and is lost. No answer: ask once more.
  if (!cmd("ATRV", a, 1500) && !cmd("ATRV", a, 1500)) return;
  float v = 0;
  if (!(sscanf(a.c_str(), "%f", &v) == 1 && v > 5 && v < 20)) obd_log("ATRV -> %s (not a voltage)", a.c_str());
  if (sscanf(a.c_str(), "%f", &v) == 1 && v > 5 && v < 20) {
    s_volt100 = (int)(v * 100 + 0.5f);
    obd_log("12 V: %.2f V", v);
    bool was = s_ready_car;
    // 30 Prius: about 12.0-12.8 V parked, 13.5-14.5 V while READY (DC-DC charging)
    if (v >= 13.2f) s_ready_car = true;
    else if (v < 13.0f) s_ready_car = false;
    if (was != s_ready_car) obd_log("car %s (%.2f V)", s_ready_car ? "READY" : "off", v);
  }
}

// One probe sweep: what answers where, written raw. READY only.
static int payload(const std::string &a, int svc, int pid, uint8_t *out, int maxn);

static void car_save(void) {
  nvs_handle_t h;
  if (nvs_open("obd", NVS_READWRITE, &h) != ESP_OK) return;
  if (s_car.used) nvs_set_blob(h, "car", &s_car, sizeof(s_car));
  else nvs_erase_key(h, "car");
  nvs_commit(h);
  nvs_close(h);
}

// Read the VIN from the engine ECU (only answers with the car switched on),
// fingerprint it, compare with the registered car.
static void car_check(void) {
  std::string a;
  if (s_car.used && !s_car.has_vin) {  // this car gives no VIN (ZVW30): the adapter address is the check
    s_car_state = 3;
    return;
  }
  s_cur_has = false;
  cmd("ATFCSM0", a);
  // The VIN: the engine ECU first, then the hybrid ECU (the ZVW30 did not
  // answer on 7E0 in the first try). The raw answer is logged only up to the
  // service bytes, never the VIN.
  static const char *const SH[] = {"ATSH7E0", "ATSH7E2"};
  static const char *const RA[] = {"ATCRA7E8", "ATCRA7EA"};
  // 0902 = OBD-II (not answered by the JDM ZVW30), 1A90 = Toyota's own
  static const char *const Q[] = {"0902", "1A90"};
  static const int SV[] = {0x09, 0x1A}, PID[] = {0x02, 0x90};
  uint8_t d[64];
  int n = -1;
  for (int q = 0; q < 2 && n < 17; q++)
    for (int k = 0; k < 2 && n < 17; k++) {
      cmd(SH[k], a);
      cmd(RA[k], a);
      bool ok = cmd(Q[q], a, 4000);
      n = ok ? payload(a, SV[q], PID[q], d, sizeof(d)) : -1;
      if (n < 17) {
        size_t cut = a.find(q == 0 ? "49 02" : "5A 90");
        std::string head = ok ? a.substr(0, cut != std::string::npos ? cut + 5 : 20) : "no answer";
        obd_log("car check %s %s: %s", SH[k] + 4, Q[q], head.c_str());
      } else {
        obd_log("car check %s %s: VIN answered", SH[k] + 4, Q[q]);
      }
    }
  cmd("ATCRA", a);
  cmd("ATSH7DF", a);
  if (n >= 17) {
    const char *v = (const char *)d + (n - 17);  // 0902 has a count byte first: the VIN is the last 17
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (md && mbedtls_md_hmac(md, s_hkey, sizeof(s_hkey), (const unsigned char *)v, 17, s_cur_fp) == 0) {
      s_cur_has = true;
      memcpy(s_cur_tail, v + 13, 4);
      s_cur_tail[4] = 0;
    }
  }
  if (!s_car.used) s_car_state = s_cur_has ? 0 : 3;
  else if (!s_cur_has || !s_car.has_vin) s_car_state = 3;
  else s_car_state = memcmp(s_cur_fp, s_car.fp, 32) == 0 ? 1 : 2;
  obd_log("car check: %s", s_car_state == 1 ? "my car" : s_car_state == 2 ? "ANOTHER CAR - doors blocked" :
                           s_car_state == 3 ? "no VIN answer (car off?) - the adapter address decides" :
                           "VIN read (not registered yet)");
}

// "Is this my car?" - the VIN (mode 09 PID 02). Never written out in full:
// the log gets the make code, the last 4 characters and a short fingerprint
// (SHA-256), which is what a later check would compare against.
static void vin_probe(void) {
  std::string a;
  // engine ECU only (7E0 -> 7E8), so two ECUs' multi-frame answers do not mix;
  // the adapter's own flow control (the live reads may have set 7E2's)
  cmd_log("ATFCSM0");
  cmd_log("ATSH7E0");
  cmd_log("ATCRA7E8");
  cmd_log("0900");
  bool ok = cmd("0902", a, 4000);
  if (!ok || payload(a, 0x09, 0x02, nullptr, 0) < 0) {  // not the engine ECU: the hybrid ECU
    cmd_log("ATSH7E2");
    cmd_log("ATCRA7EA");
    cmd_log("0900");
    ok = cmd("0902", a, 4000);
  }
  cmd_log("ATCRA");
  cmd_log("ATSH7DF");
  if (!ok) return;
  uint8_t d[64];
  int n = payload(a, 0x09, 0x02, d, sizeof(d));
  if (n < 18) {
    obd_log("0902 (VIN): %s", n < 0 ? "no proper answer" : "too short");
    if (n < 0) obd_log("  raw starts: %s", a.substr(0, 24).c_str());
    return;
  }
  const char *v = (const char *)d + (n - 17);  // first byte: number of VINs (01)
  uint8_t h[32];
  mbedtls_sha256((const unsigned char *)v, 17, h, 0);
  obd_log("0902 (VIN): %.3s**********%.4s  fingerprint %02X%02X%02X%02X", v, v + 13, h[0], h[1], h[2], h[3]);
}

static void sweep(void) {
  s_sweeping = true;
  s_sweeps = s_sweeps + 1;
  obd_log("==== probe v3 sweep %d (%.2f V) ====", s_sweeps, s_volt100 / 100.0f);
  static const char *const STD[] = {"0100", "0120", "0140", "0142", "015B", "0105", "0146", "010D", "010C"};
  cmd_log("ATSH7DF");
  for (const char *c : STD) {
    if (!s_ready_car || !s_linked) break;
    cmd_log(c);
  }
  if (s_ready_car && s_linked) vin_probe();
  if (s_ready_car && s_linked) {
    static const uint8_t BATT[] = {0x01, 0xCE, 0xCF, 0xD0, 0xD1, 0xD2, 0xD3};
    sweep_ecu("ATSH7E3", "ATCRA7EB", "ATFCSH7E3", BATT, sizeof(BATT));  // HV battery ECU
  }
  if (s_ready_car && s_linked) {
    static const uint8_t HV[] = {0x01, 0x81, 0x8B, 0xC3, 0xC4};
    sweep_ecu("ATSH7E2", "ATCRA7EA", "ATFCSH7E2", HV, sizeof(HV));  // hybrid ECU
  }
  if (s_ready_car && s_linked) {
    // Body ECU (doors): does it answer at all, and in which form? Mode 21
    // reads only: 00 = list of ids. Three ways of handling the extended
    // address in the answer.
    obd_log("---- body ECU 750 / 40 ----");
    cmd_log("ATFCSM0");
    cmd_log("ATSH750");
    cmd_log("ATCEA40");
    cmd_log("ATCRA758");
    cmd_log("2100");
    cmd_log("2101");
    cmd_log("ATCERF1");
    cmd_log("2100");
    cmd_log("ATCER40");
    cmd_log("2100");
    cmd_log("ATCRA");
    cmd_log("2100");
    cmd_log("ATCEA");
  }
  cmd_log("ATSH7DF");
  obd_log("==== sweep %d done ====", s_sweeps);
  s_sweeping = false;
}

// ---- door lock / unlock (the only write) --------------------------------
// Body ECU 750 with extended address 40, mode 30 (input/output control):
// 30 11 06 80 00 = lock, 30 11 06 40 00 = unlock (as found on the ZVW40
// Prius alpha). The answer comes from 758. Afterwards every setting goes back
// to the plain read-only state; the live reads set themselves up again.
static void door_send(int what) {
  s_door_state = 1;
  s_door_what = what;
  obd_log("==== door %s (asked on the screen) ====", what == 1 ? "LOCK" : "UNLOCK");
  s_door_window = true;
  std::string a;
  int result = 4;
  // The body ECU answers on 758 with extended address 40 (found in the probe
  // sweep: ATCER40 needed to see it).
  if (cmd_log("ATFCSM0") && cmd_log("ATSH750") && cmd_log("ATCRA758") && cmd_log("ATCEA40") && cmd_log("ATCER40")) {
    const char *c = what == 1 ? "3011068000" : "3011064000";
    if (cmd_log(c, 3000, &a)) {
      if (a.find(" 70 ") != std::string::npos || a.find(" 70") == a.size() - 3) result = 2;  // positive (30 + 40)
      else if (a.find("7F") != std::string::npos) {                                         // refused
        result = 3;
        size_t k = a.find("7F 30 ");
        s_door_nrc = k != std::string::npos ? (int)strtol(a.substr(k + 6, 2).c_str(), nullptr, 16) : 0;
      }
      else result = 4;                                                                       // NO DATA / other
    }
  }
  cmd_log("ATCEA");
  cmd_log("ATCRA");
  s_door_window = false;
  s_door_state = result;
  obd_log("door %s: %s", what == 1 ? "LOCK" : "UNLOCK",
          result == 2 ? "ECU said OK" : result == 3 ? "ECU refused" : "no answer");
}

// ---- live values (READY) ----------------------------------------------

// Put an answer back together: "7EA 10 23 61 81 32 E1 .. 7EA 21 32 D0 .." ->
// the bytes after "<svc+40> <pid>". Single frames (0L), first frames
// (1L LL) and consecutive frames (2N) of ISO 15765-2. -1 if not there.
static int payload(const std::string &a, int svc, int pid, uint8_t *out, int maxn) {
  uint8_t buf[256];
  int n = 0, want = -1;
  int i = 0, len = (int)a.size();
  auto next = [&](char *tok) -> bool {  // next space-separated token
    while (i < len && (a[i] == ' ' || a[i] == '|')) i++;
    int k = 0;
    while (i < len && a[i] != ' ' && a[i] != '|' && k < 7) tok[k++] = a[i++];
    while (i < len && a[i] != ' ' && a[i] != '|') i++;
    tok[k] = 0;
    return k > 0;
  };
  char t[8];
  while (next(t)) {
    if (strlen(t) == 3) {  // header (7EA): a PCI byte follows
      char p[8];
      if (!next(p)) break;
      int pci = (int)strtol(p, nullptr, 16);
      if ((pci >> 4) == 0) { n = 0; want = pci & 0x0F; }
      else if ((pci >> 4) == 1) {
        char l2[8];
        if (!next(l2)) break;
        n = 0;
        want = ((pci & 0x0F) << 8) | (int)strtol(l2, nullptr, 16);
      }
      continue;
    }
    if (strlen(t) == 2 && isxdigit((unsigned char)t[0]) && isxdigit((unsigned char)t[1])) {
      if (want >= 0 && n < want && n < (int)sizeof(buf)) buf[n++] = (uint8_t)strtol(t, nullptr, 16);
      if (want >= 0 && n == want) break;
      continue;
    }
    want = -1;  // NO DATA, error text
  }
  if (want < 2 || n < want || buf[0] != (uint8_t)(svc + 0x40) || buf[1] != (uint8_t)pid) return -1;
  int m = n - 2;
  if (m > maxn) m = maxn;
  if (m > 0) memcpy(out, buf + 2, m);
  return m;
}

static int s_bad_logged = 0;  // raw failures written to the log since the last setup
static bool ask(const char *c, int svc, int pid, uint8_t *out, int maxn, int *got) {
  std::string a;
  *got = 0;
  if (!cmd(c, a, 1200)) return false;  // normal answers take 0.1-0.4 s
  *got = payload(a, svc, pid, out, maxn);
  if (*got <= 0 && s_bad_logged < 8) {
    s_bad_logged++;
    obd_log("live: %s -> %s", c, a.substr(0, 200).c_str());
  }
  return *got > 0;
}

static bool live_setup(void) {
  obd_log("live: hybrid ECU 7E2");
  return cmd_log("ATSH7E2") && cmd_log("ATCRA7EA") && cmd_log("ATFCSH7E2") && cmd_log("ATFCSD300000") &&
         cmd_log("ATFCSM1");
}

static void csv_line(const bluetti_prius_t &p) {
  FILE *f = fopen(SD_CSV, "a");
  if (!f) return;
  long sz = ftell(f);
  if (sz >= SD_CSV_MAX) { fclose(f); return; }
  if (sz == 0) {
    fprintf(f, "date,time,soc,min_v,max_v,delta_v");
    for (int i = 1; i <= BLUETTI_PRIUS_BLOCKS; i++) fprintf(f, ",b%02d_v", i);
    fprintf(f, ",intake_c,tb1_c,tb2_c,tb3_c,aux_v,coolant_c,outside_c");
    for (int i = 1; i <= BLUETTI_PRIUS_BLOCKS; i++) fprintf(f, ",r%02d_mohm", i);
    fprintf(f, "\n");
  }
  time_t t = time(nullptr);
  struct tm tm;
  localtime_r(&t, &tm);
  fprintf(f, "%04d-%02d-%02d,%02d:%02d:%02d,", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
          tm.tm_sec);
  if (p.soc10 >= 0) fprintf(f, "%.1f", p.soc10 / 10.0);
  fprintf(f, ",%.3f,%.3f,%.3f", p.min_mv / 1000.0, p.max_mv / 1000.0, (p.max_mv - p.min_mv) / 1000.0);
  for (int i = 0; i < BLUETTI_PRIUS_BLOCKS; i++) fprintf(f, ",%.3f", p.block_mv[i] / 1000.0);
  for (int i = 0; i < 4; i++)
    if (p.temp_valid) fprintf(f, ",%.1f", p.t10[i] / 10.0);
    else fprintf(f, ",");
  if (p.aux_mv > 0) fprintf(f, ",%.2f", p.aux_mv / 1000.0); else fprintf(f, ",");
  if (p.coolant > -100) fprintf(f, ",%d", p.coolant); else fprintf(f, ",");
  if (p.ambient > -100) fprintf(f, ",%d", p.ambient); else fprintf(f, ",");
  for (int i = 0; i < BLUETTI_PRIUS_BLOCKS; i++)
    if (p.res_valid) fprintf(f, ",%d", p.res_mohm[i]);
    else fprintf(f, ",");
  fprintf(f, "\n");
  fclose(f);
}

// One round. Blocks, SOC and 12 V every time (about 3 s), temperatures and
// coolant / outside every 5th, resistances every 20th.
static int s_round = 0;
static int s_live_fail = 0;
static int s_cabin_fail = 0;  // A/C ECU reads in a row without an answer
static void live_poll(void) {
  bluetti_prius_t p;
  portENTER_CRITICAL(&s_pr_mux);
  p = s_pr;
  portEXIT_CRITICAL(&s_pr_mux);
  uint8_t d[64];
  int n = 0;
  bool blocks = false;
  if (ask("2181", 0x21, 0x81, d, sizeof(d), &n) && n >= 2 * BLUETTI_PRIUS_BLOCKS) {
    p.nblocks = BLUETTI_PRIUS_BLOCKS;
    p.min_mv = 1 << 30; p.max_mv = 0;
    for (int i = 0; i < BLUETTI_PRIUS_BLOCKS; i++) {
      int raw = d[2 * i] * 256 + d[2 * i + 1];
      int mv = (int)((int64_t)raw * 79990 / 65535);  // 79.99 V full scale
      p.block_mv[i] = mv;
      if (mv < p.min_mv) { p.min_mv = mv; p.min_i = i; }
      if (mv > p.max_mv) { p.max_mv = mv; p.max_i = i; }
    }
    p.valid = true;
    blocks = true;
    s_live_fail = 0;
  } else {
    s_live_fail++;
  }
  vTaskDelay(pdMS_TO_TICKS(30));
  if (ask("015B", 0x01, 0x5B, d, sizeof(d), &n)) p.soc10 = d[0] * 1000 / 255;
  vTaskDelay(pdMS_TO_TICKS(30));
  if (ask("0142", 0x01, 0x42, d, sizeof(d), &n) && n >= 2) {
    p.aux_mv = d[0] * 256 + d[1];
    s_volt100 = p.aux_mv / 10;  // for the status line, while ATRV is not used
  }
  if (s_round % 5 == 0) {
    vTaskDelay(pdMS_TO_TICKS(30));
    if (ask("2187", 0x21, 0x87, d, sizeof(d), &n) && n >= 8) {
      for (int i = 0; i < 4; i++)  // Toyota: (A*256+B) * 255.9 / 65535 - 50
        p.t10[i] = (int)((int64_t)(d[2 * i] * 256 + d[2 * i + 1]) * 2559 / 65535) - 500;
      p.temp_valid = true;
    }
    vTaskDelay(pdMS_TO_TICKS(30));
    if (ask("0105", 0x01, 0x05, d, sizeof(d), &n)) p.coolant = d[0] - 40;
    vTaskDelay(pdMS_TO_TICKS(30));
    if (ask("0146", 0x01, 0x46, d, sizeof(d), &n)) p.ambient = d[0] - 40;
    // Cabin temperature from the A/C amplifier (7C4 -> 7CC, mode 21 PID 21,
    // Techstream "Room Temp": A * 0.25 - 6.5 C). A single-frame answer, so only
    // the header and the receive filter change; straight back to 7E2 after.
    // An A/C ECU that never answers (asleep, other model) is left alone after 3 tries.
    if (s_cabin_fail < 3) {
      vTaskDelay(pdMS_TO_TICKS(30));
      std::string a;
      bool got = false;
      if (cmd("ATSH7C4", a) && cmd("ATCRA7CC", a) && ask("2121", 0x21, 0x21, d, sizeof(d), &n)) {
        int c10 = d[0] * 5 / 2 - 65;
        if (p.cabin10 <= -1000) obd_log("cabin (A/C ECU 7C4): %.1f C", c10 / 10.0);
        p.cabin10 = c10;
        got = true;
      }
      s_cabin_fail = got ? 0 : s_cabin_fail + 1;
      if (!got && s_cabin_fail == 3) obd_log("cabin: A/C ECU 7C4 does not answer - stop asking");
      if (!(cmd("ATSH7E2", a) && cmd("ATCRA7EA", a))) live_setup();
    }
  }
  if (s_round % 20 == 0) {
    vTaskDelay(pdMS_TO_TICKS(30));
    if (ask("2195", 0x21, 0x95, d, sizeof(d), &n) && n >= BLUETTI_PRIUS_BLOCKS) {
      for (int i = 0; i < BLUETTI_PRIUS_BLOCKS; i++) p.res_mohm[i] = d[i];
      p.res_valid = true;
    }
  }
  // lowest / highest of this drive
  auto pk = [](int v, int &lo, int &hi) { if (v < lo) lo = v; if (v > hi) hi = v; };
  if (p.soc10 >= 0) pk(p.soc10, p.soc_lo, p.soc_hi);
  if (blocks) {
    int sum = 0;
    for (int i = 0; i < BLUETTI_PRIUS_BLOCKS; i++) sum += p.block_mv[i];
    pk(p.max_mv - p.min_mv, p.dl_lo, p.dl_hi);
    pk(sum, p.pk_lo, p.pk_hi);
  }
  if (p.temp_valid) pk((p.t10[1] + p.t10[2] + p.t10[3]) / 3, p.bt_lo, p.bt_hi);
  if (p.aux_mv > 0) pk(p.aux_mv, p.aux_lo, p.aux_hi);
  bool tmp = s_round % 5 == 0 && (p.ambient > -100 || p.cabin10 > -1000);
  portENTER_CRITICAL(&s_pr_mux);
  s_pr = p;
  if (blocks) s_pr_us = esp_timer_get_time();
  if (tmp) s_tmp_us = esp_timer_get_time();
  portEXIT_CRITICAL(&s_pr_mux);
  if (blocks && s_round % 3 == 0) csv_line(p);  // about every 10 s
  if (blocks && s_round % 20 == 0)
    obd_log("live: SOC %.1f%%  blocks %.2f-%.2f V (delta %.2f)  temp %.1f C", p.soc10 / 10.0, p.min_mv / 1000.0,
            p.max_mv / 1000.0, (p.max_mv - p.min_mv) / 1000.0, p.temp_valid ? p.t10[1] / 10.0 : 0.0);
  if (!blocks && s_live_fail == 3) obd_log("live: no block voltages (3 times)");
  s_round++;
}

static void pr_reset(void) {
  portENTER_CRITICAL(&s_pr_mux);
  memset(&s_pr, 0, sizeof(s_pr));
  s_pr.soc10 = -1;
  s_pr.aux_mv = -1;
  s_pr.coolant = s_pr.ambient = -100;
  s_pr.cabin10 = -1000;
  s_pr.soc_lo = s_pr.dl_lo = s_pr.pk_lo = s_pr.bt_lo = s_pr.aux_lo = 1 << 30;  // nothing seen yet
  s_pr.soc_hi = s_pr.dl_hi = s_pr.pk_hi = s_pr.bt_hi = s_pr.aux_hi = -(1 << 30);
  s_cabin_fail = 0;
  portEXIT_CRITICAL(&s_pr_mux);
}

static void obd_task(void *) {
  bool inited = false;
  bool live = false;  // receive filter / flow control set for the live reads
  bool drive = false; // READY seen since the car was last off
  bool planned = false;  // we dropped the link on purpose (25 s refresh)
  bool checked = false;  // car_check done on this link
  int64_t last_volt = 0, parked_since = 0, last_round = 0;
  pr_reset();
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(200));
    sd_flush();
    if (s_state == ST_REST && esp_timer_get_time() >= s_rest_until) s_state = ST_SEARCH;
    if (s_released) {  // the stick used the adapter (and reset it): full start next time
      s_released = false;
      planned = false;
      inited = false;
      live = false;
      s_quiet = false;
    }
    if (!s_linked || !s_subscribed) {
      if (!planned) {
        inited = false;
        live = false;
      }
      if (s_state == ST_READY) s_state = ST_SEARCH;
      continue;
    }
    if (s_fresh_link) {
      s_fresh_link = false;
      if (planned && inited) {
        // Planned reconnect: the ELM327 behind the radio usually keeps its
        // settings. ATI answers without an echo if so (after a reset echo is on).
        planned = false;
        vTaskDelay(pdMS_TO_TICKS(300));
        std::string a;
        s_quiet = false;
        if (cmd("ATI", a, 1500) && a.find("ELM327") != std::string::npos && a.find("ATI") == std::string::npos) {
          s_state = ST_READY;
        } else {
          obd_log("adapter was reset - full init");
          inited = false;
          live = false;
        }
      }
      planned = false;
      s_quiet = false;
    }
    if (!inited) {
      vTaskDelay(pdMS_TO_TICKS(500));
      inited = elm_init();
      if (!inited) {
        obd_log("ELM327 did not answer - letting go");
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        continue;
      }
      s_state = ST_READY;
      last_volt = 0;
      parked_since = 0;
      live = false;
      checked = false;  // the VIN check waits for READY: nothing is sent to the ECUs while parked
    }
    if (s_silent >= 3) {  // the adapter stopped answering anything (even ATRV): start the link over
      obd_log("adapter silent (%d commands, link %d s old, writes %s) - reconnecting", s_silent,
              s_link_us ? (int)((esp_timer_get_time() - s_link_us) / 1000000) : -1,
              s_write_rsp ? "with response" : "without response");
      s_silent = 0;
      inited = false;
      live = false;
      ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    if (s_door_req) {
      int w = s_door_req;
      s_door_req = 0;
      door_send(w);
      live = false;  // header / filters changed: set the live reads up again
    }
    int64_t now = esp_timer_get_time();
    // ATRV only outside the live reads: the adapter went silent each time
    // about 30 s after the live setup, i.e. at the first ATRV with the receive
    // filter / flow control set. While live, the ECU's 12 V (0142) is used.
    if (!live && (now - last_volt > 30000000LL || last_volt == 0)) {
      read_volts();
      last_volt = now;
    }
    if (s_ready_car) {
      parked_since = 0;
      if (!checked) {  // which car is this: once per link, with the car READY
        checked = true;
        car_check();
        live = false;  // it changed the header and filters
      }
      if (s_probe_req) {  // the raw investigation sweep, only when asked for
        s_probe_req = false;
        sweep();
        live = false;  // the sweep changed the header and filters
      }
      if (!drive) {  // a new drive: no values from the last one
        drive = true;
        pr_reset();
      }
      if (!live) {
        live = live_setup();
        if (!live) inited = false;  // setup refused: init the ELM327 again (or reconnect)
        s_bad_logged = 0;
        s_round = 0;
        s_live_fail = 0;
      }
      if (live && now - last_round >= 3000000LL) {
        last_round = now;
        live_poll();
        if (s_live_fail >= 3) {  // no block voltages 3 times: car off? plain settings, then ATRV decides
          obd_log("live: no block voltages 3 times - back to the plain settings, checking the 12 V");
          live = false;
          s_live_fail = 0;
          std::string a;
          cmd("ATFCSM0", a);
          cmd("ATCRA", a);
          last_volt = 0;
        }
      }
    } else {
      s_probe_req = false;
      drive = false;
      if (live) {
        live = false;
        std::string a;
        cmd("ATFCSM0", a);
      }
      if (!parked_since) parked_since = now;
      if (now - parked_since > 120000000LL) {  // parked 2 min: let the adapter (and car) sleep
        // A short rest: starting the car is then noticed within about a minute.
        // A look only opens the Bluetooth link and reads the adapter's own
        // voltage pin (ATRV) - nothing goes on the car's bus while parked.
        obd_log("parked: letting go of the adapter, next look in 1 min");
        s_rest_until = now + 60000000LL;
        s_state = ST_REST;
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        inited = false;
      }
    }
  }
}

bool bluetti_obd_enabled(void) { return s_enabled; }
void bluetti_obd_enable(bool on) {
  if (s_enabled == on) return;
  s_enabled = on;
  nvs_handle_t h;
  if (nvs_open("obd", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_u8(h, "on", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
  }
  obd_log("PRIUS mode %s", on ? "on" : "off");
  if (!on && s_linked) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
}

void bluetti_obd_start(void) {
  if (s_rx_lock) return;
  bluetti_weather_start();  // outside temperature at home (hidden mode only)
#if defined(CONFIG_BT_NIMBLE_GATT_SERVER) && CONFIG_BT_NIMBLE_GATT_SERVER
  static const char *GATTS = "on";
#else
  static const char *GATTS = "OFF - delete sdkconfig and build again";
#endif
  {
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open("obd", NVS_READONLY, &h) == ESP_OK) {
      nvs_get_u8(h, "on", &v);
      nvs_close(h);
    }
    s_enabled = v != 0;
  }
  {
    nvs_handle_t h;
    if (nvs_open("obd", NVS_READWRITE, &h) == ESP_OK) {
      size_t n = sizeof(s_hkey);
      if (nvs_get_blob(h, "hkey", s_hkey, &n) != ESP_OK || n != sizeof(s_hkey)) {
        esp_fill_random(s_hkey, sizeof(s_hkey));
        nvs_set_blob(h, "hkey", s_hkey, sizeof(s_hkey));
        nvs_commit(h);
      }
      n = sizeof(s_car);
      if (nvs_get_blob(h, "car", &s_car, &n) != ESP_OK || n != sizeof(s_car)) memset(&s_car, 0, sizeof(s_car));
      nvs_close(h);
    }
  }
  s_rx_lock = xSemaphoreCreateMutex();
  s_log_lock = xSemaphoreCreateMutex();
  s_log = (char *)heap_caps_malloc(LOG_MAX + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_log) s_log = (char *)malloc(LOG_MAX + 1);
  s_pend = (char *)heap_caps_malloc(PEND_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  // priority 1, like the BLUETTI polling; stack in PSRAM (internal RAM is short)
  xTaskCreateWithCaps(obd_task, "obd", 6144, nullptr, 1, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  obd_log("NimBLE GATT server: %s", GATTS);
}

void bluetti_obd_status(bluetti_obd_status_t *o) {
  o->state = s_state;
  snprintf(o->name, sizeof(o->name), "%s", s_name);
  o->volt100 = s_volt100;
  o->ready = s_ready_car;
  o->sweeps = s_sweeps;
  o->sweeping = s_sweeping;
}

int bluetti_obd_log(char *out, int maxn) {
  if (!s_log || maxn <= 0) return 0;
  xSemaphoreTake(s_log_lock, portMAX_DELAY);
  int n = s_logn < maxn ? s_logn : maxn;
  memcpy(out, s_log + (s_logn - n), n);  // the newest part
  xSemaphoreGive(s_log_lock);
  return n;
}

bool bluetti_obd_door(bool lock) {
  if (s_car_state == 2) {  // the VIN says this is not the registered car
    obd_log("door %s refused: not my car", lock ? "LOCK" : "UNLOCK");
    return false;
  }
  // during a 25 s link refresh the request waits a second or two for the link
  if ((s_state != ST_READY && !s_quiet) || s_door_state == 1 || s_door_req) return false;
  s_door_state = 1;
  s_door_req = lock ? 1 : 2;
  return true;
}
int bluetti_obd_door_nrc(void) { return s_door_nrc; }
int bluetti_obd_door_state(int *what) {
  if (what) *what = s_door_what;
  return s_door_state;
}

void bluetti_obd_car(bluetti_obd_car_t *o) {
  o->registered = s_car.used != 0;
  o->has_vin = s_car.has_vin != 0;
  snprintf(o->reg_tail, sizeof(o->reg_tail), "%s", s_car.tail);
  o->state = s_car_state;
  o->linked = s_linked;
  o->cur_has_vin = s_cur_has;
  snprintf(o->cur_tail, sizeof(o->cur_tail), "%s", s_cur_tail);
}
bool bluetti_obd_car_register(void) {
  if (!s_linked) return false;
  CarReg c = {};
  c.used = 1;
  c.mac = s_addr;
  if (s_cur_has) {
    c.has_vin = 1;
    memcpy(c.fp, s_cur_fp, 32);
    memcpy(c.tail, s_cur_tail, 5);
  }
  s_car = c;
  car_save();
  s_car_state = s_cur_has ? 1 : 3;
  obd_log("my car registered: adapter %02X:%02X:%02X:%02X:%02X:%02X%s", c.mac.val[5], c.mac.val[4], c.mac.val[3],
          c.mac.val[2], c.mac.val[1], c.mac.val[0], s_cur_has ? " + VIN fingerprint" : " (no VIN: car off?)");
  return true;
}
void bluetti_obd_car_forget(void) {
  memset(&s_car, 0, sizeof(s_car));
  car_save();
  s_car_state = s_cur_has ? 0 : 3;
  obd_log("my car forgotten: any adapter again");
}

void bluetti_obd_release(int seconds) {
  s_rest_until = esp_timer_get_time() + (int64_t)seconds * 1000000;
  s_released = true;
  s_state = ST_REST;
  obd_log("adapter released for %d s (the pocket remote uses it)", seconds);
  if (s_linked) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
}

void bluetti_obd_note(const char *fmt, ...) {
  char b[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  obd_log("%s", b);
}

void bluetti_obd_prius(bluetti_prius_t *o) {
  portENTER_CRITICAL(&s_pr_mux);
  *o = s_pr;
  int64_t t = s_pr_us, tt = s_tmp_us;
  portEXIT_CRITICAL(&s_pr_mux);
  o->temp_age_s = tt ? (int)((esp_timer_get_time() - tt) / 1000000) : -1;
  o->age_s = t ? (int)((esp_timer_get_time() - t) / 1000000) : -1;
  if (!s_ready_car || !s_linked) o->valid = false;
}

bool bluetti_obd_probe_request(void) {
  if (s_state != ST_READY || !s_ready_car || s_sweeping) return false;
  s_probe_req = true;
  return true;
}
