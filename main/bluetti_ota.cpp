#include "bluetti_camhold.h"
#include "bluetti_ota.h"
#include "bluetti_mic.h"
#include "bluetti_power.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_crt_bundle.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
extern "C" void ui_event(int unit, const char *text, const char *src);
#include "nvs.h"

#include "bluetti_wifi.h"
#include "bluetti_dongle.h"
#include "bluetti_ble.h"
#include "fw_build_version.h"  // FW_BUILD_VERSION, generated each build by main/CMakeLists.txt

// ====== set the channel when cutting a build (the version is automatic) ======
#include "build_flags.h"
#if BLUETTI_RELEASE
#define FW_CHANNEL "release"
#else
#define FW_CHANNEL "beta"
#endif  // set by BLUETTI_RELEASE in build_flags.h
// =============================================================================

// Public GitHub path. The channel folder is appended at run time.
#define OTA_BASE "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/"

static const char *T = "ota";
static const int OTA_TRIES = 3;  // download attempts per UPDATE press

// The firmware version "YYYY-MM-DD.HHMMSS" is generated at build time by
// main/CMakeLists.txt (fw_build_version.h), fresh on every build, so it always
// advances without a manual bump and never goes stale under ccache. Publish
// ota/<channel>/latest.txt to match this exact string (it is shown on the
// FIRMWARE screen and printed to the boot log).
static const char *fw_version(void) { return FW_BUILD_VERSION; }

static volatile ota_state_t s_state = OTA_IDLE;
static volatile int s_progress = 0;
static volatile int s_dlPct = 0, s_wrPct = 0;  // the two bars: download, flash write
static char s_latest[32] = "";
static char s_error[64] = "";
static volatile bool s_busy = false;  // a check/apply task is running
static char s_apply_leaf[48] = "bluetti-tab5.bin";  // which bin apply_task pulls (latest, or builds/<ver>.bin)
static char s_vers[3][24];            // recent versions from versions.txt (beta downgrade picker)
static volatile int s_verstate = -2;  // -1 loading, -2 error/none, >=0 = number of versions ready

const char *bluetti_ota_version(void) { return fw_version(); }
// The channel can be switched on the FIRMWARE screen (kept in NVS); the build's
// own FW_CHANNEL is the default. Read in bluetti_ota_boot_check (screen task).
static char s_chan[12] = FW_CHANNEL;
const char *bluetti_ota_channel(void) { return s_chan; }
const char *bluetti_ota_build_channel(void) { return FW_CHANNEL; }
bool bluetti_ota_set_channel(const char *ch) {
  if (s_busy || !ch || (strcmp(ch, "beta") != 0 && strcmp(ch, "release") != 0)) return false;
  snprintf(s_chan, sizeof(s_chan), "%s", ch);
  nvs_handle_t h;
  if (nvs_open("btota", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_str(h, "chan", s_chan);
    nvs_commit(h);
    nvs_close(h);
  }
  s_state = OTA_IDLE;  // what was found belongs to the other channel
  s_latest[0] = 0;
  s_verstate = -2;
  return true;
}
ota_state_t bluetti_ota_state(void) { return s_state; }
int bluetti_ota_progress(void) { return s_progress; }
const char *bluetti_ota_latest(void) { return s_latest; }
const char *bluetti_ota_error(void) { return s_error; }

static void url_for(char *out, size_t n, const char *leaf) {
  // Append a unique query string. raw.githubusercontent.com caches via its CDN
  // for ~5 min, so right after a publish it can hand back a stale latest.txt or
  // an old .bin. GitHub ignores the query but keys its cache on the full URL, so
  // a fresh value each call defeats the stale cache.
  snprintf(out, n, OTA_BASE "%s/%s?cb=%u", s_chan, leaf, (unsigned)esp_log_timestamp());
}

bool bluetti_ota_old_layout(void) {
  const esp_partition_t *r = esp_ota_get_running_partition();
  return r && r->size < 0x770000;  // grown slot is 0x770000; old one is 0x5E0000
}

// ---- rollback detection ----
// Before rebooting into a new image its partition label is saved in NVS. If the
// next boot runs from another partition, the bootloader reverted the update.
// The entry is cleared only once the outcome is known, so a new image that
// crashes early leaves it for the old one to find.
static bool s_rolled_back = false;
static void target_save(const char *label) {
  nvs_handle_t h;
  if (nvs_open("btota", NVS_READWRITE, &h) != ESP_OK) return;
  if (label) nvs_set_str(h, "target", label);
  else nvs_erase_key(h, "target");
  nvs_commit(h);
  nvs_close(h);
}
void bluetti_ota_boot_check(void) {
  nvs_handle_t h;
  if (nvs_open("btota", NVS_READONLY, &h) == ESP_OK) {  // the channel picked on the FIRMWARE screen
    char ch[12];
    size_t L = sizeof(ch);
    if (nvs_get_str(h, "chan", ch, &L) == ESP_OK && (strcmp(ch, "beta") == 0 || strcmp(ch, "release") == 0))
      snprintf(s_chan, sizeof(s_chan), "%s", ch);
    nvs_close(h);
  }
  if (nvs_open("btota", NVS_READONLY, &h) != ESP_OK) return;  // no update has run yet
  char want[20] = "";
  size_t n = sizeof(want);
  if (nvs_get_str(h, "target", want, &n) != ESP_OK) want[0] = 0;
  nvs_close(h);
  const esp_partition_t *run = esp_ota_get_running_partition();
  if (want[0] && run && strcmp(want, run->label) != 0) {
    s_rolled_back = true;
    target_save(nullptr);
    ESP_LOGW(T, "update was rolled back (wanted %s, running %s)", want, run->label);
  }
}
bool bluetti_ota_rolled_back(void) { return s_rolled_back; }
const char *bluetti_ota_slot(void) {
  const esp_partition_t *run = esp_ota_get_running_partition();
  return run ? run->label : "?";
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
  if (!s_rolled_back) target_save(nullptr);  // started fine: forget the pending target
}

static void prefetch_start(void);
// ---- version check ----
// raw.githubusercontent.com keeps latest.txt for up to 5 minutes whatever the
// query string, so a fresh publish was not seen for a while. The GitHub API
// answers from the repository itself (60 requests an hour per address is plenty
// for a check); raw is the fallback when the API says no.
static esp_http_client_handle_t open_latest(char *url, size_t n, bool api) {
  if (api) snprintf(url, n, "https://api.github.com/repos/xcygnus764/Bluetti-Tab5/contents/ota/%s/latest.txt?ref=main", s_chan);
  else url_for(url, n, "latest.txt");
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;  // verify GitHub's TLS cert
  cfg.timeout_ms = 15000;
  cfg.user_agent = "DisplayPlus-Tab5";
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (c && api) esp_http_client_set_header(c, "Accept", "application/vnd.github.raw");
  return c;
}
static void check_task(void *) {
  s_state = OTA_CHECKING;
  s_error[0] = 0;
  char url[200];
  char body[48] = "";
  bool ok = false;
  esp_http_client_handle_t c = nullptr;
  for (int api = 1; api >= 0 && !ok; api--) {
    if (c) { esp_http_client_close(c); esp_http_client_cleanup(c); c = nullptr; }
    c = open_latest(url, sizeof(url), api);
    s_error[0] = 0;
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
  }  // API first, then raw
  if (c) { esp_http_client_close(c); esp_http_client_cleanup(c); }

  if (ok) {
    snprintf(s_latest, sizeof(s_latest), "%s", body);
    // Offer an update only when the published version is NEWER, never the same
    // or older. Versions are "YYYY-MM-DD.N" (zero-padded date, single-digit
    // sequence), so a plain string compare orders them chronologically. This
    // stops a stale/older latest.txt from showing a phantom "downgrade".
    // Switching channel (running a beta build but following release, or the
    // other way round): the other channel's build is a different firmware
    // (e.g. release has no Charger 1/2), so offer it even when its version is
    // older. Only the exact same version counts as up to date.
    bool cross = strcmp(s_chan, FW_CHANNEL) != 0;
    bool newer = cross ? strcmp(body, fw_version()) != 0 : strcmp(body, fw_version()) > 0;
    s_state = newer ? OTA_AVAILABLE : OTA_UPTODATE;
    if (newer) prefetch_start();
    ESP_LOGI(T, "latest=%s current=%s -> %s", body, fw_version(), newer ? (cross ? "switch" : "update") : "up-to-date");
  } else {
    if (!s_error[0]) snprintf(s_error, sizeof(s_error), "read failed");
    s_state = OTA_ERROR;
  }
  s_busy = false;
  vTaskDelete(nullptr);
}

// ---- background download ----
// A newer version found by a check is downloaded at once in the background and
// written to the other slot (slowly, a piece at a time, while the Tab5 runs on).
// UPDATE then only switches the boot slot and restarts: a few seconds instead
// of minutes. Nothing changes until UPDATE is pressed.
static bool s_bootUpdate = false;  // this start is for an update (see below)
static volatile int s_pre = 0;  // 0 none, 1 downloading, 2 ready, 3 failed
static volatile int s_prePct = 0;
void bluetti_ota_bars(int *dl, int *wr) {
  if (s_pre == 1 || (s_state == OTA_UPDATING && s_dlPct == 0 && s_wrPct == 0 && s_progress > 0)) {
    // the background download writes while it downloads: both bars together
    int p = s_pre == 1 ? s_prePct : s_progress;
    *dl = p;
    *wr = p;
    return;
  }
  *dl = s_dlPct;
  *wr = s_wrPct;
}
static char s_preVer[32] = "";
static const esp_partition_t *s_prePart = nullptr;
int bluetti_ota_prefetch(int *pct) {
  if (pct) *pct = s_prePct;
  return s_pre;
}
// The image of the latest version. On beta: builds/<version>.bin, a name of its
// own that no cache can answer with an older image (bluetti-tab5.bin can be a
// few minutes old on raw.githubusercontent.com right after a publish).
static void latest_leaf(char *out, size_t n) {
  if (strcmp(s_chan, "beta") == 0 && s_latest[0]) snprintf(out, n, "builds/%s.bin", s_latest);
  else snprintf(out, n, "bluetti-tab5.bin");
}
// "Downloaded already" kept over a restart (NVS btota: rdyv version, rdyp slot,
// rdyh the image's ELF hash), so the same version is not fetched twice (5 MB,
// often over a phone's tethering). Believed only while the slot still holds that
// very image; switching to it verifies the whole image again.
static void ready_clear(void) {
  nvs_handle_t h;
  if (nvs_open("btota", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_erase_key(h, "rdyv");
  nvs_commit(h);
  nvs_close(h);
}
static void ready_save(const esp_partition_t *part) {
  esp_app_desc_t d;
  nvs_handle_t h;
  if (esp_ota_get_partition_description(part, &d) != ESP_OK || nvs_open("btota", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_str(h, "rdyp", part->label);
  nvs_set_blob(h, "rdyh", d.app_elf_sha256, sizeof(d.app_elf_sha256));
  nvs_set_str(h, "rdyv", s_preVer);
  nvs_commit(h);
  nvs_close(h);
}
static const esp_partition_t *ready_find(const char *ver) {
  const esp_partition_t *part = esp_ota_get_next_update_partition(nullptr);
  nvs_handle_t h;
  if (!part || nvs_open("btota", NVS_READONLY, &h) != ESP_OK) return nullptr;
  char v[32] = "", p[20] = "";
  uint8_t sh[32] = {};
  size_t nv = sizeof(v), np = sizeof(p), ns = sizeof(sh);
  bool ok = nvs_get_str(h, "rdyv", v, &nv) == ESP_OK && nvs_get_str(h, "rdyp", p, &np) == ESP_OK &&
            nvs_get_blob(h, "rdyh", sh, &ns) == ESP_OK && ns == sizeof(sh);
  nvs_close(h);
  esp_app_desc_t d;
  if (!ok || strcmp(v, ver) != 0 || strcmp(p, part->label) != 0) return nullptr;
  if (esp_ota_get_partition_description(part, &d) != ESP_OK || memcmp(d.app_elf_sha256, sh, sizeof(sh)) != 0) return nullptr;
  return part;
}
static void heapNote(const char *what);
static void prefetch_task_body(void);
static void prefetch_task(void *) {
  bluetti_power_job(true);  // full speed for the download
  prefetch_task_body();
  bluetti_power_job(false);
  vTaskDelete(nullptr);
}
static void prefetch_task_body(void) {
  bluetti_mic_rest();  // before the first connection takes what is there
  heapNote("at the background download start");
  char url[200], leaf[48];
  latest_leaf(leaf, sizeof(leaf));
  url_for(url, sizeof(url), leaf);
  const esp_partition_t *part = esp_ota_get_next_update_partition(nullptr);
  esp_http_client_config_t http = {};
  http.url = url;
  http.crt_bundle_attach = esp_crt_bundle_attach;
  http.timeout_ms = 30000;
  http.buffer_size = 20480;  // over the internal-RAM threshold: PSRAM
  http.buffer_size_tx = 2048;
  uint8_t *buf = (uint8_t *)heap_caps_malloc(16384, MALLOC_CAP_SPIRAM);
  esp_http_client_handle_t c = buf && part ? esp_http_client_init(&http) : nullptr;
  bool ok = false;
  int64_t t0 = esp_timer_get_time();
  int total = -1, got = 0;
  if (c && esp_http_client_open(c, 0) == ESP_OK) {
    total = (int)esp_http_client_fetch_headers(c);
    if (esp_http_client_get_status_code(c) == 200 && total > 0 && total <= (int)part->size) {
      esp_ota_handle_t oh = 0;
      ready_clear();  // the slot is about to change
      if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &oh) == ESP_OK) {
        esp_err_t err = ESP_OK;
        while (got < total && err == ESP_OK) {
          if (s_state == OTA_UPDATING && s_pre != 1) break;
          int k = esp_http_client_read(c, (char *)buf, total - got < 16384 ? total - got : 16384);
          if (k <= 0) break;
          err = esp_ota_write(oh, buf, k);
          got += k;
          s_prePct = (int)((int64_t)got * 100 / total);
          vTaskDelay(pdMS_TO_TICKS(2));  // the screen and the radio come first
        }
        if (err == ESP_OK && got == total) ok = esp_ota_end(oh) == ESP_OK;  // verifies the image
        else esp_ota_abort(oh);
      }
    }
  }
  if (c) {
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
  }
  free(buf);
  char m[96];
  if (ok) {
    ready_save(part);
    s_prePart = part;
    s_pre = 2;
    snprintf(m, sizeof(m), "update %s downloaded in the background (%d KB, %d s)", s_preVer, got / 1024,
             (int)((esp_timer_get_time() - t0) / 1000000));
  } else {
    s_pre = 3;
    snprintf(m, sizeof(m), "update %s: background download stopped at %d of %d KB", s_preVer, got / 1024, total / 1024);
  }
  ui_event(-1, m, "");
}
// A stack in the fast memory. No room: the listening for its name gives its part back first.
static bool startTask(TaskFunction_t fn, const char *name, int stack, int prio) {
  if (xTaskCreate(fn, name, stack, nullptr, prio, nullptr) == pdPASS) return true;
  bluetti_mic_rest();
  return xTaskCreate(fn, name, stack, nullptr, prio, nullptr) == pdPASS;
}
static void prefetch_start(void) {
  if (s_pre == 1 || (s_pre == 2 && strcmp(s_preVer, s_latest) == 0)) return;
  if (bluetti_wifi_state() != BW_CONNECTED) return;  // also over the Bluetooth hotspot (about a minute)
  // The check runs every 15 min: a version that failed 3 times rests for 3 h, so a
  // bad connection does not eat 5 MB again and again.
  static int tries = 0;
  static int64_t lastTry = 0;
  int64_t now = esp_timer_get_time();
  if (strcmp(s_preVer, s_latest) != 0) tries = 0;
  else if (tries >= 3) {
    if (now - lastTry < 10800000000LL) return;
    tries = 0;
  }
  snprintf(s_preVer, sizeof(s_preVer), "%s", s_latest);
  if (const esp_partition_t *have = ready_find(s_latest)) {
    s_prePart = have;
    s_prePct = 100;
    s_pre = 2;
    char m[96];
    snprintf(m, sizeof(m), "update %s is on the Tab5 already (downloaded before the restart)", s_latest);
    ui_event(-1, m, "");
    return;
  }
  tries++;
  lastTry = now;
  s_pre = 1;
  s_prePct = 0;
  // internal-RAM stack: it writes the flash (a PSRAM stack is not allowed then - assert, restart)
  if (!startTask(prefetch_task, "ota_pre", 6144, 2)) s_pre = 3;
}

// ---- download + write ----
static void apply_task(void *) {
  bluetti_power_job(true);  // full speed for the download and the write
  // the latest version, downloaded in the background already (or still coming)
  char lleaf[48];
  latest_leaf(lleaf, sizeof(lleaf));
  if (strcmp(s_apply_leaf, lleaf) == 0 && s_pre != 0 && strcmp(s_preVer, s_latest) == 0) {
    while (s_pre == 1) {  // show its progress and wait for it
      s_progress = s_prePct * 99 / 100;
      vTaskDelay(pdMS_TO_TICKS(300));
    }
    if (s_pre == 2 && s_prePart && esp_ota_set_boot_partition(s_prePart) == ESP_OK) {
      target_save(s_prePart->label);
      s_progress = 100;
      s_state = OTA_DONE;
      ui_event(-1, "update: installed the background download", "");
      bluetti_camera_hold(true);  // never restart with a camera frame in flight
      bluetti_ble_prepare_reboot();
      vTaskDelay(pdMS_TO_TICKS(1500));
      esp_restart();
    }
  }
  while (s_pre == 1) vTaskDelay(pdMS_TO_TICKS(300));  // never two writers on the same slot
  s_pre = 0;  // the slot is overwritten below
  ready_clear();
  bluetti_camera_hold(true);  // free internal RAM for TLS
  heapNote("at the download start");
  s_state = OTA_UPDATING;
  s_progress = 0;
  s_dlPct = s_wrPct = 0;
  s_error[0] = 0;
  char url[200];
  url_for(url, sizeof(url), s_apply_leaf);

  esp_http_client_config_t http = {};
  http.url = url;
  http.crt_bundle_attach = esp_crt_bundle_attach;
  http.timeout_ms = 20000;
  http.keep_alive_enable = true;
  // Big reads: the default 512-byte buffer meant ~10,000 small read / flash-
  // write rounds for a 4.9 MB image. 32 KB (over the 16 KB internal-RAM malloc
  // threshold, so it lands in PSRAM) cuts the round trips a lot.
  http.buffer_size = 32768;
  http.buffer_size_tx = 2048;


  // Wi-Fi power save (min modem) slows a long download down; full power while updating.
  esp_wifi_set_ps(WIFI_PS_NONE);
  if (bluetti_wifi_real()) bluetti_ble_quiet(true);  // the C6 radio is shared: give the air to Wi-Fi (the USB dongle has its own)

  // Download the whole image into PSRAM first, then write the flash. Writing the
  // flash while downloading stalled Wi-Fi: during each erase / write the cache is
  // off and the C6 link (SDIO) waits, so TCP kept backing off (the CoreS3 image,
  // fetched into memory first, came in many times faster).
  // Network trouble is retried from the start; a verify failure is not retried.
  const esp_partition_t *part = esp_ota_get_next_update_partition(nullptr);
  const int cap = part ? (int)part->size : 0;
  uint8_t *img = cap > 0 ? (uint8_t *)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM) : nullptr;
  if (!img) {  // not enough memory free: the old way, writing while downloading
    ui_event(-1, "update: no PSRAM for the image, writing while downloading (slow)", "");
    ESP_LOGW(T, "no PSRAM for the whole image: writing while downloading");
    esp_https_ota_config_t ota = {};
    ota.http_config = &http;
    ota.bulk_flash_erase = true;
    for (int attempt = 1; attempt <= OTA_TRIES; attempt++) {
      esp_err_t e = esp_https_ota(&ota);
      if (e == ESP_OK) {
        s_progress = 100;
        s_state = OTA_DONE;
        ui_event(-1, "update written (streamed)", "");
        bluetti_ble_prepare_reboot();
        vTaskDelay(pdMS_TO_TICKS(1500));
        esp_restart();
      }
      snprintf(s_error, sizeof(s_error), "update: %s", esp_err_to_name(e));
      vTaskDelay(pdMS_TO_TICKS(3000));
    }
  }
  for (int attempt = 1; img && attempt <= OTA_TRIES; attempt++) {
    if (attempt > 1) {
      ESP_LOGW(T, "%s - retry %d/%d", s_error, attempt, OTA_TRIES);
      char m[96];
      snprintf(m, sizeof(m), "update: %s - starting again (%d/%d)", s_error, attempt, OTA_TRIES);
      ui_event(-1, m, "");
      vTaskDelay(pdMS_TO_TICKS(3000));
      s_progress = 0;
      s_dlPct = s_wrPct = 0;
      url_for(url, sizeof(url), s_apply_leaf);
    }
    // ---- download (0-80 %) ----
    int64_t t0 = esp_timer_get_time();
    esp_http_client_handle_t c = esp_http_client_init(&http);
    int lenRead = -1, total = -1;
    if (!c || esp_http_client_open(c, 0) != ESP_OK) {
      snprintf(s_error, sizeof(s_error), "download: no connection");
    } else {
      total = (int)esp_http_client_fetch_headers(c);
      int st = esp_http_client_get_status_code(c);
      if (st != 200) {
        snprintf(s_error, sizeof(s_error), "download: server %d", st);
      } else if (total > cap) {
        snprintf(s_error, sizeof(s_error), "download: size %d", total);
      } else {
        // no length given (chunked): read to the end, at most the slot's size
        int want = total > 0 ? total : cap, got = 0;
        while (got < want) {
          int k = esp_http_client_read(c, (char *)img + got, want - got < 65536 ? want - got : 65536);
          if (k <= 0) break;
          got += k;
          s_progress = (int)((int64_t)got * 80 / (total > 0 ? total : 5000000));
          if (s_progress > 80) s_progress = 80;
          s_dlPct = s_progress * 100 / 80;
        }
        if (total <= 0 && got > 0 && esp_http_client_is_complete_data_received(c)) total = got;
        if (got == total) lenRead = got;
        else snprintf(s_error, sizeof(s_error), "download: incomplete (%d of %d)", got, total);
      }
    }
    if (c) {
      esp_http_client_close(c);
      esp_http_client_cleanup(c);
    }
    if (lenRead < 0) continue;
    int64_t dlUs = esp_timer_get_time() - t0;
    int64_t w0 = esp_timer_get_time();
    // ---- write the other slot (80-99 %) and check it ----
    // Erased 64 KB at a time just before each write (block erases, as fast as one
    // big erase up front), so the WRITE bar moves evenly instead of sitting at
    // 80 % for the whole erase.
    s_dlPct = 100;
    s_wrPct = 0;
    esp_ota_handle_t oh = 0;
    esp_err_t err = esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &oh);
    for (int o = 0; err == ESP_OK && o < lenRead; o += 65536) {
      int n = lenRead - o < 65536 ? lenRead - o : 65536;
      err = esp_ota_write(oh, img + o, n);
      s_progress = 80 + (int)((int64_t)(o + n) * 19 / lenRead);
      s_wrPct = (int)((int64_t)(o + n) * 100 / lenRead);
    }
    if (err == ESP_OK) err = esp_ota_end(oh);  // verifies the image
    else if (oh) esp_ota_abort(oh);
    if (err == ESP_OK) err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) {
      snprintf(s_error, sizeof(s_error), "verify: %s", esp_err_to_name(err));
      break;
    }
    free(img);
    img = nullptr;
    int64_t wrUs = esp_timer_get_time() - w0;
    const esp_partition_t *next = esp_ota_get_boot_partition();
    if (next) target_save(next->label);  // lets the next boot notice a rollback
    s_progress = 100;
    s_state = OTA_DONE;
    {
      // how long the download took, into EVENTS.TXT (to compare versions / networks)
      int64_t dt = dlUs;
      int kb = lenRead / 1024;
      char m[96];
      snprintf(m, sizeof(m), "update %d KB: download %d s (%d KB/s), write %d s, try %d", kb, (int)(dt / 1000000),
               dt > 0 ? (int)(kb * 1000000LL / dt) : 0, (int)(wrUs / 1000000), attempt);
      ui_event(-1, m, "");
      heapNote("after the download");
    }
    ESP_LOGI(T, "update written; rebooting");
    // Tear down the BLE links first, so each BLUETTI unit drops its encrypted
    // session instead of holding a stale one across our reboot. Without this,
    // a unit that still thinks the old session is live refuses the fresh
    // handshake after reboot and its polls fail until it times out (~80s).
    bluetti_ble_prepare_reboot();
    vTaskDelay(pdMS_TO_TICKS(1500));  // let the UI show DONE and the terminates go out
    esp_restart();
  }
  if (img) free(img);
  if (bluetti_camera_stopped() || s_bootUpdate) {  // also: the update start-up left the radio off
    // The camera was stopped for the download: it (and maybe the SD card) only
    // comes back with a restart. Show the error for a while, then restart.
    ESP_LOGW(T, "%s - restarting to bring the camera back", s_error);
    size_t n = strlen(s_error);
    snprintf(s_error + n, sizeof(s_error) - n, " (restarting)");
    s_state = OTA_ERROR;
    vTaskDelay(pdMS_TO_TICKS(10000));
    bluetti_ble_prepare_reboot();
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
  }
  s_state = OTA_ERROR;
  s_busy = false;
  esp_wifi_set_ps(WIFI_PS_MIN_MODEM);  // back to the normal power save
  bluetti_ble_quiet(false);
  bluetti_camera_hold(false);
  bluetti_power_job(false);
  vTaskDelete(nullptr);
}

// Not enough internal RAM for the task stack: report it instead of staying busy
// (and showing "Checking" / "Updating 0%") until the next restart.
static void start_failed(void) {
  snprintf(s_error, sizeof(s_error), "low memory - restart the Tab5");
  s_state = OTA_ERROR;
  s_busy = false;
  ui_event(-1, "update: could not start (low memory)", "");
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
  if (!startTask(check_task, "ota_check", 9216, 4)) start_failed();
}

static void apply_start(void) {
  if (s_busy) {
    ui_event(-1, "update: not started, a check is still running", "");
    return;
  }
  if (bluetti_wifi_state() != BW_CONNECTED) {
    snprintf(s_error, sizeof(s_error), "Wi-Fi not connected");
    s_state = OTA_ERROR;
    ui_event(-1, "update: not started, Wi-Fi not connected", "");
    return;
  }
  s_busy = true;
  s_state = OTA_UPDATING;
  s_progress = 0;
  if (!startTask(apply_task, "ota_apply", 9216, 4)) start_failed();
}

// ---- update after a restart ----
// Downloads after hours of use crawled (12-20 KB/s) while the same download right
// after a start ran at 60-170 KB/s: internal RAM gets cut into small pieces
// (largest free block 22K instead of 31K). So UPDATE saves what to install and
// restarts; the next start skips the camera, the children and the stations and
// downloads first, with clean memory. The note is cleared before it is used, so
// a failed update cannot loop.
static void pend_and_restart(const char *leaf) {
  nvs_handle_t h;
  if (nvs_open("btota", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_str(h, "pend", leaf);
    nvs_set_str(h, "pver", s_latest);
    nvs_commit(h);
    nvs_close(h);
  }
  s_state = OTA_UPDATING;
  s_progress = 0;
  ui_event(-1, "update: restarting to download with clean memory", "");
  bluetti_camera_hold(true);       // never restart with a camera frame in flight
  vTaskDelay(pdMS_TO_TICKS(800));  // the event is written and the screen says so
  bluetti_ble_prepare_reboot();
  vTaskDelay(pdMS_TO_TICKS(700));
  esp_restart();
}
bool bluetti_ota_boot_update(void) {
  nvs_handle_t h;
  if (nvs_open("btota", NVS_READWRITE, &h) != ESP_OK) return false;
  char leaf[48] = "", ver[32] = "";
  size_t n = sizeof(leaf), m = sizeof(ver);
  bool pend = nvs_get_str(h, "pend", leaf, &n) == ESP_OK && leaf[0];
  if (nvs_get_str(h, "pver", ver, &m) != ESP_OK) ver[0] = 0;
  nvs_erase_key(h, "pend");
  nvs_erase_key(h, "pver");
  nvs_commit(h);
  nvs_close(h);
  if (!pend) return false;
  snprintf(s_apply_leaf, sizeof(s_apply_leaf), "%s", leaf);
  snprintf(s_latest, sizeof(s_latest), "%s", ver);
  s_bootUpdate = true;
  s_state = OTA_UPDATING;  // the FIRMWARE screen shows it from the start
  s_progress = 0;
  return true;
}
static void boot_update_task(void *) {
  // The dongle stays off in this start, the Wi-Fi is the fast way. Not there after
  // 15 s: the iPhone over Bluetooth (in the car it is often the only net).
  int max = 600;
  for (int i = 0; i < max && bluetti_wifi_state() != BW_CONNECTED; i++) {
    if (i == 150 && bluetti_dongle_start_net()) {
      max = 1200;
      ui_event(-1, "update: no Wi-Fi after 15 s - over the iPhone's Bluetooth", "");
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  s_state = OTA_IDLE;
  apply_start();  // reports "Wi-Fi not connected" itself after a minute without it
  vTaskDelete(nullptr);
}
void bluetti_ota_boot_update_go(void) {
  if (s_bootUpdate) xTaskCreate(boot_update_task, "ota_boot", 4096, nullptr, 3, nullptr);
}

// UPDATE pressed. Never silently does nothing: a background download still
// coming is waited for, one that is ready is switched to (no Wi-Fi or TLS
// needed), a check still running is waited for, and anything else restarts
// and downloads with clean memory. Every step goes to EVENTS.
struct HeapWalk { size_t b[3]; int n; };
static bool heapWalkCb(walker_heap_into_t, walker_block_info_t bi, void *u) {
  if (bi.used) return true;
  HeapWalk *w = (HeapWalk *)u;
  w->n++;
  size_t s = bi.size;
  if (s > w->b[0]) { w->b[2] = w->b[1]; w->b[1] = w->b[0]; w->b[0] = s; }
  else if (s > w->b[1]) { w->b[2] = w->b[1]; w->b[1] = s; }
  else if (s > w->b[2]) w->b[2] = s;
  return true;
}
extern "C" void bluetti_heap_blocks(int *freeKB, int *b1, int *b2, int *b3, int *nfree) {
  HeapWalk w = {};
  heap_caps_walk(MALLOC_CAP_INTERNAL, heapWalkCb, &w);
  if (freeKB) *freeKB = (int)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
  if (b1) *b1 = (int)(w.b[0] / 1024);
  if (b2) *b2 = (int)(w.b[1] / 1024);
  if (b3) *b3 = (int)(w.b[2] / 1024);
  if (nfree) *nfree = w.n;
}
extern "C" void bluetti_heap_text(char *out, int n) {
  int f, a, b, c, k;
  bluetti_heap_blocks(&f, &a, &b, &c, &k);
  snprintf(out, n, "free %dK, largest %dK %dK %dK, %d pieces", f, a, b, c, k);
}
static void heapNote(const char *what) {  // an EVENTS line with the memory in pieces
  char h[80], m[140];
  bluetti_heap_text(h, sizeof(h));
  snprintf(m, sizeof(m), "update: memory %s - %s", what, h);
  ui_event(-1, m, "");
}

static volatile bool s_going = false;
// With the static buffers in PSRAM the largest internal block stays at ~44K, and
// downloads then run at 300-600 KB/s without a restart. Below 40K (hours of
// use cut it up) the restart first is still the faster way.
static bool roomy(int *kb) {
  size_t lb = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (kb) *kb = (int)(lb / 1024);
  if (bluetti_net_is_bt()) return true;  // a restart would lose that link
  return lb >= 40 * 1024 && bluetti_wifi_state() == BW_CONNECTED;
}
static void go_task(void *) {
  s_state = OTA_UPDATING;
  s_progress = 0;
  if (s_pre == 1) ui_event(-1, "update: waiting for the background download", "");
  while (s_pre == 1) {
    s_progress = s_prePct * 99 / 100;
    vTaskDelay(pdMS_TO_TICKS(300));
  }
  if (s_pre == 2 && strcmp(s_preVer, s_latest) == 0) {
    esp_err_t e = s_prePart ? esp_ota_set_boot_partition(s_prePart) : ESP_ERR_NOT_FOUND;
    if (e == ESP_OK) {
      target_save(s_prePart->label);
      s_progress = 100;
      s_state = OTA_DONE;
      ui_event(-1, "update: switched to the background download, restarting", "");
      bluetti_camera_hold(true);  // a restart mid-frame crashed the Tab5 (PANIC at 02:09)
      vTaskDelay(pdMS_TO_TICKS(800));
      bluetti_ble_prepare_reboot();
      vTaskDelay(pdMS_TO_TICKS(1200));
      esp_restart();
    }
    char m[112];
    snprintf(m, sizeof(m), "update: background download not usable (%s) - downloading again", esp_err_to_name(e));
    ui_event(-1, m, "");
    s_pre = 0;
  }
  for (int i = 0; i < 300 && s_busy; i++) vTaskDelay(pdMS_TO_TICKS(100));  // a check or list still running
  int kb = 0;
  if (roomy(&kb)) {
    char m[96];
    snprintf(m, sizeof(m), "update: memory is fine (largest block %dK) - downloading now, no restart", kb);
    ui_event(-1, m, "");
    s_going = false;
    apply_start();
    vTaskDelete(nullptr);
  }
  char m[96];
  snprintf(m, sizeof(m), "update: memory cut up (largest block %dK) - restart first", kb);
  ui_event(-1, m, "");
  s_busy = true;
  pend_and_restart(s_apply_leaf);
  vTaskDelete(nullptr);
}
void bluetti_ota_apply(void) {  // install the latest published image
  latest_leaf(s_apply_leaf, sizeof(s_apply_leaf));
  char m[128];
  snprintf(m, sizeof(m), "update: UPDATE pressed for %s (background %s%s)", s_latest,
           s_pre == 2 ? (strcmp(s_preVer, s_latest) == 0 ? "ready" : "older") : s_pre == 1 ? "downloading" : s_pre == 3 ? "failed" : "none",
           s_busy ? ", check running" : "");
  ui_event(-1, m, "");
  heapNote("when pressed");
  if (s_bootUpdate) {  // the start-up for the update: download now
    apply_start();
    return;
  }
  if (s_going) return;
  s_going = true;
  if (xTaskCreate(go_task, "ota_go", 6144, nullptr, 4, nullptr) != pdPASS) {
    s_going = false;
    start_failed();
  }
}

// Install a specific recent version (beta downgrade picker). The user picked it
// explicitly, so there is no newer-only guard: builds/<ver>.bin may be older
// than the running version.
void bluetti_ota_apply_version(const char *ver) {
  if (!ver || !ver[0] || s_busy) return;
  static char leaf[48];
  snprintf(leaf, sizeof(leaf), "builds/%s.bin", ver);
  snprintf(s_latest, sizeof(s_latest), "%s", ver);
  int kb = 0;
  char m[112];
  if (roomy(&kb)) {
    snprintf(m, sizeof(m), "update: version %s picked, memory is fine (largest block %dK) - downloading now", ver, kb);
    ui_event(-1, m, "");
    snprintf(s_apply_leaf, sizeof(s_apply_leaf), "%s", leaf);
    apply_start();
    return;
  }
  snprintf(m, sizeof(m), "update: version %s picked, memory cut up (largest block %dK) - restart first", ver, kb);
  ui_event(-1, m, "");
  s_busy = true;
  xTaskCreate([](void *) { pend_and_restart(leaf); }, "ota_pend", 4096, nullptr, 4, nullptr);
}

// ---- recent version list (beta downgrade picker) ----
// Fetches ota/<channel>/versions.txt (newest first, up to 3 lines). Async so the
// UI never blocks on the network; the screen polls bluetti_ota_list_state().
static void list_task(void *) {
  s_verstate = -1;  // loading
  char url[200];
  url_for(url, sizeof(url), "versions.txt");
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 15000;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  char body[200] = "";
  int cnt = -2;  // error until proven otherwise
  if (c && esp_http_client_open(c, 0) == ESP_OK) {
    esp_http_client_fetch_headers(c);
    int st = esp_http_client_get_status_code(c);
    int n = esp_http_client_read_response(c, body, sizeof(body) - 1);
    if (st == 200 && n > 0) {
      body[n] = 0;
      cnt = 0;
      char *p = body;
      while (*p && cnt < 3) {
        char *nl = p;
        while (*nl && *nl != '\n' && *nl != '\r') nl++;
        char end = *nl;
        *nl = 0;
        for (int i = (int)strlen(p) - 1; i >= 0 && (p[i] == ' ' || p[i] == '\t'); i--) p[i] = 0;
        if (p[0]) { snprintf(s_vers[cnt], sizeof(s_vers[cnt]), "%s", p); cnt++; }
        if (end == 0) break;
        p = nl + 1;
        while (*p == '\n' || *p == '\r') p++;
      }
    } else if (st == 404) {
      cnt = 0;  // no list published (e.g. release channel): empty, not an error
    }
  }
  if (c) { esp_http_client_close(c); esp_http_client_cleanup(c); }
  s_verstate = cnt;
  s_busy = false;
  vTaskDelete(nullptr);
}

void bluetti_ota_list_fetch(void) {
  if (s_busy) return;
  s_busy = true;
  s_verstate = -1;
  if (xTaskCreate(list_task, "ota_list", 9216, nullptr, 4, nullptr) != pdPASS) {
    s_verstate = -2;
    s_busy = false;
  }
}
int bluetti_ota_list_state(void) { return s_verstate; }  // -1 loading, -2 error, >=0 count
const char *bluetti_ota_list_item(int i) {
  return (i >= 0 && i < 3 && i < s_verstate) ? s_vers[i] : "";
}
