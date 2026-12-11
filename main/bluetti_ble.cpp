// BLE client — see bluetti_ble.h.
//
// Flow: scan -> connect to a BLUETTI (service FF00 or AORA/BLUETTI name) ->
// discover FF00 / FF01(notify) / FF02(write) -> subscribe -> the station sends
// an encryption challenge -> BluettiCrypto drives the handshake (replies written
// to FF02) -> once the secure key is set, a poll task reads Modbus registers
// (encrypted) and fills the live snapshot the dashboard shows.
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

// ---- BLUETTI GATT UUIDs ----
static const ble_uuid16_t UUID_SVC = BLE_UUID16_INIT(0xFF00);
static const ble_uuid16_t UUID_NOTIFY = BLE_UUID16_INIT(0xFF01);
static const ble_uuid16_t UUID_WRITE = BLE_UUID16_INIT(0xFF02);
static const ble_uuid16_t UUID_CCCD = BLE_UUID16_INIT(0x2902);

// registers (from the CoreS3 firmware / BLUETTI app)
static const uint16_t REG_LED = 2007, REG_AC = 2011, REG_DC = 2012;

// ---- connection state ----
static uint8_t s_own_addr_type = 0;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_svc_start, s_svc_end;
static uint16_t s_notify_handle, s_write_handle, s_cccd_handle;
static bool s_scanning = false;

static BluettiCrypto *s_crypto = nullptr;
static SemaphoreHandle_t s_crypto_lock;  // feed() (host task) vs encrypt() (poll task)
static volatile bool s_handshake_done = false;
static volatile bool s_session_has_data = false;

// one decoded Modbus frame -> poll task
struct Frame {
  uint16_t len;
  uint8_t data[300];
};
static QueueHandle_t s_resp_q;   // Frame: decrypted Modbus responses
static QueueHandle_t s_cmd_q;    // output toggles from the UI
struct Cmd {
  uint16_t reg;
  uint16_t val;
};

// ---- live snapshot ----
static SemaphoreHandle_t s_lock;
static bluetti_live_t s_live;
static volatile bool s_dirty = false;
static TaskHandle_t s_poll_task = nullptr;

static void mark_dirty() { s_dirty = true; }

void bluetti_ble_get_live(bluetti_live_t *out) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  *out = s_live;
  xSemaphoreGive(s_lock);
}
bool bluetti_ble_dirty_take(void) {
  bool d = s_dirty;
  s_dirty = false;
  return d;
}
void bluetti_ble_set_output(int which, bool on) {
  if (!s_cmd_q) return;
  Cmd c;
  c.reg = which == 0 ? REG_AC : which == 1 ? REG_DC : REG_LED;
  c.val = on ? 1 : 0;
  xQueueSend(s_cmd_q, &c, 0);
}

// ---- GATT write to FF02 (no response: the reply comes as a notification) ----
static int write_ff02(const uint8_t *data, uint16_t len) {
  if (s_conn == BLE_HS_CONN_HANDLE_NONE || !s_write_handle) return BLE_HS_ENOTCONN;
  return ble_gattc_write_no_rsp_flat(s_conn, s_write_handle, data, len);
}

// ---- scan / connect ----
static int gap_event(struct ble_gap_event *event, void *arg);

static void start_scan(void) {
  ble_hs_id_infer_auto(0, &s_own_addr_type);
  struct ble_gap_disc_params p;
  memset(&p, 0, sizeof(p));
  p.passive = 0;
  p.filter_duplicates = 1;
  int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &p, gap_event, NULL);
  s_scanning = (rc == 0);
  if (rc == 0)
    ESP_LOGI(T, "scanning for a BLUETTI...");
  else
    ESP_LOGE(T, "scan start failed rc=%d", rc);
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

// ---- GATT discovery callbacks ----
static int on_subscribed(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg) {
  ESP_LOGI(T, "subscribed to notifications (status=%d) — waiting for the station's challenge", err->status);
  return 0;
}

static int on_dsc(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg) {
  // take the FIRST CCCD (FF01's); descriptors arrive in ascending handle order
  if (err->status == 0 && dsc && !s_cccd_handle && ble_uuid_cmp(&dsc->uuid.u, &UUID_CCCD.u) == 0) {
    s_cccd_handle = dsc->handle;
  }
  if (err->status == BLE_HS_EDONE) {
    if (s_cccd_handle) {
      uint8_t v[2] = {0x01, 0x00};  // enable notifications
      ble_gattc_write_flat(conn, s_cccd_handle, v, sizeof(v), on_subscribed, NULL);
    } else {
      ESP_LOGE(T, "no CCCD found on FF01");
    }
  }
  return 0;
}

static int on_chr(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg) {
  if (err->status == 0 && chr) {
    if (ble_uuid_cmp(&chr->uuid.u, &UUID_NOTIFY.u) == 0) s_notify_handle = chr->val_handle;
    else if (ble_uuid_cmp(&chr->uuid.u, &UUID_WRITE.u) == 0) s_write_handle = chr->val_handle;
  }
  if (err->status == BLE_HS_EDONE) {
    ESP_LOGI(T, "chars: notify=%u write=%u", s_notify_handle, s_write_handle);
    if (s_notify_handle && s_write_handle) {
      // limit descriptor discovery to FF01 only (so we don't pick FF02's CCCD)
      uint16_t dend = (s_write_handle > s_notify_handle) ? (s_write_handle - 1) : s_svc_end;
      ble_gattc_disc_all_dscs(conn, s_notify_handle, dend, on_dsc, NULL);
    } else {
      ESP_LOGE(T, "FF01/FF02 not found");
    }
  }
  return 0;
}

static int on_svc(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg);

// MTU exchanged -> now discover services (the handshake needs ~73-byte writes)
static int on_mtu(uint16_t conn, const struct ble_gatt_error *err, uint16_t mtu, void *arg) {
  ESP_LOGI(T, "MTU = %u — discovering services", mtu);
  ble_gattc_disc_svc_by_uuid(conn, &UUID_SVC.u, on_svc, NULL);
  return 0;
}

static int on_svc(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg) {
  if (err->status == 0 && svc) {
    s_svc_start = svc->start_handle;
    s_svc_end = svc->end_handle;
  }
  if (err->status == BLE_HS_EDONE) {
    if (s_svc_start)
      ble_gattc_disc_all_chrs(conn, s_svc_start, s_svc_end, on_chr, NULL);
    else
      ESP_LOGE(T, "service FF00 not found");
  }
  return 0;
}

// ---- notifications: drive handshake, or hand decoded frames to the poll task ----
static void handle_notify(const uint8_t *data, uint16_t len) {
  Bytes out;
  xSemaphoreTake(s_crypto_lock, portMAX_DELAY);
  BluettiCrypto::Result r = s_crypto->feed(data, len, out);
  xSemaphoreGive(s_crypto_lock);
  switch (r) {
    case BluettiCrypto::Result::Reply:
      write_ff02(out.data(), out.size());
      break;
    case BluettiCrypto::Result::Ready:
      ESP_LOGI(T, "handshake complete — secure session established");
      s_handshake_done = true;
      xSemaphoreTake(s_lock, portMAX_DELAY);
      s_live.connected = true;
      s_live.handshaking = false;
      xSemaphoreGive(s_lock);
      mark_dirty();
      break;
    case BluettiCrypto::Result::Data: {
      Frame f;
      f.len = out.size() < sizeof(f.data) ? out.size() : sizeof(f.data);
      memcpy(f.data, out.data(), f.len);
      s_session_has_data = true;
      xQueueSend(s_resp_q, &f, 0);
      break;
    }
    case BluettiCrypto::Result::Error:
      ESP_LOGW(T, "handshake/decrypt error — disconnecting");
      ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
      break;
    default:
      break;
  }
}

// ---- one encrypted request -> one validated response ----
static bool transact(const Bytes &req, Bytes &frame) {
  // drain stale responses
  Frame junk;
  while (xQueueReceive(s_resp_q, &junk, 0) == pdTRUE) {}
  xSemaphoreTake(s_crypto_lock, portMAX_DELAY);
  s_crypto->clearBuffer();
  Bytes enc = s_crypto->encrypt(req);
  xSemaphoreGive(s_crypto_lock);
  if (write_ff02(enc.data(), enc.size()) != 0) return false;

  TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(3000);
  for (;;) {
    TickType_t now = xTaskGetTickCount();
    if (now >= deadline) return false;
    Frame f;
    if (xQueueReceive(s_resp_q, &f, deadline - now) != pdTRUE) return false;
    frame.assign(f.data, f.data + f.len);
    // matches this request? (function + CRC checked by parse helpers)
    if (frame.size() >= 5 && frame[0] == req[0] && (frame[1] & 0x7f) == req[1]) return true;
    // otherwise an unsolicited frame: keep waiting
  }
}

static bool read_regs(uint16_t addr, uint16_t count, Bytes &payload) {
  Bytes frame;
  if (!transact(bluetti::buildRead(addr, count), frame)) return false;
  return bluetti::parseRead(frame, count, payload);
}
static bool write_reg(uint16_t addr, uint16_t value) {
  Bytes frame;
  if (!transact(bluetti::buildWrite(addr, value), frame)) return false;
  return bluetti::parseWrite(frame, value);
}

static void poll_task(void *arg) {
  ESP_LOGI(T, "poll task started");
  TickType_t pack_at = 0;
  for (;;) {
    if (!s_handshake_done || s_conn == BLE_HS_CONN_HANDLE_NONE) {
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }
    // pending output toggles first (snappy buttons)
    Cmd c;
    while (xQueueReceive(s_cmd_q, &c, 0) == pdTRUE) write_reg(c.reg, c.val);

    Bytes a, b, e;
    bool okA = read_regs(100, 20, a);           // 100 V,101 I,102 SOC,103 chg,104 full,105 empty,110.. model
    bool okB = okA && read_regs(140, 8, b);     // 140 DCout,142 ACout,144 DCin,146 ACin
    bool okC = okA && read_regs(REG_LED, 6, e); // 2007 LED,2011 AC,2012 DC
    Bytes d;
    bool okD = false;
    if (okA && (pack_at == 0 || xTaskGetTickCount() - pack_at > pdMS_TO_TICKS(60000))) {
      pack_at = xTaskGetTickCount();
      okD = read_regs(6005, 5, d);              // 6005 pack %,6007 temp(raw-41)
    }

    if (okA) {
      xSemaphoreTake(s_lock, portMAX_DELAY);
      std::string m = bluetti::swapString(a, (110 - 100) * 2, 12);
      if (!m.empty()) { strncpy(s_live.model, m.c_str(), sizeof(s_live.model) - 1); s_live.model[sizeof(s_live.model) - 1] = 0; }
      s_live.soc = bluetti::u16(a, 100, 102);
      s_live.chgState = bluetti::u16(a, 100, 103);
      s_live.minFull = bluetti::u16(a, 100, 104);
      s_live.minEmpty = bluetti::u16(a, 100, 105);
      if (okB) {
        s_live.dcOut = bluetti::u16(b, 140, 140);
        s_live.acOut = bluetti::u16(b, 140, 142);
        s_live.dcIn = bluetti::u16(b, 140, 144);
        s_live.acIn = bluetti::u16(b, 140, 146);
      }
      if (okC) {
        s_live.ledOn = bluetti::u16(e, REG_LED, REG_LED) != 0;
        s_live.acOn = bluetti::u16(e, REG_LED, REG_AC) != 0;
        s_live.dcOn = bluetti::u16(e, REG_LED, REG_DC) != 0;
      }
      if (okD) {
        int traw = bluetti::u16(d, 6005, 6007);
        s_live.tempC = (traw >= 1 && traw <= 120) ? traw - 41 : -100;
      }
      int soc = s_live.soc, ai = s_live.acIn, ao = s_live.acOut, di = s_live.dcIn, do_ = s_live.dcOut, tc = s_live.tempC;
      xSemaphoreGive(s_lock);
      mark_dirty();
      ESP_LOGI(T, "poll ok: SOC=%d%%  AC in/out=%d/%d W  DC in/out=%d/%d W  temp=%d  (okB=%d okC=%d okD=%d)",
               soc, ai, ao, di, do_, tc, okB, okC, okD);
    } else {
      ESP_LOGW(T, "poll read failed (reg100)");
    }
    vTaskDelay(pdMS_TO_TICKS(5000));
  }
}

// ---- top-level GAP event ----
static int gap_event(struct ble_gap_event *event, void *arg) {
  switch (event->type) {
    case BLE_GAP_EVENT_DISC: {
      if (!adv_is_bluetti(&event->disc)) return 0;
      const uint8_t *a = event->disc.addr.val;
      ESP_LOGI(T, "found BLUETTI %02x:%02x:%02x:%02x:%02x:%02x — connecting", a[5], a[4], a[3], a[2], a[1], a[0]);
      ble_gap_disc_cancel();
      s_scanning = false;
      ble_addr_t addr = event->disc.addr;
      int rc = ble_gap_connect(s_own_addr_type, &addr, 30000, NULL, gap_event, NULL);
      if (rc != 0) {
        ESP_LOGE(T, "connect start failed rc=%d — rescanning", rc);
        start_scan();
      }
      return 0;
    }
    case BLE_GAP_EVENT_CONNECT:
      if (event->connect.status == 0) {
        s_conn = event->connect.conn_handle;
        s_notify_handle = s_write_handle = s_cccd_handle = 0;
        xSemaphoreTake(s_crypto_lock, portMAX_DELAY);
        s_crypto->reset();
        xSemaphoreGive(s_crypto_lock);
        s_handshake_done = false;
        s_session_has_data = false;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_live.handshaking = true;
        xSemaphoreGive(s_lock);
        mark_dirty();
        ESP_LOGI(T, "connected — exchanging MTU");
        ble_gattc_exchange_mtu(s_conn, on_mtu, NULL);
      } else {
        ESP_LOGW(T, "connect failed status=%d — rescanning", event->connect.status);
        start_scan();
      }
      return 0;
    case BLE_GAP_EVENT_DISCONNECT:
      ESP_LOGW(T, "disconnected (reason=%d) — rescanning", event->disconnect.reason);
      s_conn = BLE_HS_CONN_HANDLE_NONE;
      s_handshake_done = false;
      xSemaphoreTake(s_lock, portMAX_DELAY);
      s_live.connected = false;
      s_live.handshaking = false;
      xSemaphoreGive(s_lock);
      mark_dirty();
      start_scan();
      return 0;
    case BLE_GAP_EVENT_NOTIFY_RX: {
      if (event->notify_rx.attr_handle != s_notify_handle) return 0;
      uint8_t buf[300];
      uint16_t len = 0;
      if (ble_hs_mbuf_to_flat(event->notify_rx.om, buf, sizeof(buf), &len) == 0)
        handle_notify(buf, len);
      return 0;
    }
    default:
      return 0;
  }
}

static void on_sync(void) {
  ble_hs_util_ensure_addr(0);
  ble_att_set_preferred_mtu(256);  // big enough for the handshake's ~73-byte writes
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
  esp_log_level_set("NimBLE", ESP_LOG_WARN);  // quiet the per-write GATT spam
  s_lock = xSemaphoreCreateMutex();
  s_crypto_lock = xSemaphoreCreateMutex();
  s_resp_q = xQueueCreate(8, sizeof(Frame));
  s_cmd_q = xQueueCreate(8, sizeof(Cmd));
  memset(&s_live, 0, sizeof(s_live));
  s_live.tempC = -100;
  s_conn = BLE_HS_CONN_HANDLE_NONE;
  s_crypto = new BluettiCrypto();

  esp_err_t e = nimble_port_init();
  if (e != ESP_OK) {
    ESP_LOGE(T, "nimble_port_init failed (%d) — is Hosted BT enabled and the C6 link up?", (int)e);
    return;
  }
  ble_hs_cfg.sync_cb = on_sync;
  ble_hs_cfg.reset_cb = on_reset;
  nimble_port_freertos_init(host_task);
  xTaskCreate(poll_task, "bluetti_poll", 6144, nullptr, 5, &s_poll_task);
  ESP_LOGI(T, "BLE client started");
}
