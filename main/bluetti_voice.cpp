#include "bluetti_voice.h"

#include <cstdio>
#include <ctime>
#include <sys/stat.h>
#include <unistd.h>

#include "bluetti_power.h"
#include "bluetti_sound.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "nvs.h"
#include "voice_logic.h"

extern "C" void ui_event(int unit, const char *what, const char *src);
static const char *const DIR = "/sdcard/VOICE", *const TMP = "/sdcard/VOICE/SIRI.TMP";
// 0: the owner's own voice, 1: a machine voice
static const char *const PCMS[2] = {"/sdcard/VOICE/SIRI.PCM", "/sdcard/VOICE/SIRI2.PCM"};
static const size_t MOST = 48000 * 2 * 10;  // 10 s
static volatile int s_have[2] = {-1, -1};    // -1: not looked yet
static volatile int s_which = -1;
static volatile bool s_busy = false;
static volatile int64_t s_at = 0;
static int cfg(const char *k, int d) {
  nvs_handle_t h;
  int32_t v = d;
  if (nvs_open("voice", NVS_READONLY, &h) == ESP_OK) { nvs_get_i32(h, k, &v); nvs_close(h); }
  return (int)v;
}
static void put(const char *k, int v) {
  nvs_handle_t h;
  if (nvs_open("voice", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, k, v);
  nvs_commit(h);
  nvs_close(h);
}
int bluetti_voice_which(void) { if (s_which < 0) s_which = cfg("which", 0) == 1; return s_which; }
void bluetti_voice_set_which(int k) { s_which = k == 1; put("which", s_which); }
bool bluetti_voice_has(int k) {
  static int64_t at[2] = {-10000000, -10000000};  // "none" is looked at again: the card may not be there yet at the start
  k = k == 1;
  if (s_have[k] != 1 && esp_timer_get_time() - at[k] > 5000000) {
    at[k] = esp_timer_get_time();
    struct stat st;
    s_have[k] = stat(PCMS[k], &st) == 0 && st.st_size > 9600 ? 1 : 0;
  }
  return s_have[k] == 1;
}
bool bluetti_voice_have(void) { return bluetti_voice_has(bluetti_voice_which()); }
bool bluetti_voice_busy(void) { return s_busy; }
int64_t bluetti_voice_at(void) { return s_at; }
void bluetti_voice_mark(void) { s_at = esp_timer_get_time() / 1000; }
static volatile int s_auto = -1;
bool bluetti_voice_auto(void) { if (s_auto < 0) s_auto = cfg("auto", 0); return s_auto == 1; }
void bluetti_voice_set_auto(bool on) { s_auto = on; put("auto", on); ui_event(-1, on ? "voice: calls Siri by itself: on" : "voice: calls Siri by itself: off", ""); }
static volatile int s_homeOff = -1;
bool bluetti_voice_home_off(void) { if (s_homeOff < 0) s_homeOff = cfg("homeoff", 0); return s_homeOff == 1; }
void bluetti_voice_set_home_off(bool on) { s_homeOff = on; put("homeoff", on); ui_event(-1, on ? "voice: sharing off at home: on" : "voice: sharing off at home: off", ""); }
bool bluetti_voice_due(void) { return cfg("due", 0) == 1; }
void bluetti_voice_set_due(bool on) { put("due", on); }
int bluetti_voice_vol(void) { const int v = cfg("vol", 90); return v < 30 ? 30 : v > 100 ? 100 : v; }
void bluetti_voice_set_vol(int p) { put("vol", p < 30 ? 30 : p > 100 ? 100 : p); }
void bluetti_voice_hours(int *a, int *b) { *a = cfg("from", 22) % 24; *b = cfg("to", 7) % 24; }
void bluetti_voice_set_hours(int a, int b) { put("from", (a % 24 + 24) % 24); put("to", (b % 24 + 24) % 24); }
bool bluetti_voice_quiet(void) {
  const time_t t = time(nullptr);
  struct tm l;
  localtime_r(&t, &l);
  int a, b;
  bluetti_voice_hours(&a, &b);
  return VoiceLogic::quiet(t > 1700000000 ? l.tm_hour : -1, a, b);
}
// "インターネット共有をオンにして", 16 kHz mu-law, HTS Voice "Mei" (see ota/voice/README.md)
extern const uint8_t siri_cmd_start[] asm("_binary_siri_cmd_bin_start");
extern const uint8_t siri_cmd_end[] asm("_binary_siri_cmd_bin_end");
extern const uint8_t siri_off_start[] asm("_binary_siri_off8_bin_start");  // "... オフにして", 8 kHz
extern const uint8_t siri_off_end[] asm("_binary_siri_off8_bin_end");
static void ask(void *arg) {
  const bool off = arg != nullptr;
  const uint8_t *src = off ? siri_off_start : siri_cmd_start;
  const int up = off ? 6 : 3;
  bluetti_power_job(true);
  const size_t n = off ? siri_off_end - siri_off_start : siri_cmd_end - siri_cmd_start;
  bool ok = false;
  if (int16_t *b = (int16_t *)heap_caps_malloc(n * up * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) {
    for (size_t i = 0; i < n; i++) {  // 48 kHz, on a straight line between them
      const int x = ulaw16(src[i]), y = i + 1 < n ? ulaw16(src[i + 1]) : 0;
      for (int k = 0; k < up; k++) b[i * up + k] = (int16_t)(x + (y - x) * k / up);
    }
    ok = bluetti_sound_voice(b, n * up, bluetti_voice_vol());
    heap_caps_free(b);
  }
  bluetti_power_job(false);
  ui_event(-1, !ok ? "voice: could not be played" : off ? "voice: asked Siri to switch the hotspot off (machine voice)" : "voice: asked Siri for the hotspot (machine voice)", "");
  if (!off) s_at = esp_timer_get_time() / 1000;
  s_busy = false;
  vTaskDeleteWithCaps(nullptr);
}
bool bluetti_voice_ask(bool off) {
  if (s_busy) return false;
  s_busy = true;
  if (xTaskCreateWithCaps(ask, "voice", 6144, off ? (void *)1 : nullptr, 3, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) { s_busy = false; return false; }
  return true;
}
static void play(void *) {
  bluetti_power_job(true);
  bool ok = false;
  int16_t *b = (int16_t *)heap_caps_malloc(MOST, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (FILE *f = b ? fopen(PCMS[bluetti_voice_which()], "rb") : nullptr) {
    const size_t n = fread(b, 1, MOST, f) / 2;
    fclose(f);
    ok = n > 4800 && bluetti_sound_voice(b, n, bluetti_voice_vol());
  }
  heap_caps_free(b);
  bluetti_power_job(false);
  if (!ok) ui_event(-1, "voice: could not be played", "");
  s_at = esp_timer_get_time() / 1000;
  s_busy = false;
  vTaskDeleteWithCaps(nullptr);
}
bool bluetti_voice_play(const char *why) {
  if (s_busy || !bluetti_voice_have()) return false;
  s_busy = true;
  char m[100];
  snprintf(m, sizeof(m), "voice: calling Siri with %s voice (%s)", bluetti_voice_which() ? "the machine" : "the own", why);
  ui_event(-1, m, "");
  if (xTaskCreateWithCaps(play, "voice", 6144, nullptr, 3, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) { s_busy = false; return false; }
  return true;
}
bool bluetti_voice_save(int k, const int16_t *pcm, size_t n) {
  k = k == 1;
  if (s_busy || n < 4800 || n * 2 > MOST) return false;
  mkdir(DIR, 0775);
  FILE *f = fopen(TMP, "wb");
  if (!f) return false;
  const bool ok = fwrite(pcm, 2, n, f) == n;
  if (fclose(f) != 0 || !ok) { unlink(TMP); return false; }
  unlink(PCMS[k]);
  s_have[k] = rename(TMP, PCMS[k]) == 0 ? 1 : 0;
  if (s_have[k]) {
    bluetti_voice_set_which(k);
    ui_event(-1, k ? "voice: a machine voice is on the SD card" : "voice: a new recording is on the SD card", "");
  }
  return s_have[k] == 1;
}
void bluetti_voice_delete(void) {
  if (s_busy) return;
  unlink(PCMS[0]);
  s_have[0] = 0;
  if (bluetti_voice_has(1)) bluetti_voice_set_which(1);
  else bluetti_voice_set_auto(false);
  ui_event(-1, "voice: the recording was deleted", "");
}
