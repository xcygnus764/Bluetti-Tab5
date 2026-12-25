// See bluetti_subfw.h.
#include "bluetti_camhold.h"
#include "bluetti_subfw.h"

#include <cstdio>
#include <cstring>

#include "bluetti_ota.h"
#include "bluetti_relay.h"
#include "bluetti_wifi.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "mbedtls/md5.h"
#include "rom_flash.h"

// latest.txt holds one line: <number> <size> <md5 of sub_unit_v<number>.bin>
// The number is part of the .bin name, so a cached older file is never mixed up.
#define SUB_BASE "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/cores3/"
// The standalone CoreS3 program (bluetti-cores3): flash.txt = "<version> <size> <md5>"
// of the whole-flash image bluetti-cores3-merged.bin (written at 0x0), per channel.
#define SOLO_BASE "https://raw.githubusercontent.com/xcygnus764/bluetti-cores3/main/ota/"
// The StickS3 as a Wi-Fi relay (relay-sticks3/): the same kind of file, one channel.
#define STICK_BASE "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/stick/"
// The same on a CoreS3, with the Bluetooth dongle on its own USB-C socket.
#define C3R_BASE "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/cores3-relay/"
#define REMOTE_BASE "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/stick-remote/"
static volatile int s_kind = 0;  // 4 StickS3 remote for the units, 0 sub unit, 1 standalone, 2 StickS3 relay, 3 CoreS3 relay
static char s_ver[24];           // standalone version text

static const char *T = "subfw";
static volatile subfw_state_t s_state = SUBFW_IDLE;
static volatile int s_pct, s_latest;
static int s_size;
static char s_md5[33], s_error[80];
static TaskHandle_t s_task;
enum { JOB_CHECK = 1, JOB_INSTALL = 2 };

subfw_state_t bluetti_subfw_state(void) { return s_state; }
bool bluetti_subfw_busy(void) { return s_state >= SUBFW_DOWNLOAD && s_state <= SUBFW_VERIFY; }
int bluetti_subfw_progress(void) { return s_pct; }
int bluetti_subfw_latest(void) { return s_latest; }
const char *bluetti_subfw_error(void) { return s_error; }

static void fail(const char *why) {
  snprintf(s_error, sizeof(s_error), "%s", why);
  ESP_LOGW(T, "%s", why);
  s_state = SUBFW_ERROR;
}

// Read a file into buf. Returns the bytes read, or -1 with s_error set.
static int fetch(const char *leaf, uint8_t *buf, int cap, bool progress) {
  char url[200];
  if (s_kind == 2) snprintf(url, sizeof(url), STICK_BASE "%s?cb=%u", leaf, (unsigned)esp_log_timestamp());
  else if (s_kind == 4) snprintf(url, sizeof(url), REMOTE_BASE "%s?cb=%u", leaf, (unsigned)esp_log_timestamp());
  else if (s_kind == 3) snprintf(url, sizeof(url), C3R_BASE "%s?cb=%u", leaf, (unsigned)esp_log_timestamp());
  else if (s_kind) snprintf(url, sizeof(url), SOLO_BASE "beta/%s?cb=%u", leaf, (unsigned)esp_log_timestamp());
  else snprintf(url, sizeof(url), SUB_BASE "%s?cb=%u", leaf, (unsigned)esp_log_timestamp());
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
  char line[80] = "";
  int n = fetch(s_kind ? "flash.txt" : "latest.txt", (uint8_t *)line, sizeof(line) - 1, false);
  if (n < 0) {
    s_state = SUBFW_ERROR;
    return false;
  }
  line[n] = 0;
  int ver = 0, size = 0;
  char md5[33] = "";
  bool parsed;
  if (s_kind) {
    char v[24] = "";
    parsed = sscanf(line, "%23s %d %32[0-9a-f]", v, &size, md5) == 3;
    if (parsed) {
      snprintf(s_ver, sizeof(s_ver), "%s", v);
      ver = 1;
    }
  } else {
    parsed = sscanf(line, "%d %d %32[0-9a-f]", &ver, &size, md5) == 3;
  }
  if (!parsed || ver < 1 || strlen(md5) != 32 || size < 100000 || size > 8000000 || size % 4) {
    fail("version file not readable");
    return false;
  }
  s_size = size;
  memcpy(s_md5, md5, sizeof(s_md5));
  s_latest = ver;
  return true;
}

static void on_stage(int st, int pct) {
  s_pct = pct;
  s_state = st == romflash::ST_CONNECT ? SUBFW_CONNECT
            : st == romflash::ST_ERASE ? SUBFW_ERASE
            : st == romflash::ST_WRITE ? SUBFW_WRITE
                                       : SUBFW_VERIFY;
}

static void install(void) {
  if (!lookup()) return;  // always the newest, also when the screen was open for long
  const int size = s_size;
  uint8_t *img = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!img) return fail("not enough memory");
  char leaf[40];
  if (s_kind) snprintf(leaf, sizeof(leaf), s_kind == 4 ? "stick-remote-merged.bin" : s_kind == 3 ? "cores3-relay-merged.bin" : s_kind == 2 ? "stick-relay-merged.bin" : "bluetti-cores3-merged.bin");
  else snprintf(leaf, sizeof(leaf), "sub_unit_v%d.bin", (int)s_latest);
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
    // 0xE9 = ESP image, chip id 9 = ESP32-S3
    ok = n == size && strcmp(hex, s_md5) == 0 && img[0] == 0xE9 && img[12] == 9;
    if (!ok) snprintf(s_error, sizeof(s_error), "download incomplete, try again");
  }
  if (!ok) {
    s_state = SUBFW_ERROR;
  } else {
    char err[sizeof(s_error)] = "";
    // The standalone program keeps its settings (units, Wi-Fi, the pairing with
    // this Tab5): they are in its nvs partition, empty (0xFF) in the image.
    size_t from = 0, to = 0;
    if (s_kind && size > 0xE000) {
      from = 0x9000;
      to = 0xE000;
      for (size_t i = from; i < to; i++)
        if (img[i] != 0xFF) from = to = 0;
    }
    if (bluetti_relay_flash(img, size, from, to, on_stage, err, sizeof(err))) s_state = SUBFW_DONE;
    else fail(err);
  }
  heap_caps_free(img);
}

static void task(void *) {
  for (;;) {
    uint32_t job = 0;
    xTaskNotifyWait(0, UINT32_MAX, &job, portMAX_DELAY);
    if (job == JOB_INSTALL) install();
    else if (lookup()) s_state = SUBFW_READY;
  }
}
static void start(uint32_t job, subfw_state_t st) {
  if (bluetti_subfw_busy() || s_state == SUBFW_CHECKING) return;
  if (bluetti_ota_state() == OTA_UPDATING) return fail("the Tab5 is being updated");
  if (bluetti_wifi_state() != BW_CONNECTED) return fail("Wi-Fi not connected");
  // Stack in PSRAM: the program itself runs from there (XIP), see bluetti_relay.cpp
  if (!s_task && xTaskCreateWithCaps(task, "subfw", 10240, nullptr, 4, &s_task, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    s_task = nullptr;
    return fail("low memory - restart the Tab5");
  }
  s_error[0] = 0;
  s_pct = 0;
  s_state = st;
  xTaskNotify(s_task, job, eSetValueWithOverwrite);
}
void bluetti_subfw_check(void) { start(JOB_CHECK, SUBFW_CHECKING); }
void bluetti_subfw_install(void) { start(JOB_INSTALL, SUBFW_DOWNLOAD); }
void bluetti_subfw_set_kind(int kind) {
  if (bluetti_subfw_busy() || s_state == SUBFW_CHECKING) return;
  s_kind = kind >= 0 && kind <= 4 ? kind : 0;
  s_latest = 0;
  s_ver[0] = 0;
  s_state = SUBFW_IDLE;
}
int bluetti_subfw_kind(void) { return s_kind; }
const char *bluetti_subfw_version_text(void) { return s_ver; }
