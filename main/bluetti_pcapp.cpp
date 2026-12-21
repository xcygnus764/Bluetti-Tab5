// Saves the Windows app (DisplayPlusCollector.exe) from GitHub to the SD card,
// so it can be taken to a PC on the card. FATFS long names are off, so the
// file is PC/DPCOLL.EXE (rename it on the PC if you like).
#include "bluetti_pcapp.h"

#include <cstdio>
#include <cstring>
#include <sys/stat.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PCAPP_URL "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/tools/DisplayPlusCollector.exe"
#define PCAPP_DIR "/sdcard/PC"
#define PCAPP_TMP "/sdcard/PC/DPCOLL.TMP"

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

static void task(void *) {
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
    for (;;) {
      int n = esp_http_client_read(c, buf, 16384);
      if (n < 0) { ok = false; break; }
      if (n == 0) {
        if (esp_http_client_is_complete_data_received(c)) break;
        vTaskDelay(pdMS_TO_TICKS(20));
        continue;
      }
      if (fwrite(buf, 1, n, f) != (size_t)n) { ok = false; break; }
      got += n;
      if (len > 0) s_pct = (int)(got * 100 / len);
    }
    fclose(f);
    f = nullptr;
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
    ESP_LOGI(T, "saved %lld bytes to %s", (long long)got, PCAPP_FILE);
    s_pct = 100;
    s_state = PCAPP_DONE;
  } while (0);
  if (f) fclose(f);
  if (c) { esp_http_client_close(c); esp_http_client_cleanup(c); }
  free(buf);
  vTaskDelete(nullptr);
}

void bluetti_pcapp_start(void) {
  if (s_state == PCAPP_BUSY) return;
  s_err[0] = 0;
  s_pct = 0;
  s_state = PCAPP_BUSY;
  if (xTaskCreateWithCaps(task, "pcapp", 8192, nullptr, 3, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
    fail("low memory - restart the Tab5");
}
