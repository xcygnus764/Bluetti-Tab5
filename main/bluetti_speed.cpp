#include "bluetti_dongle.h"
#include "bluetti_speed.h"

#include <cstdio>
#include <cstring>

#include "bluetti_ble.h"
#include "bluetti_c6.h"
#include "bluetti_ota.h"
#include "bluetti_power.h"
#include "bluetti_wifi.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

extern "C" volatile unsigned int hosted_rx_waits, hosted_tx_waits;  // scripts/patch_hosted.py
extern "C" void ui_event(int unit, const char *what, const char *src);

// Our own published file (5 MB), read into nothing. Three connections: one alone
// stops at 32 KB per round trip, about 5 Mbps over a phone.
static const int CONNS = 3, SECS = 10, SKIP = 2;
static const char *const URL = "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/beta/bluetti-tab5.bin";
static speed_info_t s_i = {};
static volatile bool s_go = false;
static volatile int s_live = 0;
static volatile uint32_t s_got[CONNS];

static void worker(void *a) {
  const int me = (int)(intptr_t)a;
  char *buf = (char *)heap_caps_malloc(16384, MALLOC_CAP_SPIRAM);
  for (int t = 0; buf && s_go && t < 6; t++) {
    esp_http_client_config_t h = {};
    h.url = URL;
    h.crt_bundle_attach = esp_crt_bundle_attach;
    h.timeout_ms = 5000;
    h.buffer_size = 20480;  // over the internal-RAM threshold: PSRAM
    esp_http_client_handle_t c = esp_http_client_init(&h);
    if (!c) break;
    if (esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) > 0 && esp_http_client_get_status_code(c) == 200) {
      int k;
      while (s_go && (k = esp_http_client_read(c, buf, 16384)) > 0) s_got[me] = s_got[me] + k;
    } else vTaskDelay(pdMS_TO_TICKS(300));
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
  }
  heap_caps_free(buf);
  s_live = s_live - 1;
  vTaskDeleteWithCaps(nullptr);
}
void bluetti_speed_way(char *b, int n) {
  wifi_ap_record_t a;
  char dev[32] = "";
  if (bluetti_share_running()) snprintf(dev, sizeof(dev), ", %d joined", bluetti_share_clients());
  const char *free = bluetti_ble_wifi_free() ? ", radio for Wi-Fi only" : "";
  if (bluetti_net_usb_main()) snprintf(b, n, "iPhone USB, its Wi-Fi waits%s%s", dev, free);
  else if (bluetti_wifi_real() && esp_wifi_sta_get_ap_info(&a) == ESP_OK)
    snprintf(b, n, "%s Wi-Fi ch %d, %d dBm%s%s%s", strncmp(bluetti_wifi_ip(), "172.20.10.", 10) ? "home" : "phone", a.primary, a.rssi, bluetti_bt_net_up() ? bluetti_dongle_usb() ? ", USB too" : ", BT too" : "", dev, free);
  else snprintf(b, n, "%s%s%s", bluetti_bt_net_up() ? bluetti_dongle_usb() ? "iPhone USB" : "Bluetooth" : "no net", dev, free);
}
static uint32_t total() {
  uint32_t s = 0;
  for (int i = 0; i < CONNS; i++) s += s_got[i];
  return s;
}
static void runner(void *) {
  const unsigned rw = hosted_rx_waits, tw = hosted_tx_waits;
  bluetti_power_job(true);
  bluetti_speed_way(s_i.way, sizeof(s_i.way));
  for (int i = 0; i < CONNS; i++) s_got[i] = 0;
  s_go = true;
  for (int i = 0; i < CONNS; i++) {
    s_live = s_live + 1;
    if (xTaskCreateWithCaps(worker, "speed", 10240, (void *)(intptr_t)i, 3, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) s_live = s_live - 1;
  }
  for (int i = 0; i < 100 && !total(); i++) vTaskDelay(pdMS_TO_TICKS(100));  // the connections come up
  uint32_t last = total(), base = 0;
  int64_t t0 = 0, tl = esp_timer_get_time();
  int peak = 0;
  for (int s = 1; last && s <= SECS; s++) {
    s_i.left = SECS - s + 1;
    vTaskDelay(pdMS_TO_TICKS(1000));
    const int64_t now = esp_timer_get_time();
    const uint32_t n = total();
    const int k = (int)((int64_t)(n - last) * 8000 / (now - tl));
    last = n;
    tl = now;
    if (s <= SKIP) { base = n; t0 = now; continue; }
    if (k > peak) peak = k;
    s_i.kbps = (int)((int64_t)(n - base) * 8000 / (now - t0));
  }
  s_go = false;
  s_i.left = 0;
  s_i.peak = peak;
  const uint32_t all = total();
  for (int i = 0; i < 150 && s_live > 0; i++) vTaskDelay(pdMS_TO_TICKS(100));
  bluetti_power_job(false);
  char m[240];
  if (all) snprintf(m, sizeof(m), "speed: internet to Tab5 %d.%d Mbps, best second %d.%d (%s; waits in %u out %u, C6 %s, bus %d MHz)", s_i.kbps / 1000, s_i.kbps / 100 % 10, peak / 1000, peak / 100 % 10, s_i.way, hosted_rx_waits - rw, hosted_tx_waits - tw, bluetti_c6_version(), (bluetti_c6_bus_real() + 500) / 1000);
  else snprintf(m, sizeof(m), "speed: nothing came from the internet (%s)", s_i.way);
  ui_event(-1, m, "");
  s_i.state = all ? SPD_DONE : SPD_FAIL;
  vTaskDelete(nullptr);
}
void bluetti_speed_start(void) {
  if (s_i.state == SPD_RUN || s_live > 0 || bluetti_ota_state() == OTA_UPDATING) return;
  s_i = {};
  s_i.state = SPD_RUN;
  s_i.left = SECS;
  if (xTaskCreate(runner, "speed_run", 4096, nullptr, 3, nullptr) != pdPASS) s_i.state = SPD_FAIL;
}
void bluetti_speed_info(speed_info_t *o) { *o = s_i; }
unsigned bluetti_speed_waits(bool in) { return in ? hosted_rx_waits : hosted_tx_waits; }

// ---- Bluetooth: which way of running the link is the fastest here ----
const uint8_t BT_STEPS[8] = {BV_USUAL, BV_CALM, BV_QUIET, BV_2M, BV_1M, BV_ALLCH, BV_ROLE, BV_USUAL};
static bt_test_t s_bt = {0, 8, false, 0, {-1, -1, -1, -1, -1, -1, -1, -1}, {}, {}, {}};
static bool bt_there(int sec) {
  for (int i = 0; i < sec * 5; i++) {
    if (bluetti_net_is_bt() && !bluetti_dongle_usb()) return true;
    vTaskDelay(pdMS_TO_TICKS(200));
  }
  return false;
}
static void bt_runner(void *) {
  static const char *const N[BV_N] = {"as usual", "BLUETTI slower", "BLUETTI slower, no looking", "2 Mbps packets", "1 Mbps packets", "all channels", "other role"};
  for (int k = 0; k < s_bt.steps; k++) {
    s_bt.step = k;
    const int v = BT_STEPS[k];
    bluetti_dongle_var_test(v);
    if (!bt_there(30)) { s_bt.kbps[k] = -2; continue; }
    vTaskDelay(pdMS_TO_TICKS(3500));
    for (int i = 0; i < 100 && s_live > 0; i++) vTaskDelay(pdMS_TO_TICKS(100));
    bluetti_speed_start();
    for (int i = 0; i < 400 && s_i.state == SPD_RUN; i++) vTaskDelay(pdMS_TO_TICKS(100));
    bt_link_t l;
    bluetti_dongle_link(&l);
    s_bt.rssi[k] = l.rssi;
    s_bt.role[k] = l.role;
    s_bt.ptype[k] = l.ptype;
    s_bt.kbps[k] = l.up ? s_i.kbps : -2;
    char m[160];
    snprintf(m, sizeof(m), "bt test %d: %s: %d kbps, best second %d (role %d, rssi %d, quality %d, packets %04X, rest %d)", k + 1, N[v], s_bt.kbps[k], s_i.peak, l.role, l.rssi, l.lq, l.ptype, l.sniff);
    ui_event(-1, m, "");
  }
  // clearly better than the usual way, measured before and after
  const int a = s_bt.kbps[0], b = s_bt.kbps[7];
  const int base = a > b ? a : b;
  int best = 0;
  for (int k = 1; k < 7; k++) if (s_bt.kbps[k] > 0 && s_bt.kbps[k] > s_bt.kbps[best] && s_bt.kbps[k] * 5 > base * 6) best = k;
  s_bt.best = best;
  bluetti_dongle_var_keep(BT_STEPS[best]);
  bluetti_dongle_var_test(-1);
  char m[80];
  snprintf(m, sizeof(m), "bt test: kept: %s", N[BT_STEPS[best]]);
  ui_event(-1, m, "");
  s_bt.run = false;
  vTaskDelete(nullptr);
}
int bluetti_bt_test_start(void) {
  if (s_bt.run || s_i.state == SPD_RUN || s_live > 0 || bluetti_ota_state() == OTA_UPDATING) return 2;
  if (!bluetti_net_is_bt() || bluetti_dongle_usb()) return 1;
  for (int k = 0; k < 8; k++) s_bt.kbps[k] = -1;
  s_bt.step = s_bt.best = 0;
  s_bt.run = true;
  if (xTaskCreate(bt_runner, "bt_test", 4096, nullptr, 3, nullptr) != pdPASS) { s_bt.run = false; return 2; }
  return 0;
}
void bluetti_bt_test_info(bt_test_t *o) { *o = s_bt; }
