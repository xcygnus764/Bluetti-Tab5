// See bluetti_relay.h. USB host (P4 high-speed port = USB-A jack) + CDC-ACM.
// The CoreS3 shows up as Espressif's built-in "USB Serial/JTAG" (303A:1001).
// DTR/RTS are never touched: on that device they mean reset / download mode.
#include "bluetti_relay.h"

#include "bluetti_ble.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "relay_proto.h"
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

bool bluetti_relay_up(void) { return s_up; }
bool bluetti_relay_mismatch(void) { return s_mismatch; }
int bluetti_relay_max_links(void) { return s_up ? s_max : 0; }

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

static bool on_rx(const uint8_t *data, size_t len, void *) {
  xStreamBufferSend(s_rx, data, len, 0);
  return true;
}
static void on_event(const cdc_acm_host_dev_event_data_t *e, void *) {
  if (e->type == CDC_ACM_HOST_DEVICE_DISCONNECTED) s_gone = true;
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

static void relay_task(void *) {
  static relay::Parser parser;
  esp_pm_lock_handle_t pm = nullptr;  // keep the bus clock steady while USB is in use
  esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, "relay_usb", &pm);
  for (;;) {
    cdc_acm_host_device_config_t cfg = {};
    cfg.connection_timeout_ms = 1000;
    cfg.out_buffer_size = 512;
    cfg.in_buffer_size = 0;  // one packet per transfer: replies are never held back
    cfg.event_cb = on_event;
    cfg.data_cb = on_rx;
    s_gone = false;
    xStreamBufferReset(s_rx);
    parser.reset();
    cdc_acm_dev_hdl_t dev = nullptr;
    if (cdc_acm_host_open(0x303A, 0x1001, 0, &cfg, &dev) != ESP_OK) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (pm) esp_pm_lock_acquire(pm);
    ESP_LOGI(T, "USB serial device opened");
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    s_dev = dev;
    xSemaphoreGive(s_tx_lock);

    int64_t last_rx = 0, last_tx = 0;
    while (!s_gone) {
      uint8_t buf[256];
      size_t n = xStreamBufferReceive(s_rx, buf, sizeof(buf), pdMS_TO_TICKS(100));
      if (n)
        parser.feed(buf, n, [&](uint8_t type, uint8_t ch, const uint8_t *d, size_t len) {
          last_rx = esp_timer_get_time();
          if (type == relay::R_HELLO && len >= 2) {
            s_mismatch = d[0] != relay::PROTO_VER;
            s_max = d[1];
            if (!s_mismatch) {
              set_up(false);  // it restarted: its links are gone
              set_up(true);
            }
          } else if (s_up) {
            s_on_frame(type, ch, d, len);
          }
        });
      int64_t now = esp_timer_get_time();
      if (s_up && now - last_rx > 4000000) set_up(false);
      if (now - last_tx >= 1000000) {
        last_tx = now;
        uint8_t v = s_up ? (uint8_t)bluetti_ble_unit_count() : relay::PROTO_VER;
        bluetti_relay_send(s_up ? relay::H_PING : relay::H_HELLO, 0, &v, 1);
      }
    }
    set_up(false);
    s_mismatch = false;
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    s_dev = nullptr;
    xSemaphoreGive(s_tx_lock);
    cdc_acm_host_close(dev);
    if (pm) esp_pm_lock_release(pm);
    ESP_LOGW(T, "USB serial device removed");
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
  xTaskCreate(usb_lib_task, "usb_lib", 4096, nullptr, 5, nullptr);
  e = cdc_acm_host_install(nullptr);
  if (e != ESP_OK) {
    ESP_LOGE(T, "cdc_acm_host_install failed: %s", esp_err_to_name(e));
    return;
  }
  s_rx = xStreamBufferCreate(4096, 1);
  s_tx_lock = xSemaphoreCreateMutex();
  // Runs the key exchange of units behind the CoreS3, hence the stack.
  if (s_rx && s_tx_lock) xTaskCreate(relay_task, "relay", 8192, nullptr, 4, nullptr);
}
