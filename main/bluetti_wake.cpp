// See bluetti_wake.h.
#include "bluetti_wake.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "bluetti_ota.h"
#include "bluetti_wifi.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_flash.h"
#include "esp_ota_ops.h"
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
#include "nvs.h"

extern "C" void ui_event(int unit, const char *what, const char *src);
static const char *T = "wake";
#define WAKE_URL "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/wake/wake.bin"
static uint32_t AT = 0xC00000;              // wake model store: old layout 0xC00000, grown 0xF00000 (set in begin)
static const uint32_t ROOM = 0x100000;
struct Head { char magic[4]; uint32_t size, crc; char name[24], words[28]; };
static_assert(sizeof(Head) == 64);
static Head s_h = {};
static uint8_t *s_buf = nullptr;  // Head and model, PSRAM
static volatile wake_state_t s_state = WAKE_NONE;
static volatile int s_pct = 0;
static char s_err[48] = "";
static uint32_t s_off = 0;
static volatile int s_limit = 54;  // percent; the model's own is 58 and always counts
static const esp_wn_iface_t *s_wn = nullptr;
static model_iface_data_t *s_md = nullptr;
static int64_t s_freshTill = 0;  // the numbers right after a clean start mean nothing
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
  {  // the model sits behind ota_1; on the grown (0x770000) layout that is 0xF00000
    const esp_partition_t *r = esp_ota_get_running_partition();
    if (r && r->size >= 0x770000) AT = 0xF00000;
  }
  nvs_handle_t h;
  int32_t v = 0;
  if (nvs_open("mic", NVS_READONLY, &h) == ESP_OK) {
    if (nvs_get_i32(h, "lim3", &v) == ESP_OK && v >= 45 && v <= 58) s_limit = (int)v;
    nvs_close(h);
  }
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
  EXT_RAM_BSS_ATTR static uint8_t sec[4096];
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
// What the engine complains about while it is made goes into EVENTS: nobody has a serial line here.
static vprintf_like_t s_oldLog = nullptr;
static volatile int s_logLeft = 0;
static TaskHandle_t s_logTask = nullptr;
static int logCatch(const char *f, va_list a) {
  if (s_logLeft > 0 && xTaskGetCurrentTaskHandle() == s_logTask) {
    s_logLeft = s_logLeft - 1;
    char b[120];
    va_list c;
    va_copy(c, a);
    vsnprintf(b, sizeof(b), f, c);
    va_end(c);
    char o[130] = "wake log: ";
    int n = strlen(o);
    for (const char *p = b; *p && n < 125; p++) if ((unsigned char)*p >= ' ' && *p != 0x7F) o[n++] = *p;
    o[n] = 0;
    ui_event(-1, o, "");
  }
  return s_oldLog ? s_oldLog(f, a) : 0;
}
static void logOn(int lines) {
  s_logTask = xTaskGetCurrentTaskHandle();
  s_logLeft = lines;
  if (!s_oldLog) s_oldLog = esp_log_set_vprintf(logCatch);
}
bool bluetti_wake_open(void) {
  if (s_md) return true;
  if (!s_list) return false;
  char *name = esp_srmodel_filter(s_list, "wn", nullptr);
  s_wn = name ? esp_wn_handle_from_name(name) : nullptr;
  const int64_t t0 = esp_timer_get_time();
  logOn(14);
  // Everything it asks for goes to PSRAM where it does not insist: it took 22 KB of the fast
  // memory, and an update over the net took 7 min instead of 1 or did not start.
  const int before = (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  heap_caps_malloc_extmem_enable(32);
  s_md = s_wn ? s_wn->create(name, DET_MODE_95) : nullptr;  // from PSRAM
  heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
  const int took = before - (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!s_md) { fail("the words do not start"); return false; }
  s_freshTill = esp_timer_get_time() + 2000000LL;
  char b[128];
  snprintf(b, sizeof(b), "wake word: listening (%s, %d ms to start, limit %d, its own %.2f, %d B of fast memory)", name, (int)((esp_timer_get_time() - t0) / 1000), s_limit, s_wn->get_det_threshold(s_md, 1), took);
  ui_event(-1, b, "");
  return true;
}
void bluetti_wake_close(void) {
  if (s_md) s_wn->destroy(s_md);
  s_md = nullptr;
}
int bluetti_wake_chunk(void) { return s_md ? s_wn->get_samp_chunksize(s_md) : 0; }
// ESP-SR gives no score. In this very version (3.0.0) the model handle points to its WakeNetX,
// which has at 196 the triggers (each: sums, best sum) and at 200 the window lengths.
static float score() {
  const uint8_t *x = *(const uint8_t *const *)s_md;
  const float *const *const *tr = *(const float *const *const *const *)(x + 196);
  const int *win = *(const int *const *)(x + 200);
  if (!tr || !tr[0] || !tr[0][0] || !win || win[0] < 1 || win[0] > 200) return 0;
  const float v = tr[0][0][0] / win[0];
  return v > 0 && v < 1.01f ? v : 0;
}
// for the self-test: the numbers inside, same places as above
static void inside(const char *when) {
  const uint8_t *x = *(const uint8_t *const *)s_md;
  auto I = [&](int o) { return *(const int *)(x + o); };
  const int dim = I(12), frames = I(68);
  const int16_t *f = *(const int16_t *const *)(x + 108);
  int lo = 32767, hi = -32768;
  long long sum = 0;
  const int n = dim * frames;
  if (!f || n < 1 || n > 4096) return;
  for (int i = 0; i < n; i++) { if (f[i] < lo) lo = f[i]; if (f[i] > hi) hi = f[i]; sum += f[i]; }
  const uint8_t *in = *(const uint8_t *const *)(x + 88), *out = *(const uint8_t *const *)(x + 92);
  const int16_t *od = *(const int16_t *const *)(out + 52);
  char b[150];
  snprintf(b, sizeof(b), "wake inside %s: %dx%d len %d step %d stage %d/%d feat %d..%d mean %d e%d out n%d e%d: %d %d %d %d", when, frames, dim, I(32), I(36), I(164), I(160), lo, hi, (int)(sum / n),
           *(const int *)(in + 24), *(const int *)(out + 4), *(const int *)(out + 24), od[0], od[1], od[2], od[3]);
  ui_event(-1, b, "");
}
static volatile int s_best = 0, s_usMax = 0;
static int64_t s_bestAt = 0;
static float s_gain = 1;
bool bluetti_wake_feed(int16_t *pcm) {
  if (!s_md) return false;
  const int n = bluetti_wake_chunk();
  // Three times as loud, always the same: a lift that followed each word bent the first sound of
  // it (fits 49..55 of 58). Only a loud room turns it down, and that stays for a while.
  int peak = 1;
  for (int i = 0; i < n; i++) { const int a = abs(pcm[i]); if (a > peak) peak = a; }
  static float env = 0;
  env = peak > env ? peak : env * 0.998f;  // half in about 8 s
  const float g = env * 3 > 28000 ? 28000 / env : 3;
  for (int i = 0; i < n; i++) {
    const float v = pcm[i] * (s_gain + (g - s_gain) * i / n);
    pcm[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
  }
  s_gain = g;
  const int64_t t0 = esp_timer_get_time();
  const int r = s_wn->detect(s_md, pcm);
  const int us = (int)(esp_timer_get_time() - t0);
  if (us > s_usMax) s_usMax = us;
  const int sc = (int)(score() * 100 + 0.5f);
  if (sc >= s_best || t0 - s_bestAt > 3000000LL) { s_best = sc; s_bestAt = t0; }
  // Our own, lower limit: not in the first 2 s (at 50 it called itself again and again), and
  // once it has fired the sound must first stop fitting.
  static bool armed = true;
  static int top = 0;
  if (sc < s_limit - 10) armed = true;
  const bool own = armed && t0 > s_freshTill && sc >= s_limit;
  char b[80];
  if (sc > top) top = sc;
  if (r <= 0 && !own) {  // a near miss goes into EVENTS once it is over
    static int64_t at = 0;
    if (sc < 35 && top) {
      if (top >= 45 && t0 > s_freshTill && t0 - at > 3000000LL) {
        at = t0;
        snprintf(b, sizeof(b), "wake word: fit %d of %d, not called", top, s_limit);
        ui_event(-1, b, "");
      }
      top = 0;
    }
    return false;
  }
  snprintf(b, sizeof(b), "wake word: fit %d, called by %s, loudness %d x%.1f", sc, r > 0 ? "the engine" : "our limit", peak, g);
  ui_event(-1, b, "");
  armed = false;
  top = 0;
  return true;
}
void bluetti_wake_clean(void) {
  if (s_md) s_wn->clean(s_md);
  s_freshTill = esp_timer_get_time() + 2000000LL;
}
int bluetti_wake_score(void) { return s_best; }
int bluetti_wake_limit(void) { return s_limit; }
void bluetti_wake_set_limit(int v) {
  s_limit = v < 45 ? 45 : v > 58 ? 58 : v;
  nvs_handle_t h;
  if (nvs_open("mic", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "lim3", s_limit);
  nvs_commit(h);
  nvs_close(h);
}
static char s_test[64] = "";
void bluetti_wake_test_begin(void) { strcpy(s_test, "..."); }
const char *bluetti_wake_test_text(void) { return s_test; }
extern const uint8_t tstStart[] asm("_binary_wake_test_bin_start");
void bluetti_wake_selftest(void) {
  if (!s_md) return;
  const int n = bluetti_wake_chunk();
  EXT_RAM_BSS_ATTR alignas(16) static int16_t x[2048];
  int len[3];
  memcpy(len, tstStart, sizeof(len));
  int o = 0;
  char res[64] = "";
  logOn(8);
  s_usMax = 0;
  for (int loud = 0; loud < 2; loud++) {  // as it is, and as quiet as from across the room
    const int8_t *p = (const int8_t *)tstStart + sizeof(len);
    for (int v = 0; v < 3; v++) {
      s_wn->clean(s_md);
      float best = 0;
      bool hit = false;
      int64_t us = 0;
      int k = 0;
      for (int a = 0; a + n <= len[v]; a += n, k++) {
        for (int i = 0; i < n; i++) {
          const float y = p[a + i] / 127.0f;
          x[i] = (int16_t)((y < 0 ? -1 : 1) * (expf(fabsf(y) * 5.5451774f) - 1) / 255 * 32767 * (loud ? 0.06f : 1));
        }
        const int64_t t0 = esp_timer_get_time();
        const int r = s_wn->detect(s_md, x);
        us += esp_timer_get_time() - t0;
        const float sc = score();
        if (sc > best) best = sc;
        if (!loud && v == 0 && (k == 20 || k == 45 || k == 46 || k == 47)) inside(k == 20 ? "silence" : "speech");
        if (r > 0) hit = true;
      }
      p += len[v];
      o += snprintf(res + o, sizeof(res) - o, "%d%s  ", (int)(best * 100 + 0.5f), hit ? "+" : "");
      char b[96];
      snprintf(b, sizeof(b), "wake word test: voice %d %s: fits %.3f, needs %.3f, %s, %d us a piece", v + 1, loud ? "quiet" : "loud", best, s_wn->get_det_threshold(s_md, 1), hit ? "called" : "not called", k ? (int)(us / k) : 0);
      ui_event(-1, b, "");
      vTaskDelay(1);
    }
  }
  bluetti_wake_clean();
  strcpy(s_test, res);
}
