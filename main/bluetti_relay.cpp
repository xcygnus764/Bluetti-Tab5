// See bluetti_relay.h. USB host (P4 high-speed port = USB-A jack) + CDC-ACM.
// The CoreS3 shows up as Espressif's built-in "USB Serial/JTAG" (303A:1001).
// DTR/RTS mean reset / download mode on that device: only flash_now() uses them.
#include "bluetti_relay.h"

#include <cstdio>
#include <cstring>

#include "bluetti_ble.h"
#include "bluetti_dpc.h"
#include "mbedtls/base64.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "relay_proto.h"
#include "rom_flash.h"
#include "usb/cdc_acm_host.h"
#include "usb/usb_host.h"

static const char *T = "relay";
static relay_frame_cb s_on_frame;
static relay_state_cb s_on_state;
static StreamBufferHandle_t s_rx;
static SemaphoreHandle_t s_tx_lock;  // guards s_dev
static cdc_acm_dev_hdl_t s_dev;
static volatile bool s_gone, s_up, s_mismatch;
static volatile int s_max;
static volatile bool s_retry;    // receiving stopped on a USB error: open the port again
static volatile bool s_host_ok, s_open;
static volatile int s_errs, s_open_err;
static volatile uint32_t s_rx_bytes;  // since the port was opened
static struct {  // firmware to write, handed to the relay task (it owns the port)
  const uint8_t *img;
  size_t len, errn;
  const char *md5;
  void (*on_stage)(int, int);
  char *err;
  bool ok;
} s_fl;
static volatile bool s_fl_req;
static SemaphoreHandle_t s_fl_done;

bool bluetti_relay_up(void) { return s_up; }
bool bluetti_relay_mismatch(void) { return s_mismatch; }
int bluetti_relay_max_links(void) { return s_up ? s_max : 0; }
// What is wrong while it is not up, for the DEVICE screen. Returns a number that
// changes with the text.
int bluetti_relay_status(char *buf, int n) {
  int st = !s_host_ok ? 1 : s_mismatch ? 2 : !s_open ? (s_open_err ? 3 : 4) : s_rx_bytes ? 5 : 6;
  if (buf) switch (st) {
      case 1: snprintf(buf, n, "CORES3: USB FAIL"); break;
      case 2: snprintf(buf, n, "CORES3: UPDATE IT"); break;
      case 3:  // error code, then free / largest internal block in KB
        snprintf(buf, n, "CORES3: ERR %X %u/%uK", s_open_err,
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        break;
      case 4: snprintf(buf, n, "CORES3: NO USB"); break;
      case 5: snprintf(buf, n, "CORES3: BAD DATA E%d", s_errs); break;
      default: snprintf(buf, n, "CORES3: NO DATA E%d", s_errs); break;
    }
  return st + 8 * s_errs;
}

bool bluetti_relay_send(uint8_t type, uint8_t ch, const uint8_t *data, size_t len) {
  if (!s_tx_lock) return false;
  uint8_t f[relay::MAX_FRAME];
  size_t n = relay::encode(f, type, ch, data, len);
  if (!n) return false;
  xSemaphoreTake(s_tx_lock, portMAX_DELAY);
  bool ok = s_dev && !s_gone && cdc_acm_host_data_tx_blocking(s_dev, f, n, 300) == ESP_OK;
  xSemaphoreGive(s_tx_lock);
  return ok;
}

bool bluetti_relay_send_raw(const uint8_t *data, size_t len) {
  if (!s_tx_lock) return false;
  xSemaphoreTake(s_tx_lock, portMAX_DELAY);
  bool ok = s_dev && !s_gone && cdc_acm_host_data_tx_blocking(s_dev, data, len, 500) == ESP_OK;
  xSemaphoreGive(s_tx_lock);
  return ok;
}

// A standalone CoreS3 (not the sub unit) on the cable speaks lines: "@DPID <id>
// <paired>" when asked "@DP?", then "@DP <base64>" carrying the Bluetooth link's
// messages. Everything else on the port (its boot text) is ignored.
static int64_t s_dpcAt = 0;  // last "@DP" line
static void dpcLine(const char *ln) {
  if (strncmp(ln, "@DPID ", 6) == 0) {
    char id[8] = "";
    sscanf(ln + 6, "%7s", id);
    s_dpcAt = esp_timer_get_time();
    if (id[0]) bluetti_dpc_usb_id(id);
    return;
  }
  if (strncmp(ln, "@DP ", 4) != 0) return;
  static uint8_t raw[640];
  size_t n = 0;
  if (mbedtls_base64_decode(raw, sizeof(raw), &n, (const uint8_t *)ln + 4, strlen(ln + 4)) != 0) return;
  s_dpcAt = esp_timer_get_time();
  bluetti_dpc_usb_data(raw, n);
}
static void dpcFeed(const uint8_t *d, size_t n) {
  static char ln[900];
  static int k = 0;
  for (size_t i = 0; i < n; i++) {
    char c = (char)d[i];
    if (c == '\n') {
      ln[k] = 0;
      if (k && ln[k - 1] == '\r') ln[k - 1] = 0;
      if (k >= 4 && ln[0] == '@') dpcLine(ln);
      k = 0;
    } else if (k < (int)sizeof(ln) - 1) {
      ln[k++] = c;
    } else {
      k = 0;  // too long: not ours
    }
  }
}
static bool dpcAlive() { return s_dpcAt && esp_timer_get_time() - s_dpcAt < 8000000LL; }

static bool on_rx(const uint8_t *data, size_t len, void *) {
  s_rx_bytes = s_rx_bytes + len;
  xStreamBufferSend(s_rx, data, len, 0);
  return true;
}
static void on_event(const cdc_acm_host_dev_event_data_t *e, void *) {
  if (e->type == CDC_ACM_HOST_DEVICE_DISCONNECTED) s_gone = true;
  // After a failed transfer (e.g. while the CoreS3 boots) the driver stops
  // receiving for good although sending still works: the port must be reopened.
  if (e->type == CDC_ACM_HOST_ERROR) {
    s_errs = s_errs + 1;
    s_retry = true;
  }
}
static void usb_lib_task(void *) {
  for (;;) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
  }
}
static void set_up(bool up) {
  if (up == s_up) return;
  s_up = up;
  ESP_LOGI(T, "CoreS3 sub unit %s", up ? "ready" : "gone");
  s_on_state(up);
}

static cdc_acm_host_device_config_t port_cfg(void) {
  cdc_acm_host_device_config_t cfg = {};
  cfg.connection_timeout_ms = 1000;
  cfg.out_buffer_size = 512;
  cfg.in_buffer_size = 0;  // one packet per transfer: replies are never held back
  cfg.event_cb = on_event;
  cfg.data_cb = on_rx;
  return cfg;
}

// ---- writing the CoreS3's firmware ----
struct FlashIo : romflash::Io {
  cdc_acm_dev_hdl_t dev = nullptr;
  bool dead() { return s_gone || s_retry; }
  bool write(const uint8_t *d, size_t n) override {
    return !dead() && cdc_acm_host_data_tx_blocking(dev, d, n, 2000) == ESP_OK;
  }
  size_t read(uint8_t *d, size_t n, uint32_t ms) override {
    uint32_t until = now() + ms;
    for (;;) {  // short waits, to notice a lost device
      size_t k = xStreamBufferReceive(s_rx, d, n, pdMS_TO_TICKS(20));
      if (k || dead() || (int32_t)(until - now()) <= 0) return k;
    }
  }
  void lines(bool dtr, bool rts) override {
    if (!s_gone) cdc_acm_host_set_control_line_state(dev, dtr, rts);
  }
  void delay(uint32_t ms) override { vTaskDelay(pdMS_TO_TICKS(ms)); }
  uint32_t now() override { return (uint32_t)(esp_timer_get_time() / 1000); }
  void drop_input() override {
    uint8_t b[64];
    while (xStreamBufferReceive(s_rx, b, sizeof(b), 0)) {}
  }
  void stage(int st, int pct) override { s_fl.on_stage(st, pct); }
};
static bool flash_now(void) {
  static FlashIo io;
  static romflash::Flasher fl(io);
  bool seen = false;
  romflash::Result r = romflash::NO_CONNECT;
  // The device may drop off the bus while it restarts: start over then.
  for (int t = 0; t < 4; t++) {
    if (t) vTaskDelay(pdMS_TO_TICKS(1000));
    s_fl.on_stage(romflash::ST_CONNECT, 0);
    s_gone = false;
    s_retry = false;
    xStreamBufferReset(s_rx);
    cdc_acm_host_device_config_t cfg = port_cfg();
    cfg.connection_timeout_ms = 2000;
    if (cdc_acm_host_open(0x303A, 0x1001, 0, &cfg, &io.dev) != ESP_OK) continue;
    seen = true;
    r = fl.run(s_fl.img, s_fl.len, s_fl.md5);
    ESP_LOGI(T, "flash try %d: result %d, last %04X", t + 1, r, fl.last_error());
    cdc_acm_host_close(io.dev);
    if (r == romflash::OK || r == romflash::WRONG_CHIP) break;
  }
  if (r == romflash::OK) return true;
  if (!seen) snprintf(s_fl.err, s_fl.errn, "CoreS3 not found on USB-A");
  else if (r == romflash::WRONG_CHIP) snprintf(s_fl.err, s_fl.errn, "this device is not an ESP32-S3");
  else if (r == romflash::NO_CONNECT) snprintf(s_fl.err, s_fl.errn, "CoreS3 does not enter write mode");
  else if (r == romflash::BAD_MD5) snprintf(s_fl.err, s_fl.errn, "check after writing failed");
  else snprintf(s_fl.err, s_fl.errn, "writing failed (%04X)", fl.last_error());
  return false;
}
bool bluetti_relay_flash(const uint8_t *img, size_t len, const char *md5hex, void (*on_stage)(int, int), char *err,
                         size_t errn) {
  if (!s_host_ok || !s_fl_done) {
    snprintf(err, errn, "USB is not available - restart the Tab5");
    return false;
  }
  s_fl = {img, len, errn, md5hex, on_stage, err, false};
  s_fl_req = true;
  xSemaphoreTake(s_fl_done, portMAX_DELAY);
  return s_fl.ok;
}

static void relay_task(void *) {
  static relay::Parser parser;
  esp_pm_lock_handle_t pm = nullptr;  // keep the bus clock steady while USB is in use
  esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, "relay_usb", &pm);
  int fails = 0;  // opened but never answered, in a row
  for (;;) {
    if (s_fl_req) {
      if (pm) esp_pm_lock_acquire(pm);
      s_fl.ok = flash_now();
      if (pm) esp_pm_lock_release(pm);
      fails = 0;
      s_fl_req = false;
      xSemaphoreGive(s_fl_done);
    }
    cdc_acm_host_device_config_t cfg = port_cfg();
    s_gone = false;
    s_retry = false;
    s_rx_bytes = 0;
    xStreamBufferReset(s_rx);
    parser.reset();
    cdc_acm_dev_hdl_t dev = nullptr;
    esp_err_t oe = cdc_acm_host_open(0x303A, 0x1001, 0, &cfg, &dev);
    s_open_err = oe == ESP_ERR_NOT_FOUND ? 0 : oe;
    s_open = oe == ESP_OK;
    if (oe != ESP_OK) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (pm) esp_pm_lock_acquire(pm);
    ESP_LOGI(T, "USB serial device opened");
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    s_dev = dev;
    xSemaphoreGive(s_tx_lock);

    int64_t last_rx = 0, last_tx = 0, down_since = esp_timer_get_time();
    while (!s_gone && !s_retry && !s_fl_req) {
      uint8_t buf[256];
      size_t n = xStreamBufferReceive(s_rx, buf, sizeof(buf), pdMS_TO_TICKS(100));
      if (n) dpcFeed(buf, n);
      if (n)
        parser.feed(buf, n, [&](uint8_t type, uint8_t ch, const uint8_t *d, size_t len) {
          last_rx = esp_timer_get_time();
          if (type == relay::R_HELLO && len >= 2) {
            s_mismatch = d[0] != relay::PROTO_VER;
            s_max = d[1];
            if (!s_mismatch) {
              set_up(false);  // it restarted: its links are gone
              set_up(true);
              fails = 0;
            }
          } else if (s_up) {
            s_on_frame(type, ch, d, len);
          }
        });
      int64_t now = esp_timer_get_time();
      if (s_up && now - last_rx > 4000000) set_up(false);
      if (s_up || s_mismatch || dpcAlive()) down_since = now;
      else if (now - down_since > 6000000) break;  // no answer: start over
      if (now - last_tx >= 1000000) {
        last_tx = now;
        if (!dpcAlive()) {  // the sub unit answers HELLO, a standalone CoreS3 answers "@DP?"
          uint8_t v = s_up ? (uint8_t)bluetti_ble_unit_count() : relay::PROTO_VER;
          bluetti_relay_send(s_up ? relay::H_PING : relay::H_HELLO, 0, &v, 1);
        }
        static int64_t askAt = 0;
        if (!s_up && now - askAt >= 3000000) {  // who is there (and keeps the standalone link alive)
          askAt = now;
          bluetti_relay_send_raw((const uint8_t *)"\n@DP?\n", 7);
        }
      }
    }
    set_up(false);
    s_mismatch = false;
    s_dpcAt = 0;
    bluetti_dpc_usb_gone();
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    s_dev = nullptr;
    xSemaphoreGive(s_tx_lock);
    s_open = false;
    cdc_acm_host_close(dev);
    if (!s_gone && !s_fl_req && ++fails % 2 == 0) {  // reopening did not help: restart the USB port
      ESP_LOGW(T, "no answer, restarting the USB port");
      usb_host_lib_set_root_port_power(false);
      vTaskDelay(pdMS_TO_TICKS(500));
      usb_host_lib_set_root_port_power(true);
      vTaskDelay(pdMS_TO_TICKS(500));
    }
    if (pm) esp_pm_lock_release(pm);
    ESP_LOGW(T, "USB serial device closed");
  }
}

void bluetti_relay_start(relay_frame_cb on_frame, relay_state_cb on_state) {
  if (s_tx_lock) return;
  s_on_frame = on_frame;
  s_on_state = on_state;
  // Non-fatal: without USB host the Tab5 simply works with its own links.
  usb_host_config_t hc = {};
  hc.intr_flags = ESP_INTR_FLAG_LEVEL1;
  esp_err_t e = usb_host_install(&hc);
  if (e != ESP_OK) {
    ESP_LOGE(T, "usb_host_install failed: %s", esp_err_to_name(e));
    return;
  }
  // Stacks in PSRAM: internal RAM is tight. Safe here even during flash writes,
  // the program runs from PSRAM (CONFIG_SPIRAM_XIP_FROM_PSRAM).
  const UBaseType_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  xTaskCreateWithCaps(usb_lib_task, "usb_lib", 4096, nullptr, 5, nullptr, caps);
  e = cdc_acm_host_install(nullptr);
  if (e != ESP_OK) {
    ESP_LOGE(T, "cdc_acm_host_install failed: %s", esp_err_to_name(e));
    return;
  }
  s_rx = xStreamBufferCreateWithCaps(16384, 1, caps);
  s_tx_lock = xSemaphoreCreateMutex();
  s_fl_done = xSemaphoreCreateBinary();
  // Runs the key exchange of units behind the CoreS3, hence the stack. Same low
  // priority as the poll task: it must never hold up the touch screen (2).
  s_host_ok = s_rx && s_tx_lock;
  if (s_host_ok) xTaskCreateWithCaps(relay_task, "relay", 8192, nullptr, 1, nullptr, caps);
}
