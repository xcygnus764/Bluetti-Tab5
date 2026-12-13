#include "bluetti_wifi.h"

#include <cstdio>
#include <cstring>

#include <sys/time.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "nvs.h"

// defined in main.cpp — hand the synced UTC epoch to the UI thread to set RTC
extern "C" void ui_set_clock_epoch(long epoch);

static const char *TAG = "bluetti_wifi";

static bool s_avail = false;
static volatile bw_state_t s_state = BW_OFF;
static char s_ssid[33] = "";
static char s_ip[16] = "0.0.0.0";
static int s_retry = 0;

static wifi_ap_record_t s_aps[20];
static volatile int s_ap_n = 0;
static volatile bool s_scanning = false;

// Reconnect driver: keep retrying forever with escalating backoff so that a
// long Wi-Fi outage (router reboot, hotspot off for hours) recovers on its own.
// Credentials live in NVS and are never dropped — the old code just gave up
// after 5 immediate retries and never tried again.
static esp_timer_handle_t s_reco_timer = nullptr;
static void reco_cb(void *) {
  if (s_state == BW_CONNECTING || s_state == BW_FAILED) esp_wifi_connect();
}
static void schedule_reconnect(int ms) {
  if (!s_reco_timer) {
    esp_timer_create_args_t a = {};
    a.callback = reco_cb;
    a.name = "wifi_reco";
    if (esp_timer_create(&a, &s_reco_timer) != ESP_OK) {
      esp_wifi_connect();  // fall back to an immediate attempt
      return;
    }
  }
  esp_timer_stop(s_reco_timer);
  esp_timer_start_once(s_reco_timer, (uint64_t)ms * 1000);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
  if (base == WIFI_EVENT) {
    if (id == WIFI_EVENT_STA_DISCONNECTED) {
      snprintf(s_ip, sizeof(s_ip), "0.0.0.0");
      if (s_state == BW_CONNECTING || s_state == BW_CONNECTED) {
        s_state = BW_CONNECTING;
        // Escalating backoff, then retry indefinitely (never give up).
        int delay_ms = (s_retry < 5) ? 1000 : (s_retry < 10) ? 5000 : 30000;
        if (s_retry < 1000000) s_retry++;
        schedule_reconnect(delay_ms);
      }
    } else if (id == WIFI_EVENT_SCAN_DONE) {
      uint16_t n = 20;
      if (esp_wifi_scan_get_ap_records(&n, s_aps) == ESP_OK)
        s_ap_n = n;
      else
        s_ap_n = 0;
      s_scanning = false;
    }
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
    snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
    s_state = BW_CONNECTED;
    s_retry = 0;
    ESP_LOGI(TAG, "connected, ip=%s", s_ip);
    // start SNTP once we have an IP so the clock auto-syncs over Wi-Fi
    static bool s_sntp = false;
    if (!s_sntp) {
      esp_sntp_config_t c = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
      c.sync_cb = [](struct timeval *tv) { ui_set_clock_epoch((long)tv->tv_sec); };
      if (esp_netif_sntp_init(&c) == ESP_OK) s_sntp = true;
    }
  }
}

static void load_creds(char *ssid, size_t sn, char *pass, size_t pn) {
  ssid[0] = 0;
  pass[0] = 0;
  nvs_handle_t h;
  if (nvs_open("wifi", NVS_READONLY, &h) != ESP_OK) return;
  size_t s = sn, p = pn;
  nvs_get_str(h, "ssid", ssid, &s);
  nvs_get_str(h, "pass", pass, &p);
  nvs_close(h);
}

static void save_creds(const char *ssid, const char *pass) {
  nvs_handle_t h;
  if (nvs_open("wifi", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_str(h, "ssid", ssid);
  nvs_set_str(h, "pass", pass);
  nvs_commit(h);
  nvs_close(h);
}

static void do_connect(const char *ssid, const char *pass) {
  wifi_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  snprintf((char *)cfg.sta.ssid, sizeof(cfg.sta.ssid), "%s", ssid);
  snprintf((char *)cfg.sta.password, sizeof(cfg.sta.password), "%s", pass);
  cfg.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
  snprintf(s_ssid, sizeof(s_ssid), "%s", ssid);
  s_retry = 0;
  if (s_reco_timer) esp_timer_stop(s_reco_timer);  // cancel any pending retry
  s_state = BW_CONNECTING;
  if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK) {
    s_state = BW_FAILED;
    return;
  }
  esp_wifi_connect();
}

void bluetti_wifi_begin(void) {
  esp_err_t e = esp_event_loop_create_default();
  if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
    ESP_LOGW(TAG, "event loop: %d", e);
  }
  if (esp_netif_init() != ESP_OK) {
    ESP_LOGW(TAG, "netif init failed");
    return;
  }
  esp_netif_create_default_wifi_sta();
  wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
  e = esp_wifi_init(&ic);
  if (e != ESP_OK) {
    ESP_LOGW(TAG, "esp_wifi_init: %d (co-processor may be BLE-only)", e);
    return;
  }
  esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr, nullptr);
  esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr, nullptr);
  esp_wifi_set_mode(WIFI_MODE_STA);
  e = esp_wifi_start();
  if (e != ESP_OK) {
    ESP_LOGW(TAG, "esp_wifi_start: %d", e);
    return;
  }
  esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
  s_avail = true;
  s_state = BW_IDLE;
  ESP_LOGI(TAG, "wifi stack up");

  char ssid[33], pass[65];
  load_creds(ssid, sizeof(ssid), pass, sizeof(pass));
  if (ssid[0]) do_connect(ssid, pass);
}

bool bluetti_wifi_available(void) { return s_avail; }
bw_state_t bluetti_wifi_state(void) { return s_state; }
const char *bluetti_wifi_ssid(void) { return s_ssid; }
const char *bluetti_wifi_ip(void) { return s_ip; }

void bluetti_wifi_scan_start(void) {
  if (!s_avail || s_scanning) return;
  s_ap_n = 0;
  s_scanning = true;
  wifi_scan_config_t sc;
  memset(&sc, 0, sizeof(sc));
  sc.show_hidden = false;
  if (esp_wifi_scan_start(&sc, false) != ESP_OK) s_scanning = false;
}

bool bluetti_wifi_scanning(void) { return s_scanning; }
int bluetti_wifi_scan_count(void) { return s_ap_n; }

bool bluetti_wifi_scan_get(int idx, char *ssid, int n, int *rssi, bool *locked) {
  if (idx < 0 || idx >= s_ap_n) return false;
  snprintf(ssid, n, "%s", (char *)s_aps[idx].ssid);
  if (rssi) *rssi = s_aps[idx].rssi;
  if (locked) *locked = s_aps[idx].authmode != WIFI_AUTH_OPEN;
  return true;
}

void bluetti_wifi_connect(const char *ssid, const char *pass) {
  if (!s_avail) return;
  save_creds(ssid, pass);
  do_connect(ssid, pass);
}

void bluetti_wifi_forget(void) {
  nvs_handle_t h;
  if (nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_key(h, "ssid");
    nvs_erase_key(h, "pass");
    nvs_commit(h);
    nvs_close(h);
  }
  s_state = BW_IDLE;  // set before disconnect so the retry driver stays idle
  if (s_reco_timer) esp_timer_stop(s_reco_timer);
  if (s_avail) esp_wifi_disconnect();
  s_ssid[0] = 0;
  snprintf(s_ip, sizeof(s_ip), "0.0.0.0");
}
