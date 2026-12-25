#include "bluetti_sound.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "m5stack-tab5.hpp"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const char *TAG = "bluetti_snd";
static bool s_ok = false;
static uint32_t s_sr = 48000;
static QueueHandle_t s_q = nullptr;

struct Tone {
  int freq;  // Hz, 0 = silence
  int ms;
};

// Feed the stream buffer in chunks, honouring how many bytes the BSP accepts
// each call (its buffer is small, ~70 ms), the way the espp example does.
static void pump(const uint8_t *data, size_t bytes) {
  auto &t = espp::M5StackTab5::get();
  size_t off = 0;
  int guard = 0;
  while (off < bytes && guard < 2000) {
    size_t want = bytes - off;
    if (want > 16384) want = 16384;
    size_t acc = t.play_audio(data + off, (uint32_t)want);
    if (acc == 0) {
      vTaskDelay(pdMS_TO_TICKS(10));
      guard++;
    } else {
      off += acc;
    }
  }
  vTaskDelay(pdMS_TO_TICKS(40));  // let the tail drain
}

// Build 16-bit interleaved stereo PCM for a tone sequence and play it.
static void genAndPlay(const Tone *seq, int n, float amp) {
  size_t total = 0;
  for (int i = 0; i < n; i++) total += (size_t)s_sr * seq[i].ms / 1000;
  if (!total) return;
  std::vector<int16_t> buf(total * 2);
  size_t p = 0;
  for (int i = 0; i < n; i++) {
    int samples = (int)((size_t)s_sr * seq[i].ms / 1000);
    int fade = (int)(s_sr * 4 / 1000);
    for (int k = 0; k < samples; k++) {
      float v = 0.0f;
      if (seq[i].freq > 0) {
        v = sinf(2.0f * (float)M_PI * seq[i].freq * k / s_sr);
        if (fade > 0 && samples > 2 * fade) {
          if (k < fade) v *= 0.5f * (1 - cosf((float)M_PI * k / fade));
          else if (k > samples - fade) v *= 0.5f * (1 - cosf((float)M_PI * (samples - k) / fade));
        }
      }
      int16_t s = (int16_t)(v * amp * 30000.0f);
      buf[p * 2] = s;
      buf[p * 2 + 1] = s;
      p++;
    }
  }
  pump((const uint8_t *)buf.data(), buf.size() * sizeof(int16_t));
}

static void soundTask(void *) {
  int id;
  while (true) {
    if (xQueueReceive(s_q, &id, portMAX_DELAY) != pdTRUE) continue;
    switch (id) {
      case 0: { static const Tone s[] = {{2000, 40}}; genAndPlay(s, 1, 0.6f); break; }
      case 1: { static const Tone s[] = {{1200, 70}, {1800, 90}}; genAndPlay(s, 2, 0.9f); break; }
      case 2: { static const Tone s[] = {{1800, 70}, {1200, 90}}; genAndPlay(s, 2, 0.9f); break; }
      case 3: { static const Tone s[] = {{1500, 60}}; genAndPlay(s, 1, 0.7f); break; }
      case 4: { static const Tone s[] = {{330, 130}, {0, 50}, {330, 170}}; genAndPlay(s, 3, 1.0f); break; }
      default: break;
    }
  }
}

static void post(int id);

void bluetti_sound_begin(void) {
  auto &t = espp::M5StackTab5::get();
  if (!t.initialize_audio(s_sr)) {
    ESP_LOGW(TAG, "audio init failed");
    return;
  }
  t.set_speaker_enabled(true);  // power the speaker amplifier
  t.enable_audio(true);         // start the output path
  t.mute(false);
  t.volume(90.0f);
  s_q = xQueueCreate(6, sizeof(int));
  if (!s_q) return;
  xTaskCreate(soundTask, "snd", 4096, nullptr, 1, nullptr);
  s_ok = true;
  ESP_LOGI(TAG, "audio ready (%u Hz)", (unsigned)s_sr);
  post(0);  // startup test beep — confirms the speaker works at boot
}

static volatile bool s_voice = false;
static volatile int s_vol = 90;
void bluetti_sound_set_volume(int pct) {
  if (!s_ok) return;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  s_vol = pct;
  if (s_voice) return;  // set when the voice is through
  espp::M5StackTab5::get().volume((float)pct);
}

static void post(int id) {
  if (s_ok && s_q && !s_voice) xQueueSend(s_q, &id, 0);
}
void bluetti_sound_tap(void) { post(0); }
void bluetti_sound_ac(void) { post(1); }
void bluetti_sound_dc(void) { post(2); }
void bluetti_sound_led(void) { post(3); }
void bluetti_sound_error(void) { post(4); }
bool bluetti_sound_voice(const int16_t *mono, size_t n, int vol) {
  if (!s_ok || s_voice) return false;
  s_voice = true;
  vTaskDelay(pdMS_TO_TICKS(500));  // a beep still playing ends
  auto &t = espp::M5StackTab5::get();
  t.volume((float)vol);
  static int16_t two[2 * 480];
  size_t off = 0;
  int idle = 0;
  while (off < n && idle < 200) {
    const size_t k = n - off < 480 ? n - off : 480;
    for (size_t i = 0; i < k; i++) two[2 * i] = two[2 * i + 1] = mono[off + i];
    size_t done = 0;
    while (done < k * 4 && idle < 200) {
      const size_t a = t.play_audio((const uint8_t *)two + done, (uint32_t)(k * 4 - done));
      if (a) { done += a; idle = 0; }
      else { vTaskDelay(pdMS_TO_TICKS(10)); idle++; }
    }
    off += k;
  }
  vTaskDelay(pdMS_TO_TICKS(150));
  t.volume((float)s_vol);
  s_voice = false;
  return idle < 200;
}
