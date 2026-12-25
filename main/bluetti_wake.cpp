// See bluetti_wake.h.
#include "bluetti_wake.h"

#include <string.h>

#include "bluetti_ota.h"
#include "bluetti_wifi.h"
#include "esp_crt_bundle.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "model_path.h"

extern "C" void ui_event(int unit, const char *what, const char *src);
static const char *T = "wake";
#define WAKE_URL "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/wake/wake.bin"
static const uint32_t AT = 0xC00000, ROOM = 0x100000;  // behind ota_1, which ends at 0xBE0000
struct Head { char magic[4]; uint32_t size, crc; char name[24], words[28]; };
static_assert(sizeof(Head) == 64);
static Head s_h = {};
static uint8_t *s_buf = nullptr;  // Head and model, PSRAM
static volatile wake_state_t s_state = WAKE_NONE;
static volatile int s_pct = 0;
static char s_err[48] = "";
static uint32_t s_off = 0;
static const esp_wn_iface_t *s_wn = nullptr;
static model_iface_data_t *s_md = nullptr;
static srmodel_list_t *s_list = nullptr;

static bool good(const Head &h) { return !memcmp(h.magic, "DPW1", 4) && h.size > 1000 && h.size + sizeof(Head) <= ROOM && !h.name[23] && !h.words[27]; }
static bool whole(const uint8_t *b) {
  const Head *h = (const Head *)b;
  return good(*h) && esp_rom_crc32_le(0, b + sizeof(Head), h->size) == h->crc;
}
static void fail(const char *w) {
  snprintf(s_err, sizeof(s_err), "%s", w);
  char b[80];
  snprintf(b, sizeof(b), "wake word: %s", w);
  ui_event(-1, b, "");
  s_state = WAKE_FAILED;
}
void bluetti_wake_begin(void) {
  uint32_t sz = 0;
  if (esp_flash_get_size(nullptr, &sz) != ESP_OK || sz < AT + ROOM) return;
  if (esp_flash_read(nullptr, &s_h, AT, sizeof(s_h)) == ESP_OK && good(s_h)) s_state = WAKE_READY;
}
wake_state_t bluetti_wake_state(void) { return s_state; }
int bluetti_wake_progress(void) { return s_pct; }
const char *bluetti_wake_error(void) { return s_err; }
const char *bluetti_wake_words(void) { return s_h.words[0] ? s_h.words : "アイリス"; }

static void fetchTask(void *) {
  uint8_t *b = (uint8_t *)heap_caps_aligned_alloc(64, ROOM, MALLOC_CAP_SPIRAM);
  int got = 0, st = -1;
  if (b) {
    esp_http_client_config_t cfg = {};
    char url[160];
    snprintf(url, sizeof(url), WAKE_URL "?cb=%u", (unsigned)esp_log_timestamp());
    cfg.url = url;
    cfg.timeout_ms = 15000;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.buffer_size = 4096;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c && esp_http_client_open(c, 0) == ESP_OK) {
      const int len = (int)esp_http_client_fetch_headers(c);
      st = esp_http_client_get_status_code(c);
      int r;
      while (st == 200 && got < (int)ROOM && (r = esp_http_client_read(c, (char *)b + got, ROOM - got > 16384 ? 16384 : ROOM - got)) > 0) {
        got += r;
        if (len > 0) s_pct = got * 50LL / len;
      }
    }
    if (c) { esp_http_client_close(c); esp_http_client_cleanup(c); }
  }
  if (!b) fail("not enough memory");
  else if (st != 200) { heap_caps_free(b); fail("the words could not be fetched"); }
  else if (got < (int)sizeof(Head) || got != (int)(sizeof(Head) + ((Head *)b)->size) || !whole(b)) { heap_caps_free(b); fail("download incomplete, try again"); }
  else {
    s_buf = b;
    s_off = 0;
    s_state = WAKE_STORE;
  }
  vTaskDeleteWithCaps(nullptr);
}
void bluetti_wake_fetch(void) {
  if (s_state == WAKE_FETCH || s_state == WAKE_STORE || s_list) return;
  if (bluetti_wifi_state() != BW_CONNECTED) return fail("no internet");
  if (bluetti_ota_state() == OTA_UPDATING) return fail("the Tab5 is being updated");
  uint32_t sz = 0;
  if (esp_flash_get_size(nullptr, &sz) != ESP_OK || sz < AT + ROOM) return fail("no room in the flash");
  s_pct = 0;
  s_state = WAKE_FETCH;
  if (xTaskCreateWithCaps(fetchTask, "wakeget", 10240, nullptr, 4, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) fail("not enough memory");
}
// One 4 KB sector per round, the first (with the head) last: cut short, nothing counts as stored.
void bluetti_wake_tick(void) {
  if (s_state != WAKE_STORE || bluetti_ota_state() == OTA_UPDATING) return;
  const uint32_t n = sizeof(Head) + ((Head *)s_buf)->size, secs = (n + 4095) / 4096;
  static uint8_t sec[4096];
  const uint32_t k = s_off == 0 ? 0 : s_off == secs ? 0 : s_off;
  bool ok = esp_flash_erase_region(nullptr, AT + k * 4096, 4096) == ESP_OK;
  if (ok && s_off > 0) {
    memset(sec, 0xFF, sizeof(sec));
    const uint32_t a = k * 4096;
    memcpy(sec, s_buf + a, n - a < 4096 ? n - a : 4096);
    ok = esp_flash_write(nullptr, sec, AT + a, 4096) == ESP_OK;
  }
  if (!ok) { heap_caps_free(s_buf); s_buf = nullptr; return fail("the flash did not take it"); }
  s_pct = 50 + (int)(s_off * 50 / secs);
  if (s_off++ < secs) return;
  esp_flash_read(nullptr, &s_h, AT, sizeof(s_h));
  heap_caps_free(s_buf);
  s_buf = nullptr;
  if (!good(s_h)) return fail("the flash did not take it");
  s_state = WAKE_READY;
  ui_event(-1, "wake word: stored", "");
}

// The model from the flash into PSRAM, once: from the UI loop (its stack is internal memory).
// It stays there until the next start, also when listening is switched off.
bool bluetti_wake_load(void) {
  if (s_list) return true;
  if (s_state != WAKE_READY) return false;
  const uint32_t n = sizeof(Head) + s_h.size;
  uint8_t *b = (uint8_t *)heap_caps_aligned_alloc(64, n, MALLOC_CAP_SPIRAM);
  if (!b) { fail("not enough memory"); return false; }
  if (esp_flash_read(nullptr, b, AT, n) != ESP_OK || !whole(b)) {
    heap_caps_free(b);
    fail("the stored words are damaged");
    return false;
  }
  s_list = srmodel_load(b + sizeof(Head));
  return s_list != nullptr;
}
bool bluetti_wake_open(bool eager) {
  if (s_md) return true;
  if (!s_list) return false;
  char *name = esp_srmodel_filter(s_list, "wn", nullptr);
  s_wn = name ? esp_wn_handle_from_name(name) : nullptr;
  const int64_t t0 = esp_timer_get_time();
  s_md = s_wn ? s_wn->create(name, DET_MODE_95) : nullptr;  // from PSRAM
  if (!s_md) { fail("the words do not start"); return false; }
  const float th = s_wn->get_det_threshold(s_md, 1);
  if (eager) s_wn->set_det_threshold(s_md, th - 0.1f > 0.4f ? th - 0.1f : 0.4f, 1);
  char b[80];
  snprintf(b, sizeof(b), "wake word: listening (%s, %d ms to start, limit %.2f)", name, (int)((esp_timer_get_time() - t0) / 1000), s_wn->get_det_threshold(s_md, 1));
  ui_event(-1, b, "");
  return true;
}
void bluetti_wake_close(void) {
  if (s_md) s_wn->destroy(s_md);
  s_md = nullptr;
}
int bluetti_wake_chunk(void) { return s_md ? s_wn->get_samp_chunksize(s_md) : 0; }
bool bluetti_wake_feed(int16_t *pcm) { return s_md && s_wn->detect(s_md, pcm) == WAKENET_DETECTED; }
