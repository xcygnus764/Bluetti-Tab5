// See bluetti_power.h. ESP-IDF dynamic frequency scaling: the CPU runs at its
// minimum unless a CPU_FREQ_MAX lock is held. Two locks: "ui" (held while the
// screen is in use) and "job" (counted: firmware download, log send, ...).
// Drivers take their own locks for their transfers (SD / SDIO, display).
#include "bluetti_power.h"

#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "bluetti_wifi.h"
#include "bluetti_ble.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"

static const char *T = "power";
static esp_pm_lock_handle_t s_ui = nullptr, s_job = nullptr;
static bool s_uiHeld = false, s_on = true, s_off = false;
static volatile int s_jobs = 0;
static int s_min = 0;  // min CPU MHz configured now
static const char *s_mode = "MAX";
static const unsigned ECO_AFTER_MS = 20000;  // no touch this long: slower

static void cfgMin(int mhz) {
  if (mhz == s_min) return;
  esp_pm_config_t pm = {};
  pm.max_freq_mhz = 360;
  pm.min_freq_mhz = mhz;
  pm.light_sleep_enable = false;
  if (esp_pm_configure(&pm) == ESP_OK) s_min = mhz;
  else if (mhz != 40) cfgMin(40);  // the chip refused that step: the lowest one
}
// Wi-Fi power save: 0 none (other devices use our net), 1 normal, 2 deep (screen off).
static void wifiPs(int level) {
  static int now = -1;
  if (s_jobs > 0) { now = -1; return; }  // a download sets its own, and puts "normal" back at its end
  if (!(bluetti_wifi_real() || (level == 0 && bluetti_share_running())) || now == level) return;
  const wifi_ps_type_t ps = level == 0 ? WIFI_PS_NONE : level == 2 ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM;
  if (esp_wifi_set_ps(ps) == ESP_OK) {
    if (bluetti_share_running() && (level == 0 || now == 0)) bluetti_share_note(level == 0);
    now = level;
  }
}

extern "C" void bluetti_power_begin(void) {
  nvs_handle_t h;
  uint8_t v = 1;
  if (nvs_open("power", NVS_READONLY, &h) == ESP_OK) {
    nvs_get_u8(h, "on", &v);
    nvs_close(h);
  }
  s_on = v != 0;
  esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "ui", &s_ui);
  esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "job", &s_job);
  if (s_ui) {
    esp_pm_lock_acquire(s_ui);
    s_uiHeld = true;
  }
  cfgMin(s_on ? 90 : 360);
}
extern "C" void bluetti_power_touch(void) {
  if (!s_uiHeld && s_ui) {
    esp_pm_lock_acquire(s_ui);  // full speed before this touch is even handled
    s_uiHeld = true;
    s_mode = "MAX";
  }
}
extern "C" void bluetti_power_job(bool on) {
  if (!s_job) return;
  if (on) {
    s_jobs = s_jobs + 1;
    esp_pm_lock_acquire(s_job);
  } else if (s_jobs > 0) {
    s_jobs = s_jobs - 1;
    esp_pm_lock_release(s_job);
  }
}
extern "C" void bluetti_power_tick(unsigned idle_ms, bool screen_off) {
  if (!s_ui) return;
  const bool relay = bluetti_share_clients() > 0;  // passing the net on: no saving, or it gets slow
  bool use = !s_on || relay || (!screen_off && idle_ms < ECO_AFTER_MS);
  if (use && !s_uiHeld) {
    esp_pm_lock_acquire(s_ui);
    s_uiHeld = true;
  } else if (!use && s_uiHeld) {
    esp_pm_lock_release(s_ui);
    s_uiHeld = false;
  }
  if (s_on && screen_off != s_off) {
    s_off = screen_off;
    cfgMin(screen_off ? 40 : 90);
    ESP_LOGI(T, "screen %s: CPU min %d MHz", screen_off ? "off" : "on", s_min);
  }
  // no Bluetooth on this radio and the screen in use: the Wi-Fi need not rest either
  wifiPs(relay || (use && !screen_off && bluetti_ble_wifi_free()) ? 0 : s_on && screen_off ? 2 : 1);
  s_mode = s_jobs > 0 || s_uiHeld ? "MAX" : screen_off ? "SLEEP" : "ECO";
}
extern "C" void bluetti_power_set_enabled(bool on) {
  s_on = on;
  nvs_handle_t h;
  if (nvs_open("power", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_u8(h, "on", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
  }
  s_off = false;
  cfgMin(on ? 90 : 360);
}
extern "C" bool bluetti_power_enabled(void) { return s_on; }
extern "C" const char *bluetti_power_mode(void) { return s_on ? s_mode : "MAX"; }
