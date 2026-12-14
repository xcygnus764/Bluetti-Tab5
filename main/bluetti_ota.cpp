#include "bluetti_ota.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_ota_ops.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_crt_bundle.h"

#include "bluetti_wifi.h"
#include "bluetti_ble.h"

// ====== set the channel when cutting a build (the version is automatic) ======
#define FW_CHANNEL "beta"   // "beta" for test builds, "release" for public
// =============================================================================

// Public GitHub path. The channel folder is appended at run time.
#define OTA_BASE "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/"

static const char *T = "ota";

// The firmware version is derived automatically from the build date + time as
// "YYYY-MM-DD.HHMMSS": every build is unique and newer builds sort AFTER older
// ones by a plain string compare, so there is no manual version to bump. When
// publishing, set ota/<channel>/latest.txt to this exact string (it is shown on
// the FIRMWARE screen and printed to the boot log).
static const char *fw_version(void) {
  static char v[24] = {0};
  if (!v[0]) {
    static const char *mons = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4] = {__DATE__[0], __DATE__[1], __DATE__[2], 0};  // __DATE__ = "Mmm DD YYYY"
    const char *p = strstr(mons, mon);
    int m = p ? (int)((p - mons) / 3) + 1 : 0;
    int day = atoi(__DATE__ + 4);
    int year = atoi(__DATE__ + 7);
    int hh = atoi(__TIME__);          // __TIME__ = "HH:MM:SS"
    int mm = atoi(__TIME__ + 3);
    int ss = atoi(__TIME__ + 6);
    // modulo-bound each field so -Wformat-truncation can see they are small
    snprintf(v, sizeof(v), "%04u-%02u-%02u.%02u%02u%02u",
             (unsigned)year % 10000u, (unsigned)m % 100u, (unsigned)day % 100u,
             (unsigned)hh % 100u, (unsigned)mm % 100u, (unsigned)ss % 100u);
  }
  return v;
}

static volatile ota_state_t s_state = OTA_IDLE;
static volatile int s_progress = 0;
static char s_latest[32] = "";
static char s_error[64] = "";
static volatile bool s_busy = false;  // a check/apply task is running

const char *bluetti_ota_version(void) { return fw_version(); }
const char *bluetti_ota_channel(void) { return FW_CHANNEL; }
ota_state_t bluetti_ota_state(void) { return s_state; }
int bluetti_ota_progress(void) { return s_progress; }
const char *bluetti_ota_latest(void) { return s_latest; }
const char *bluetti_ota_error(void) { return s_error; }

static void url_for(char *out, size_t n, const char *leaf) {
  // Append a unique query string. raw.githubusercontent.com caches via its CDN
  // for ~5 min, so right after a publish it can hand back a stale latest.txt or
  // an old .bin. GitHub ignores the query but keys its cache on the full URL, so
  // a fresh value each call defeats the stale cache.
  snprintf(out, n, OTA_BASE "%s/%s?cb=%u", FW_CHANNEL, leaf, (unsigned)esp_log_timestamp());
}

void bluetti_ota_begin(void) {
  // If this image booted as a pending OTA, confirm it so the bootloader keeps
  // it (otherwise rollback reverts on the next reset).
  const esp_partition_t *run = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  if (run && esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
    esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(T, "running image marked valid (%s, %s)", run->label, fw_version());
  }
}

// ---- version check ----
static void check_task(void *) {
  s_state = OTA_CHECKING;
  s_error[0] = 0;
  char url[200];
  url_for(url, sizeof(url), "latest.txt");

  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;  // verify GitHub's TLS cert
  cfg.timeout_ms = 15000;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  char body[48] = "";
  bool ok = false;
  if (c && esp_http_client_open(c, 0) == ESP_OK) {
    esp_http_client_fetch_headers(c);
    int st = esp_http_client_get_status_code(c);
    int n = esp_http_client_read_response(c, body, sizeof(body) - 1);
    if (st == 200 && n > 0) {
      body[n] = 0;
      // keep the first line, trim trailing whitespace
      for (char *p = body; *p; p++)
        if (*p == '\r' || *p == '\n') { *p = 0; break; }
      for (int i = (int)strlen(body) - 1; i >= 0 && (body[i] == ' ' || body[i] == '\t'); i--) body[i] = 0;
      ok = body[0] != 0;
    } else {
      snprintf(s_error, sizeof(s_error), "server %d", st);
    }
  } else {
    snprintf(s_error, sizeof(s_error), "no connection");
  }
  if (c) { esp_http_client_close(c); esp_http_client_cleanup(c); }

  if (ok) {
    snprintf(s_latest, sizeof(s_latest), "%s", body);
    // Offer an update only when the published version is NEWER, never the same
    // or older. Versions are "YYYY-MM-DD.N" (zero-padded date, single-digit
    // sequence), so a plain string compare orders them chronologically. This
    // stops a stale/older latest.txt from showing a phantom "downgrade".
    bool newer = strcmp(body, fw_version()) > 0;
    s_state = newer ? OTA_AVAILABLE : OTA_UPTODATE;
    ESP_LOGI(T, "latest=%s current=%s -> %s", body, fw_version(), newer ? "update" : "up-to-date");
  } else {
    if (!s_error[0]) snprintf(s_error, sizeof(s_error), "read failed");
    s_state = OTA_ERROR;
  }
  s_busy = false;
  vTaskDelete(nullptr);
}

// ---- download + write ----
static void apply_task(void *) {
  s_state = OTA_UPDATING;
  s_progress = 0;
  s_error[0] = 0;
  char url[200];
  url_for(url, sizeof(url), "bluetti-tab5.bin");

  esp_http_client_config_t http = {};
  http.url = url;
  http.crt_bundle_attach = esp_crt_bundle_attach;
  http.timeout_ms = 20000;
  http.keep_alive_enable = true;

  esp_https_ota_config_t ota = {};
  ota.http_config = &http;

  esp_https_ota_handle_t h = nullptr;
  esp_err_t err = esp_https_ota_begin(&ota, &h);
  if (err != ESP_OK || !h) {
    snprintf(s_error, sizeof(s_error), "begin: %s", esp_err_to_name(err));
    s_state = OTA_ERROR;
    s_busy = false;
    vTaskDelete(nullptr);
    return;
  }
  int total = esp_https_ota_get_image_size(h);  // -1 if unknown
  while (true) {
    err = esp_https_ota_perform(h);
    if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) break;
    int done = esp_https_ota_get_image_len_read(h);
    if (total > 0) {
      int pct = (int)((int64_t)done * 100 / total);
      s_progress = pct < 0 ? 0 : pct > 99 ? 99 : pct;
    }
  }

  if (err == ESP_OK && esp_https_ota_is_complete_data_received(h)) {
    err = esp_https_ota_finish(h);  // verifies and sets the boot partition
    if (err == ESP_OK) {
      s_progress = 100;
      s_state = OTA_DONE;
      ESP_LOGI(T, "update written; rebooting");
      // Tear down the BLE links first, so each BLUETTI unit drops its encrypted
      // session instead of holding a stale one across our reboot. Without this,
      // a unit that still thinks the old session is live refuses the fresh
      // handshake after reboot and its polls fail until it times out (~80s).
      bluetti_ble_prepare_reboot();
      vTaskDelay(pdMS_TO_TICKS(1500));  // let the UI show DONE and the terminates go out
      esp_restart();
    } else {
      snprintf(s_error, sizeof(s_error), "verify: %s", esp_err_to_name(err));
    }
  } else {
    esp_https_ota_abort(h);
    snprintf(s_error, sizeof(s_error), "download: %s", esp_err_to_name(err));
  }
  if (s_state != OTA_DONE) s_state = OTA_ERROR;
  s_busy = false;
  vTaskDelete(nullptr);
}

void bluetti_ota_check(void) {
  if (s_busy) return;
  if (bluetti_wifi_state() != BW_CONNECTED) {
    snprintf(s_error, sizeof(s_error), "Wi-Fi not connected");
    s_state = OTA_ERROR;
    return;
  }
  s_busy = true;
  s_state = OTA_CHECKING;  // show immediately; the task refines it
  // TLS needs a generous stack; the handshake buffers go to PSRAM.
  xTaskCreate(check_task, "ota_check", 9216, nullptr, 4, nullptr);
}

void bluetti_ota_apply(void) {
  if (s_busy) return;
  if (bluetti_wifi_state() != BW_CONNECTED) {
    snprintf(s_error, sizeof(s_error), "Wi-Fi not connected");
    s_state = OTA_ERROR;
    return;
  }
  s_busy = true;
  s_state = OTA_UPDATING;
  s_progress = 0;
  xTaskCreate(apply_task, "ota_apply", 9216, nullptr, 4, nullptr);
}
