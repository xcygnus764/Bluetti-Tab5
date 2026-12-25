// See bluetti_c6.h.
#include "bluetti_camhold.h"
#include "bluetti_c6.h"

#include <cctype>
#include <cstdio>
#include <cstring>

#include "bluetti_ble.h"
#include "bluetti_ota.h"
#include "bluetti_wifi.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_hosted.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "mbedtls/md5.h"

// latest.txt holds one line: <version> <size> <md5 of c6_<version>.bin>
// The version is part of the .bin name, so a cached older file is never mixed up.
extern "C" void ui_event(int unit, const char *what, const char *src);
#define C6_BASE "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/c6/"

static const char *T = "c6fw";
static volatile c6fw_state_t s_state = C6FW_IDLE;
static volatile int s_pct;
static int s_size;
static char s_md5[33], s_error[96], s_latest[16], s_ver[16];
static volatile int s_links = 3;  // until the version is known: what the factory firmware holds
static TaskHandle_t s_task;
enum { JOB_CHECK = 1, JOB_INSTALL = 2, JOB_PROBE = 3, JOB_BTON = 4 };
// Which version file an install follows: latest.txt (our 8-link build) or
// std.txt (the same esp-hosted with the factory Bluetooth settings: 3 links),
// the way back for comparing (e.g. Wi-Fi speed).
static const char *s_file = "latest.txt";
static volatile bool s_swap = false;  // the C6 was given a new firmware, restart pending

const char *bluetti_c6_version(void) { return s_ver; }
int bluetti_c6_links(void) { return s_links; }
c6fw_state_t bluetti_c6_state(void) { return s_state; }
bool bluetti_c6_busy(void) { return s_state >= C6FW_DOWNLOAD && s_state <= C6FW_RESTART; }
int bluetti_c6_progress(void) { return s_pct; }
const char *bluetti_c6_latest(void) { return s_latest; }
const char *bluetti_c6_error(void) { return s_error; }

static void fail(const char *why) {
  snprintf(s_error, sizeof(s_error), "%s", why);
  ESP_LOGW(T, "%s", why);
  s_state = C6FW_ERROR;
}

static void probe(void) {
  esp_hosted_coprocessor_fwver_t v = {};
  if (esp_hosted_get_coprocessor_fwversion(&v) == 0 && (v.major1 || v.minor1 || v.patch1)) {
    snprintf(s_ver, sizeof(s_ver), "%u.%u.%u", (unsigned)v.major1, (unsigned)v.minor1, (unsigned)v.patch1);
    // Our builds use patch 80+ (patch / 10 = links); anything else keeps the factory 3.
    int n = (v.major1 == 2 && v.patch1 >= 50) ? (int)(v.patch1 / 10) : 3;  // 50: 5 links, 80: 8 links
    s_links = n < 3 ? 3 : n > 8 ? 8 : n;
  } else {
    snprintf(s_ver, sizeof(s_ver), "old");  // factory firmware: reports no version
    s_links = 3;
  }
  ESP_LOGI(T, "C6 firmware %s, %d BLE links", s_ver, s_links);
}

// Read a file into buf. Returns the bytes read, or -1 with s_error set.
static int fetch(const char *leaf, uint8_t *buf, int cap, bool progress) {
  char url[200];
  snprintf(url, sizeof(url), C6_BASE "%s?cb=%u", leaf, (unsigned)esp_log_timestamp());
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 15000;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  int got = -1;
  if (c && esp_http_client_open(c, 0) == ESP_OK) {
    esp_http_client_fetch_headers(c);
    int st = esp_http_client_get_status_code(c);
    if (st == 200) {
      for (got = 0; got < cap;) {
        int want = cap - got < 8192 ? cap - got : 8192;
        int k = esp_http_client_read(c, (char *)buf + got, want);
        if (k <= 0) break;
        got += k;
        if (progress) s_pct = (int)((int64_t)got * 100 / cap);
      }
    } else {
      snprintf(s_error, sizeof(s_error), "GitHub answered %d", st);
    }
  } else {
    snprintf(s_error, sizeof(s_error), "no connection to GitHub");
  }
  if (c) {
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
  }
  return got;
}

static bool lookup(void) {
  char line[96] = "";
  int n = fetch(s_file, (uint8_t *)line, sizeof(line) - 1, false);
  if (n < 0) {
    s_state = C6FW_ERROR;
    return false;
  }
  line[n] = 0;
  char ver[16] = "";
  int size = 0;
  char md5[33] = "";
  if (sscanf(line, "%15[0-9.] %d %32[0-9a-fA-F]", ver, &size, md5) != 3 || strlen(md5) != 32 || size < 100000 ||
      size > 1900000) {
    fail("version file not readable");
    return false;
  }
  s_size = size;
  for (char *c = md5; *c; c++) *c = (char)tolower((unsigned char)*c);
  memcpy(s_md5, md5, sizeof(s_md5));
  snprintf(s_latest, sizeof(s_latest), "%s", ver);
  return true;
}

// After the BLE links are dropped the Tab5 must restart either way.
static void restart_soon(int ms) {
  vTaskDelay(pdMS_TO_TICKS(ms));
  esp_restart();
}

static void install(void) {
  bluetti_camera_hold(true);  // ends in a restart: the camera can go off now
  // The version decides nothing for the write itself, but read it now in case the
  // probe at start-up never ran (it waits for Bluetooth, which may be what is broken).
  if (!s_ver[0]) probe();
  if (!lookup()) return;
  const int size = s_size;
  uint8_t *img = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!img) return fail("not enough memory");
  char leaf[40];
  snprintf(leaf, sizeof(leaf), "c6_%s.bin", s_latest);
  bool ok = false;
  s_error[0] = 0;
  for (int t = 0; t < 3 && !ok; t++) {
    if (t) vTaskDelay(pdMS_TO_TICKS(2000));
    s_pct = 0;
    int n = fetch(leaf, img, size, true);
    if (n < 0) continue;
    uint8_t h[16];
    char hex[33];
    mbedtls_md5(img, n, h);
    for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
    // 0xE9 = ESP app image, chip id 13 = ESP32-C6
    ok = n == size && strcmp(hex, s_md5) == 0 && img[0] == 0xE9 && (img[12] | img[13] << 8) == 13;
    if (n != size) snprintf(s_error, sizeof(s_error), "download cut off (%d of %d bytes), try again", n, size);
    else if (!ok) snprintf(s_error, sizeof(s_error), "downloaded file does not check out, try again");
  }
  if (!ok) {
    heap_caps_free(img);
    s_state = C6FW_ERROR;
    return;
  }

  // Writing goes over the same SDIO link as Bluetooth: drop the units first.
  s_state = C6FW_WRITE;
  s_pct = 0;
  bluetti_ble_prepare_reboot();
  vTaskDelay(pdMS_TO_TICKS(1500));
  esp_err_t err = esp_hosted_slave_ota_begin();
  if (err != ESP_OK) {
    heap_caps_free(img);
    fail("the C6 refused the update (its firmware cannot be updated from the Tab5)");
    return restart_soon(8000);
  }
  const int CHUNK = 1480;
  for (int off = 0; off < size && err == ESP_OK; off += CHUNK) {
    int k = size - off < CHUNK ? size - off : CHUNK;
    err = esp_hosted_slave_ota_write(img + off, (uint32_t)k);
    s_pct = (int)((int64_t)(off + k) * 100 / size);
  }
  heap_caps_free(img);
  s_swap = true;  // from here on the C6 restarts by itself: not a broken bus
  if (err == ESP_OK) err = esp_hosted_slave_ota_end();
  if (err != ESP_OK) {
    // otadata is only switched at the end, so the C6 keeps its old firmware
    snprintf(s_error, sizeof(s_error), "write failed (%s); the old C6 firmware stays", esp_err_to_name(err));
    ESP_LOGW(T, "%s", s_error);
    s_swap = false;
    s_state = C6FW_ERROR;
    return restart_soon(8000);
  }
  // 2.6.0 and newer only switch over on activate (ota_end leaves the old firmware
  // booting). The factory firmware already switched at the end and is restarting;
  // there activate just fails. So always ask, and only log the answer.
  err = esp_hosted_slave_ota_activate();
  ESP_LOGI(T, "activate: %s (C6 was %s)", esp_err_to_name(err), s_ver);
  ESP_LOGI(T, "C6 firmware %s written; restarting", s_latest);
  s_pct = 100;
  s_state = C6FW_RESTART;
  restart_soon(3000);  // the Tab5 restart also resets the C6 (GPIO15)
}

static void task(void *) {
  for (;;) {
    uint32_t job = 0;
    xTaskNotifyWait(0, UINT32_MAX, &job, portMAX_DELAY);
    if (job == JOB_BTON) {
      // esp-hosted 2.5.2+ firmware keeps the controller off until the host asks.
      // Both calls are harmless when it is already on (idempotent since 2.x).
      esp_err_t a = esp_hosted_bt_controller_init();
      esp_err_t b = esp_hosted_bt_controller_enable();
      ESP_LOGI(T, "C6 Bluetooth controller on: init %s, enable %s", esp_err_to_name(a), esp_err_to_name(b));
    } else if (job == JOB_PROBE) probe();
    else if (job == JOB_INSTALL) {
      install();  // returns only if it failed before the write
      if (bluetti_camera_stopped()) {
        // the camera was stopped for it and only comes back with a restart
        vTaskDelay(pdMS_TO_TICKS(10000));  // let the error show
        bluetti_ble_prepare_reboot();
        restart_soon(1500);
      }
    }
    else if (lookup()) s_state = C6FW_READY;
  }
}
static bool ensure_task(void) {
  // Stack in PSRAM: the program itself runs from there (XIP), see bluetti_relay.cpp
  if (!s_task && xTaskCreateWithCaps(task, "c6fw", 8192, nullptr, 3, &s_task, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    s_task = nullptr;
    return false;
  }
  return true;
}
static volatile bool s_btOff = false;
bool bluetti_c6_bt_off(void) {
  s_btOff = true;  // the Bluetooth host asks for it again and again: not now
  const esp_err_t e = esp_hosted_bt_controller_disable();
  char m[80];
  snprintf(m, sizeof(m), "C6 Bluetooth off for the speed test (%s)", esp_err_to_name(e));
  ui_event(-1, m, "");
  if (e != ESP_OK) s_btOff = false;
  return e == ESP_OK;
}
void bluetti_c6_bt_on(void) {
  if (s_btOff) return;
  if (ensure_task()) xTaskNotify(s_task, JOB_BTON, eSetValueWithOverwrite);
}
void bluetti_c6_probe(void) {
  if (ensure_task()) xTaskNotify(s_task, JOB_PROBE, eSetValueWithOverwrite);
}
static void start(uint32_t job, c6fw_state_t st) {
  if (bluetti_c6_busy() || s_state == C6FW_CHECKING) return;
  if (bluetti_ota_state() == OTA_UPDATING) return fail("the Tab5 is being updated");
  if (bluetti_wifi_state() != BW_CONNECTED) return fail("no internet connection");  // the iPhone over USB or Bluetooth will do
  if (!ensure_task()) return fail("low memory - restart the Tab5");
  s_error[0] = 0;
  s_pct = 0;
  s_state = st;
  xTaskNotify(s_task, job, eSetValueWithOverwrite);
}
void bluetti_c6_check(void) { s_file = "latest.txt"; start(JOB_CHECK, C6FW_CHECKING); }
void bluetti_c6_install(void) { s_file = "latest.txt"; start(JOB_INSTALL, C6FW_DOWNLOAD); }
void bluetti_c6_install_std(void) { s_file = "std.txt"; start(JOB_INSTALL, C6FW_DOWNLOAD); }
void bluetti_c6_install_mid(void) { s_file = "mid.txt"; start(JOB_INSTALL, C6FW_DOWNLOAD); }
void bluetti_c6_install_test8(void) { s_file = "test8.txt"; start(JOB_INSTALL, C6FW_DOWNLOAD); }

// ---- the C6's RAM ----
#include "esp_hosted_misc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
static volatile int s_c6Free = -1, s_c6Large = -1, s_c6Min = -1;
static void c6mem_task(void *) {
  vTaskDelay(pdMS_TO_TICKS(20000));  // after the start-up
  int fails = 0;
  bool told = false;
  for (;;) {
    esp_hosted_config_mem_monitor_t cfg = {};
    cfg.config = ESP_HOSTED_MEMMONITOR_NO_CHANGE;  // only read the current values
    esp_hosted_curr_mem_info_t cur = {};
    esp_err_t e = esp_hosted_set_mem_monitor(&cfg, &cur);
    if (!told) {  // the first answer to EVENTS, so a "C6: -" can be explained
      told = true;
      char m[160];
      snprintf(m, sizeof(m), "C6 RAM: %s - internal free %u B, largest %u B, total free %u B", esp_err_to_name(e),
               (unsigned)cur.curr_internal.cap_8bit.free_size, (unsigned)cur.curr_internal.cap_8bit.largest_free_block,
               (unsigned)cur.curr_total_heap_size);
      ui_event(-1, m, "");
    }
    if (e == ESP_OK && (cur.curr_internal.cap_8bit.free_size || cur.curr_total_heap_size)) {
      if (!cur.curr_internal.cap_8bit.free_size) cur.curr_internal.cap_8bit.free_size = cur.curr_total_heap_size;
      int f = (int)(cur.curr_internal.cap_8bit.free_size / 1024);
      s_c6Free = f;
      s_c6Large = (int)(cur.curr_internal.cap_8bit.largest_free_block / 1024);
      if (s_c6Min < 0 || f < s_c6Min) s_c6Min = f;
      fails = 0;
    } else if (++fails >= 3) {
      break;  // this C6 program cannot tell: stop asking
    }
    vTaskDelay(pdMS_TO_TICKS(30000));
  }
  vTaskDelete(nullptr);
}
void bluetti_c6_mem_start(void) {
  xTaskCreateWithCaps(c6mem_task, "c6mem", 4096, nullptr, 1, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
bool bluetti_c6_mem(int *freeKB, int *largestKB, int *minFreeKB) {
  if (s_c6Free < 0) return false;
  if (freeKB) *freeKB = s_c6Free;
  if (largestKB) *largestKB = s_c6Large;
  if (minFreeKB) *minFreeKB = s_c6Min;
  return true;
}

// ---- the bus between the ESP32-P4 and the C6 (SDIO, 4 lines): 20 or 40 MHz ----
// 40 is a trial (beta): the most the C6's side is made for, and on this board not
// tried before. A bus that does not work means no Wi-Fi and no Bluetooth, so 40
// goes back to 20 by itself: when the link broke while at 40, when two starts in
// a row did not last a minute, or when the C6 did not answer within 90 s.
#include "bluetti_wifi.h"
#include "bluetti_web.h"
#include "esp_attr.h"
#include "nvs.h"
extern "C" volatile int hosted_sdio_khz, hosted_sdio_real_khz;  // scripts/patch_hosted.py
static RTC_NOINIT_ATTR uint32_t s_busBroke;
static const uint32_t BUS_BROKE = 0xB05B40E5;
// Not when the C6 restarts into the firmware just written: that put the bus back to
// 20 MHz for nothing (nonchan 2026-12-25 14:38, 2026-12-24 21:27).
extern "C" void hosted_link_broke(void) { if (!s_swap) s_busBroke = BUS_BROKE; }
static volatile bool s_bus40 = false;
static char s_busNote[96] = "";  // for the log, once it runs
static void bus_save(int mhz, int tries) {
  nvs_handle_t h;
  if (nvs_open("c6bus", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "mhz", mhz);
  nvs_set_i32(h, "tries", tries);
  nvs_commit(h);
  nvs_close(h);
}
static void bus_watch(void *) {
  vTaskDelay(pdMS_TO_TICKS(15000));
  if (s_busNote[0]) ui_event(-1, s_busNote, "");
  for (int s = 15; s_bus40; s += 5) {
    const bool there = bluetti_wifi_available() || s_ver[0];
    if (there && s >= 60) {
      bus_save(40, 0);
      char m[80];
      snprintf(m, sizeof(m), "C6 bus: 40 MHz works (real %d.%d MHz)", hosted_sdio_real_khz / 1000, hosted_sdio_real_khz / 100 % 10);
      ui_event(-1, m, "");
      break;
    }
    if (!there && s >= 90) {
      bus_save(20, 0);
      ui_event(-1, "C6 bus: no answer at 40 MHz - back to 20, restarting", "");
      bluetti_ble_prepare_reboot();
      restart_soon(1500);
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(5000));
  }
  vTaskDelete(nullptr);
}
void bluetti_c6_bus_begin(void) {  // after the NVS, before the Wi-Fi and the Bluetooth start
  int32_t mhz = 20, tries = 0;
  nvs_handle_t h;
  if (nvs_open("c6bus", NVS_READONLY, &h) == ESP_OK) {
    nvs_get_i32(h, "mhz", &mhz);
    nvs_get_i32(h, "tries", &tries);
    nvs_close(h);
  }
  const bool broke = s_busBroke == BUS_BROKE;
  s_busBroke = 0;
  if (mhz == 40 && (broke || tries >= 2)) {
    snprintf(s_busNote, sizeof(s_busNote), "C6 bus: %s at 40 MHz - back to 20", broke ? "the link broke" : "two starts did not last");
    mhz = 20;
    bus_save(20, 0);
  } else if (broke) snprintf(s_busNote, sizeof(s_busNote), "C6 bus: the link broke at 20 MHz, that was the restart");
  s_bus40 = mhz == 40;
  if (s_bus40) {
    bus_save(40, (int)tries + 1);
    hosted_sdio_khz = 40000;
  }
  if (s_bus40 || s_busNote[0]) xTaskCreate(bus_watch, "c6bus", 4096, nullptr, 1, nullptr);
}
int bluetti_c6_bus(void) { return s_bus40 ? 40 : 20; }
int bluetti_c6_bus_real(void) { return hosted_sdio_real_khz; }
void bluetti_c6_bus_set(int mhz) {  // restarts
  bus_save(mhz == 40 ? 40 : 20, 0);
  ui_event(-1, mhz == 40 ? "C6 bus: 40 MHz from the next start (trial), restarting" : "C6 bus: 20 MHz from the next start, restarting", "");
  xTaskCreate([](void *) {
    bluetti_ble_prepare_reboot();
    restart_soon(1000);
    vTaskDelete(nullptr);
  }, "c6busr", 4096, nullptr, 2, nullptr);
}

// ---- what the C6 is busy with ----
static c6stat_t s_stat;
static volatile bool s_statNew = false;
static void on_stat(uint32_t, const uint8_t *d, size_t n, void *) {
  if (n != sizeof(s_stat)) return;
  memcpy(&s_stat, d, n);
  s_statNew = true;
}
bool bluetti_c6_stat_ok(void) {
  int a = 0, b = 0, c = 0;
  return sscanf(s_ver, "%d.%d.%d", &a, &b, &c) == 3 && a == 2 && b == 13 && c >= 83 && c < 90;
}
static bool stat_ask(uint8_t what) {
  if (!bluetti_c6_stat_ok()) return false;
  static bool reg = false;
  if (!reg) reg = esp_hosted_register_custom_callback(C6STAT_ANSWER, on_stat, nullptr) == ESP_OK;
  return reg && esp_hosted_send_custom_data(C6STAT_ASK, &what, 1) == ESP_OK;
}
bool bluetti_c6_stat_start(void) { return stat_ask(1); }
bool bluetti_c6_stat_get(c6stat_t *o) {
  s_statNew = false;
  if (!stat_ask(2)) return false;
  for (int i = 0; i < 150 && !s_statNew; i++) vTaskDelay(pdMS_TO_TICKS(10));
  if (!s_statNew || s_stat.ver != C6STAT_VER) return false;
  *o = s_stat;
  return true;
}
