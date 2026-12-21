// Keeps the Windows app (DisplayPlusCollector.exe) on the SD card, so it can be
// taken to a PC on the card. FATFS long names are off, so the file is
// PC/DPCOLL.EXE (rename it on the PC if you like).
// Automatic: a while after Wi-Fi is up, then every 12 hours, the Tab5 reads
// tools/DisplayPlusCollector.txt ("<version> <size> <md5>") and downloads the
// app only when the card does not have that one yet (PC/DPCOLL.TXT).
#include "bluetti_pcapp.h"

#include <cstdio>
#include <cstring>
#include <sys/stat.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mbedtls/md5.h"
#include "bluetti_ota.h"
#include "bluetti_wifi.h"
#include "bluetti_c6.h"
#include "bluetti_subfw.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PCAPP_URL "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/tools/DisplayPlusCollector.exe"
#define PCAPP_DIR "/sdcard/PC"
#define PCAPP_TMP "/sdcard/PC/DPCOLL.TMP"
#define PCAPP_VER_URL "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/tools/DisplayPlusCollector.txt"
#define PCAPP_VER "/sdcard/PC/DPCOLL.TXT"

static const char *T = "pcapp";
static volatile int s_state = PCAPP_IDLE, s_pct = 0;
static char s_err[64];

int bluetti_pcapp_state(void) { return s_state; }
int bluetti_pcapp_pct(void) { return s_pct; }
const char *bluetti_pcapp_error(void) { return s_err; }

static void fail(const char *why) {
  snprintf(s_err, sizeof(s_err), "%s", why);
  ESP_LOGW(T, "%s", why);
  s_state = PCAPP_ERROR;
}

static bool s_auto = false;  // this run was started by the timer
static char s_want[96];       // the published "<version> <size> <md5>" line

// the published line, or "" on failure
static bool fetch_ver(char *out, size_t n) {
  char url[200];
  snprintf(url, sizeof(url), PCAPP_VER_URL "?cb=%u", (unsigned)(esp_timer_get_time() / 1000000));
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 15000;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  bool ok = false;
  if (c && esp_http_client_open(c, 0) == ESP_OK) {
    esp_http_client_fetch_headers(c);
    int r = esp_http_client_read_response(c, out, n - 1);
    if (esp_http_client_get_status_code(c) == 200 && r > 0) {
      out[r] = 0;
      for (char *p = out; *p; p++)
        if (*p == '\r' || *p == '\n') { *p = 0; break; }
      ok = out[0] != 0;
    }
  }
  if (c) { esp_http_client_close(c); esp_http_client_cleanup(c); }
  return ok;
}

static void task(void *) {
  // what is published, and does the card already have it?
  s_want[0] = 0;
  if (fetch_ver(s_want, sizeof(s_want))) {
    char have[96] = "";
    struct stat st;
    if (FILE *v = fopen(PCAPP_VER, "rb")) {
      size_t r = fread(have, 1, sizeof(have) - 1, v);
      have[r] = 0;
      fclose(v);
      for (char *p = have; *p; p++)
        if (*p == '\r' || *p == '\n') { *p = 0; break; }
    }
    if (s_auto && strcmp(have, s_want) == 0 && stat(PCAPP_FILE, &st) == 0) {
      s_state = PCAPP_DONE;  // up to date: nothing to download
      s_pct = 100;
      vTaskDelete(nullptr);
      return;
    }
  } else if (s_auto) {
    s_state = PCAPP_IDLE;  // no answer: try at the next turn, quietly
    vTaskDelete(nullptr);
    return;
  }
  char url[200];
  snprintf(url, sizeof(url), PCAPP_URL "?cb=%u", (unsigned)(esp_timer_get_time() / 1000000));
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 20000;
  cfg.buffer_size = 4096;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  char *buf = (char *)heap_caps_malloc(16384, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  FILE *f = nullptr;
  do {
    if (!c || !buf) { fail("not enough memory"); break; }
    if (esp_http_client_open(c, 0) != ESP_OK) { fail("no connection"); break; }
    int64_t len = esp_http_client_fetch_headers(c);
    int st = esp_http_client_get_status_code(c);
    if (st != 200) { snprintf(s_err, sizeof(s_err), "server %d", st); s_state = PCAPP_ERROR; break; }
    mkdir(PCAPP_DIR, 0775);
    f = fopen(PCAPP_TMP, "wb");
    if (!f) { fail("cannot write to the SD card"); break; }
    int64_t got = 0;
    bool ok = true;
    mbedtls_md5_context md;
    mbedtls_md5_init(&md);
    mbedtls_md5_starts(&md);
    for (;;) {
      int n = esp_http_client_read(c, buf, 16384);
      if (n < 0) { ok = false; break; }
      if (n == 0) {
        if (esp_http_client_is_complete_data_received(c)) break;
        vTaskDelay(pdMS_TO_TICKS(20));
        continue;
      }
      if (fwrite(buf, 1, n, f) != (size_t)n) { ok = false; break; }
      mbedtls_md5_update(&md, (const unsigned char *)buf, n);
      got += n;
      if (len > 0) s_pct = (int)(got * 100 / len);
    }
    fclose(f);
    f = nullptr;
    unsigned char h[16];
    mbedtls_md5_finish(&md, h);
    mbedtls_md5_free(&md);
    char hex[33];
    for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
    if (ok && s_want[0] && !strstr(s_want, hex)) ok = false;  // not the published file
    // a Windows program starts with "MZ"
    FILE *chk = ok ? fopen(PCAPP_TMP, "rb") : nullptr;
    char mz[2] = {0, 0};
    if (chk) { fread(mz, 1, 2, chk); fclose(chk); }
    if (!ok || got < 100000 || (len > 0 && got != len) || mz[0] != 'M' || mz[1] != 'Z') {
      remove(PCAPP_TMP);
      fail("download incomplete, try again");
      break;
    }
    remove(PCAPP_FILE);
    if (rename(PCAPP_TMP, PCAPP_FILE) != 0) { fail("cannot write to the SD card"); break; }
    if (s_want[0])
      if (FILE *v = fopen(PCAPP_VER, "wb")) { fprintf(v, "%s\n", s_want); fclose(v); }
    ESP_LOGI(T, "saved %lld bytes to %s", (long long)got, PCAPP_FILE);
    s_pct = 100;
    s_state = PCAPP_DONE;
  } while (0);
  if (f) fclose(f);
  if (c) { esp_http_client_close(c); esp_http_client_cleanup(c); }
  free(buf);
  vTaskDelete(nullptr);
}

static void start(bool autoRun) {
  if (s_state == PCAPP_BUSY) return;
  s_auto = autoRun;
  s_err[0] = 0;
  s_pct = 0;
  s_state = PCAPP_BUSY;
  if (xTaskCreateWithCaps(task, "pcapp", 8192, nullptr, 3, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
    fail("low memory - restart the Tab5");
}

void bluetti_pcapp_start(void) { start(false); }

// From the screen loop: a check 2 minutes after Wi-Fi is up, then every 12 h,
// never while something else is downloading or writing.
void bluetti_pcapp_tick(bool sdOk) {
  static int64_t next = 0, upSince = 0;
  int64_t now = esp_timer_get_time();
  if (bluetti_wifi_state() != BW_CONNECTED) { upSince = 0; return; }
  if (!upSince) upSince = now;
  if (!sdOk || s_state == PCAPP_BUSY || now - upSince < 120000000LL || now < next) return;
  if (bluetti_ota_state() == OTA_UPDATING || bluetti_ota_state() == OTA_CHECKING || bluetti_c6_busy() || bluetti_subfw_busy())
    return;
  next = now + 12LL * 3600 * 1000000;
  start(true);
}
