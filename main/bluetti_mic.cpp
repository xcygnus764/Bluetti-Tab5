// See bluetti_mic.h.
#include "bluetti_mic.h"

#include <string.h>
#include <string>

#include "bluetti_ble.h"
#include "bluetti_ota.h"
#include "bluetti_voice.h"
#include "bluetti_wake.h"
#include "bluetti_wifi.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "m5stack-tab5.hpp"
#include "nvs.h"
#include "say_logic.h"

extern "C" void ui_event(int unit, const char *what, const char *src);
static const char *T = "mic";
static const int SR = 16000, MAX_S = 8, CAP = SR * MAX_S;
static char s_key[200] = "";
static volatile mic_state_t s_state = MIC_IDLE;
static char s_text[256] = "", s_err[64] = "";
static volatile bool s_stop = false, s_cancel = false;
static volatile int s_level = 0, s_ms = 0;
static TaskHandle_t s_task = nullptr;
static int16_t *s_pcm = nullptr;  // PSRAM, 16 kHz mono: the sentence
static int s_n = 0;
static const uint32_t RING = 1u << 16;  // 4 s, what the microphones gave last
static int16_t *s_ring = nullptr;
static volatile uint32_t s_w = 0;       // written so far
static volatile int s_call = 0;         // called by name: 0 off, 1 on, 2 eager
static volatile bool s_tst = false;
static volatile bool s_req = false, s_called = false, s_byName = false, s_hears = false;

static bool groq() { return !strncmp(s_key, "gsk_", 4); }
void bluetti_mic_begin(void) {
  nvs_handle_t h;
  if (nvs_open("mic", NVS_READONLY, &h) != ESP_OK) return;
  size_t n = sizeof(s_key);
  if (nvs_get_str(h, "key", s_key, &n) != ESP_OK) s_key[0] = 0;
  int32_t v = 0;
  if (nvs_get_i32(h, "call", &v) == ESP_OK && v > 0) s_call = 1;
  nvs_close(h);
}
bool bluetti_mic_ready(void) { return s_key[0] != 0; }
bool bluetti_mic_set_key(const char *k) {
  while (*k == ' ' || *k == '\n' || *k == '\r' || *k == '\t') k++;
  char b[sizeof(s_key)];
  if (strlen(k) >= sizeof(b)) return false;
  strcpy(b, k);
  for (int l = (int)strlen(b); l > 0 && (unsigned char)b[l - 1] <= ' '; l--) b[l - 1] = 0;
  if (b[0] && strncmp(b, "gsk_", 4) && strncmp(b, "sk-", 3)) return false;
  if (b[0] && strlen(b) < 20) return false;
  for (const char *p = b; *p; p++) if ((unsigned char)*p <= ' ' || (unsigned char)*p > '~') return false;
  nvs_handle_t h;
  if (nvs_open("mic", NVS_READWRITE, &h) != ESP_OK) return false;
  bool ok = b[0] ? nvs_set_str(h, "key", b) == ESP_OK : (nvs_erase_key(h, "key"), true);
  ok = nvs_commit(h) == ESP_OK && ok;
  nvs_close(h);
  if (ok) strcpy(s_key, b);
  return ok;
}
void bluetti_mic_key_hint(char *out, int n) {
  const int l = (int)strlen(s_key);
  if (!l) snprintf(out, n, "-");
  else snprintf(out, n, "%s ...%s", groq() ? "Groq" : "OpenAI", s_key + l - 4);
}

// 48 kHz stereo -> 16 kHz mono: a 24 tap low-pass at 7 kHz, every third value
static void onSound(const uint8_t *d, size_t bytes) {
  static float z[24];
  static int zi = 0, ph = 0;
  static float c[24];
  static bool made = false;
  if (!made) {
    float sum = 0;
    for (int i = 0; i < 24; i++) {
      const float x = (i - 11.5f) * 2 * 7000 / 48000;
      c[i] = sinf((float)M_PI * x) / ((float)M_PI * x) * (0.54f - 0.46f * cosf(2 * (float)M_PI * i / 23));
      sum += c[i];
    }
    for (float &v : c) v /= sum;
    made = true;
  }
  const int16_t *p = (const int16_t *)d;
  uint32_t w = s_w;
  for (size_t i = 0; i + 1 < bytes / 2; i += 2) {
    z[zi] = (p[i] + p[i + 1]) * 0.5f;
    zi = (zi + 1) % 24;
    if (++ph < 3) continue;
    ph = 0;
    float v = 0;
    for (int k = 0; k < 24; k++) v += c[k] * z[(zi + k) % 24];
    s_ring[w++ & (RING - 1)] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
  }
  s_w = w;
}
static void fail(const char *w) {
  snprintf(s_err, sizeof(s_err), "%s", w);
  char b[96];
  snprintf(b, sizeof(b), "voice command: %s", w);
  ui_event(-1, b, "");
  s_state = MIC_ERROR;
}
static bool put(esp_http_client_handle_t c, const char *d, int n) {
  while (n > 0) {
    const int k = esp_http_client_write(c, d, n > 4096 ? 4096 : n);
    if (k <= 0 || s_cancel) return false;
    d += k;
    n -= k;
  }
  return true;
}
// the recording as a WAV file in a form, as both services take it
static void ask(int from, int to) {
  static const char B[] = "----DisplayPlus7d3f9a";
  const int n = to - from, bytes = n * 2;
  int peak = 1;
  for (int i = from; i < to; i++) { const int a = abs(s_pcm[i]); if (a > peak) peak = a; }
  const float g = 26000.0f / peak < 20 ? 26000.0f / peak : 20;
  for (int i = from; i < to; i++) s_pcm[i] = (int16_t)(s_pcm[i] * g);
  const bool q = groq();
  std::string h;
  auto field = [&](const char *k, const char *v) { h += std::string("--") + B + "\r\nContent-Disposition: form-data; name=\"" + k + "\"\r\n\r\n" + v + "\r\n"; };
  field("model", q ? "whisper-large-v3-turbo" : "gpt-4o-mini-transcribe");
  field("language", "ja");
  field("response_format", "json");
  field("temperature", "0");
  field("prompt", "1号機のACを切って。2号機のDCをオン。全部のACをオフ。明るさ5。照明を消して。残量は。テザリングをオン。iPhoneはどこ。");
  h += std::string("--") + B + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"a.wav\"\r\nContent-Type: audio/wav\r\n\r\n";
  uint8_t w[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0};
  auto u32 = [&](int o, uint32_t v) { for (int i = 0; i < 4; i++) w[o + i] = v >> (8 * i); };
  u32(4, 36 + bytes); u32(24, SR); u32(28, SR * 2); w[32] = 2; w[34] = 16; memcpy(w + 36, "data", 4); u32(40, bytes);
  const std::string tail = std::string("\r\n--") + B + "--\r\n";
  esp_http_client_config_t cfg = {};
  cfg.url = q ? "https://api.groq.com/openai/v1/audio/transcriptions" : "https://api.openai.com/v1/audio/transcriptions";
  cfg.method = HTTP_METHOD_POST;
  cfg.timeout_ms = 12000;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.buffer_size = 2048;
  cfg.buffer_size_tx = 2048;
  const int64_t t0 = esp_timer_get_time();
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) return fail("not enough memory");
  const std::string auth = std::string("Bearer ") + s_key;
  esp_http_client_set_header(c, "Authorization", auth.c_str());
  esp_http_client_set_header(c, "Content-Type", (std::string("multipart/form-data; boundary=") + B).c_str());
  int st = -1, got = 0;
  EXT_RAM_BSS_ATTR static char a[2048];
  if (esp_http_client_open(c, (int)(h.size() + 44 + bytes + tail.size())) == ESP_OK && put(c, h.data(), h.size()) && put(c, (const char *)w, 44) &&
      put(c, (const char *)(s_pcm + from), bytes) && put(c, tail.data(), tail.size())) {
    esp_http_client_fetch_headers(c);
    st = esp_http_client_get_status_code(c);
    int r;
    while (got < (int)sizeof(a) - 1 && (r = esp_http_client_read(c, a + got, sizeof(a) - 1 - got)) > 0) got += r;
  }
  a[got] = 0;
  esp_http_client_close(c);
  esp_http_client_cleanup(c);
  s_ms = (int)((esp_timer_get_time() - t0) / 1000);
  if (s_cancel) { s_state = MIC_IDLE; return; }
  ESP_LOGI(T, "%s: %d in %d ms, %d ms of sound", q ? "groq" : "openai", st, (int)s_ms, n / 16);
  if (st == 401 || st == 403) return fail("the key is not accepted");
  if (st == 429) return fail("the service's limit is reached, try later");
  if (st < 0) return fail("the speech service cannot be reached");
  if (st != 200) { char e[48]; snprintf(e, sizeof(e), "the speech service answered %d", st); return fail(e); }
  std::string x;
  if (!say_json(a, &x)) return fail("the answer was not understood");
  if (x.size() >= sizeof(s_text)) { x.resize(sizeof(s_text) - 1); while (!x.empty() && ((unsigned char)x.back() & 0xC0) == 0x80) x.pop_back(); if (!x.empty()) x.pop_back(); }
  strcpy(s_text, x.c_str());
  s_state = MIC_TEXT;
}
static bool s_rec = false;
static volatile int64_t s_restTill = 0;
static volatile bool s_holds = false;  // the engine or the microphones run
static bool loading() {
  int pct = 0;
  return esp_timer_get_time() < s_restTill || bluetti_ota_state() == OTA_UPDATING || bluetti_ota_prefetch(&pct) == 1;
}
static bool recOn() {
  if (s_rec) return true;
  auto &t = espp::M5StackTab5::get();
  t.microphone_volume(85.0f);  // about 32 dB
  s_rec = t.start_audio_recording([](const uint8_t *d, size_t l) { onSound(d, l); });
  return s_rec;
}
static void recOff() {
  if (s_rec) espp::M5StackTab5::get().stop_audio_recording();
  s_rec = false;
}
// one sentence from place r of the ring on; quietLevel: what the room sounded like before a call
static void sentence(uint32_t r, bool called, float quietLevel) {
  SayEnd e;
  if (called) {  // no click, but perhaps the end of the name, and the Tab5's own short tone
    e.n = 10 - 15;
    e.floor0 = quietLevel;
  }
  int at = 0;
  s_n = 0;
  const int64_t t0 = esp_timer_get_time();
  bool over = false;
  while (!over && !s_stop && !s_cancel && s_n < CAP - 320 && esp_timer_get_time() - t0 < (MAX_S + 2) * 1000000LL) {
    while (r != s_w && s_n < CAP) s_pcm[s_n++] = s_ring[r++ & (RING - 1)];
    while (!over && s_n - at >= 320) {
      over = e.step(s_pcm + at, 320);
      at += 320;
      const float db = 20 * log10f(e.level < 1 ? 1 : e.level);
      s_level = db < 30 ? 0 : db > 80 ? 100 : (int)((db - 30) * 2);
    }
    if (!e.spoke && at > SR * 5) break;  // nobody speaks
    vTaskDelay(pdMS_TO_TICKS(15));
  }
  s_level = 0;
  if (!s_call) recOff();
  if (s_cancel) { s_state = MIC_IDLE; return; }
  if (s_n < SR / 2) return fail("the microphone gave no sound");
  if (!e.spoke) return fail("nothing was heard");
  int from = called ? 0 : (e.first - 15) * 320, to = s_n;  // 0.3 s before the first word
  if (from < 0) from = 0;
  if (over) to -= 35 * 320;
  if (to - from < SR) to = from + SR < s_n ? from + SR : s_n;
  s_state = MIC_SEND;
  ask(from, to);
}
// 4 hours in the parked car stayed below 750, a door or the start is 20000 (nonchan 2026-12-26)
static const int LOUD = 4000;
static volatile int s_loud = 0;
static volatile uint32_t s_loudAt = 0;  // ms
int bluetti_mic_loud(int64_t *atUs) {
  const int l = s_loud;
  if (atUs) *atUs = esp_timer_get_time() - (int64_t)(uint32_t)((uint32_t)(esp_timer_get_time() / 1000) - s_loudAt) * 1000;
  return l;
}
static void task(void *) {
  uint32_t r = 0;
  int opened = 0, lost = 0, lagged = 0, loudest = 0;
  float room = 0;  // the quietest level lately
  EXT_RAM_BSS_ATTR alignas(16) static int16_t x[2048];
  for (;;) {
    ulTaskNotifyTake(pdTRUE, s_call || s_req ? pdMS_TO_TICKS(20) : portMAX_DELAY);
    if (opened && opened != s_call) { bluetti_wake_close(); opened = 0; }
    if (!opened || !s_rec) s_hears = false;
    if (s_req) {
      s_req = false;
      if (!recOn()) { fail("the microphone does not start"); continue; }
      sentence(s_w, false, 0);
      r = s_w;
      continue;
    }
    // A download of the program, in the background too: the microphones and the engine rest and
    // give their fast memory back (22 KB of about 70), or the download gets slow.
    if (loading()) {
      s_hears = false;
      if (opened) { bluetti_wake_close(); opened = 0; ui_event(-1, "wake word: rests while an update is downloaded", ""); }
      recOff();
      s_holds = false;
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }
    if (!s_call || !s_key[0]) { recOff(); continue; }
    if (!opened) {
      if (!bluetti_wake_open()) continue;
      opened = s_call;
      s_holds = true;
      r = s_w;
    }
    if (s_tst) {
      s_tst = false;
      bluetti_wake_selftest();
      r = s_w;
    }
    // not while the Tab5 itself speaks, updates, or a result is still on the screen being asked for
    if (bluetti_voice_busy() || bluetti_ota_state() == OTA_UPDATING || s_state == MIC_LISTEN || s_state == MIC_SEND) { r = s_w; continue; }
    if (!recOn()) { if (!(lost++ % 3000)) ui_event(-1, "wake word: the microphone does not start", ""); continue; }
    s_hears = true;
    const int k = bluetti_wake_chunk();
    if (k < 160 || k > 2048) continue;
    if (s_w - r > RING - 4096) { r = s_w - k; lagged++; }  // fell behind
    {  // now and then into EVENTS: what it hears and how well it fits
      static int64_t at = 0;
      static int best = 0;
      const int64_t now = esp_timer_get_time();
      if (bluetti_wake_score() > best) best = bluetti_wake_score();
      if (now - at > 60000000LL) {
        char b[96];
        snprintf(b, sizeof(b), "wake word: best fit %d of %d, room %d, loudest %d, behind %d times", best, bluetti_wake_limit(), (int)room, loudest, lagged);
        if (at && (best >= 15 || lagged)) ui_event(-1, b, "");
        at = now;
        best = loudest = lagged = 0;
      }
    }
    while ((int)(s_w - r) >= k) {
      double en = 0;
      for (int i = 0; i < k; i++) { x[i] = s_ring[(r + i) & (RING - 1)]; en += (double)x[i] * x[i]; }
      r += k;
      const float lv = (float)sqrt(en / k);
      if (lv > loudest) loudest = (int)lv;
      if (lv > LOUD) { s_loudAt = (uint32_t)(esp_timer_get_time() / 1000); s_loud = (int)lv; }
      if (room <= 0 || lv < room) room = lv;
      else room += (lv - room) * 0.01f;
      if (!bluetti_wake_feed(x)) continue;
      s_stop = s_cancel = false;
      s_err[0] = s_text[0] = 0;
      s_ms = 0;
      s_byName = true;
      s_state = MIC_LISTEN;
      s_called = true;
      s_hears = false;
      sentence(r, true, room);
      bluetti_wake_clean();
      r = s_w;
      break;
    }
  }
}
static bool ensure() {
  if (!s_pcm) s_pcm = (int16_t *)heap_caps_malloc(CAP * 2, MALLOC_CAP_SPIRAM);
  if (!s_ring) s_ring = (int16_t *)heap_caps_calloc(RING, 2, MALLOC_CAP_SPIRAM);
  if (!s_pcm || !s_ring) return false;
  if (!s_task && xTaskCreateWithCaps(task, "mic", 16384, nullptr, 4, &s_task, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) s_task = nullptr;
  return s_task != nullptr;
}
bool bluetti_mic_start(void) {
  if (s_state == MIC_LISTEN || s_state == MIC_SEND || !s_key[0]) return false;
  s_err[0] = s_text[0] = 0;
  s_stop = s_cancel = s_byName = s_called = false;
  s_ms = 0;
  if (bluetti_voice_busy()) { fail("the speaker is in use"); return true; }
  if (bluetti_ota_state() == OTA_UPDATING) { fail("the Tab5 is being updated"); return true; }
  if (!ensure()) { fail("not enough memory"); return true; }
  s_state = MIC_LISTEN;
  s_req = true;
  xTaskNotifyGive(s_task);
  return true;
}
int bluetti_mic_call(void) { return s_call; }
void bluetti_mic_set_call(int v) {
  s_call = v;
  nvs_handle_t h;
  if (nvs_open("mic", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_i32(h, "call", v);
    nvs_commit(h);
    nvs_close(h);
  }
  if (v && bluetti_wake_state() == WAKE_NONE) bluetti_wake_fetch();
  if (s_task) xTaskNotifyGive(s_task);
}
void bluetti_mic_rest(void) {
  if (!s_holds) return;
  s_restTill = esp_timer_get_time() + 20000000LL;
  for (int i = 0; i < 40 && s_holds; i++) vTaskDelay(pdMS_TO_TICKS(25));
}
void bluetti_mic_selftest(void) { bluetti_wake_test_begin(); s_tst = true; if (s_task) xTaskNotifyGive(s_task); }
bool bluetti_mic_hears(void) { return s_hears; }
bool bluetti_mic_by_name(void) { return s_byName; }
bool bluetti_mic_called(void) {
  if (!s_called) return false;
  s_called = false;
  return true;
}
void bluetti_mic_tick(void) {
  bluetti_wake_tick();
  static bool on = false;
  const bool want = s_call && s_key[0];
  if (want == on || esp_timer_get_time() < 25000000LL) return;  // the start has other things to do first
  if (!want) { on = false; return; }
  if (!bluetti_wake_load() || !ensure()) return;
  on = true;
  xTaskNotifyGive(s_task);
}
void bluetti_mic_stop(void) { s_stop = true; }
void bluetti_mic_cancel(void) { s_cancel = true; if (s_state == MIC_TEXT || s_state == MIC_ERROR) s_state = MIC_IDLE; }
mic_state_t bluetti_mic_state(void) { return s_state; }
int bluetti_mic_level(void) { return s_level; }
const char *bluetti_mic_text(void) { return s_text; }
const char *bluetti_mic_error(void) { return s_err; }
int bluetti_mic_ms(void) { return s_ms; }
void bluetti_mic_done(void) { if (s_state == MIC_TEXT || s_state == MIC_ERROR) s_state = MIC_IDLE; }
