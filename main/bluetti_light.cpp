// External light PWM — see bluetti_light.h.
#include "bluetti_light.h"

#include <cmath>

#include "driver/ledc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *T = "bluetti_light";

// Tab5 Grove Port.A: GND / 5V(EXT_5V) / G53 / G54. Measured on this board the
// MOSFET SIG wire lands on G54 (the Grove colour/GPIO order is swapped vs the
// docs, same surprise as the CoreS3 board), so drive G54.
#define LIGHT_GPIO 54
#define LIGHT_MODE LEDC_LOW_SPEED_MODE
#define LIGHT_TIMER LEDC_TIMER_2    // avoid the display backlight's LEDC timer/ch
#define LIGHT_CH LEDC_CHANNEL_2
// 1 kHz: raising this (tried 25 kHz) made the 5V-rail droop smaller, but the
// Grove-MOSFET can't switch cleanly in the ~1 us on-pulses that short duties
// need at 25 kHz, so the low/mid dimming steps collapsed. 1 kHz gives the right
// dimming range; the rail-droop resets are fixed properly in hardware (a bulk
// cap at the LED), not by trading away dimming. Soft-start below still helps.
#define LIGHT_FREQ 1000
#define LIGHT_RES LEDC_TIMER_8_BIT  // 0..255

#define LIGHT_FREQ_MIN 100
#define LIGHT_FREQ_MAX 40000

static int s_level = 0;
static volatile bool s_known = false;
bool bluetti_light_known(void) { return s_known; }
static uint32_t s_duty = 0;  // current PWM duty, for the soft-start ramp
static int s_saved = -1;     // level last written to NVS, to avoid needless writes
static int s_freq = LIGHT_FREQ;  // PWM frequency (Hz), runtime-tunable + persisted

// Persist the level so it survives a reboot (bluetti_light_restore reapplies it).
static void save_level(int level) {
  if (level == s_saved) return;
  nvs_handle_t h;
  if (nvs_open("blight", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "lvl", level);
  nvs_commit(h);
  nvs_close(h);
  s_saved = level;
}

static void save_freq(int hz) {
  nvs_handle_t h;
  if (nvs_open("blight", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "freq", hz);
  nvs_commit(h);
  nvs_close(h);
}

// gamma ~2 with a small floor so level 1 is visible (matches the CoreS3 light)
static uint32_t duty_for(int level) {
  if (level <= 0) return 0;
  // Level 10 = truly 100% on (duty 2^8): the output stays high with no PWM
  // switching at all. 255 would still leave a tiny off pulse every cycle.
  if (level >= 10) return 256;
  float g = (float)level / 10.0f;
  g = g * g;
  uint32_t d = (uint32_t)(6.0f + (255.0f - 6.0f) * g + 0.5f);
  return d;
}

void bluetti_light_begin(void) {
  // Restore the saved PWM frequency (default LIGHT_FREQ) so a tuned value sticks.
  {
    nvs_handle_t h;
    int32_t f = 0;
    if (nvs_open("blight", NVS_READONLY, &h) == ESP_OK) {
      if (nvs_get_i32(h, "freq", &f) == ESP_OK && f >= LIGHT_FREQ_MIN && f <= LIGHT_FREQ_MAX)
        s_freq = (int)f;
      nvs_close(h);
    }
  }
  ledc_timer_config_t t = {};
  t.speed_mode = LIGHT_MODE;
  t.duty_resolution = LIGHT_RES;
  t.timer_num = LIGHT_TIMER;
  t.freq_hz = s_freq;
  t.clk_cfg = LEDC_AUTO_CLK;
  ledc_timer_config(&t);

  ledc_channel_config_t c = {};
  c.gpio_num = LIGHT_GPIO;
  c.speed_mode = LIGHT_MODE;
  c.channel = LIGHT_CH;
  c.timer_sel = LIGHT_TIMER;
  c.intr_type = LEDC_INTR_DISABLE;
  c.duty = 0;
  c.hpoint = 0;
  ledc_channel_config(&c);

  // Start OFF without touching NVS (the channel config already sets duty 0), so
  // the saved level survives boot for bluetti_light_restore() to reapply later.
  s_level = 0;
  s_duty = 0;
  ESP_LOGI(T, "external light PWM ready on G%d", LIGHT_GPIO);
}

void bluetti_light_set(int level) {
  if (level < 0) level = 0;
  if (level > 10) level = 10;
  s_level = level;
  s_known = true;
  // Soft-start/stop: ramp the duty to the target over ~50ms instead of stepping
  // it instantly, so the LED current rises/falls gently. A hard 0->on step draws
  // an inrush spike that dips the shared 5V rail; the ramp spreads it out.
  int32_t cur = (int32_t)s_duty, tgt = (int32_t)duty_for(level);
  const int steps = 10;
  for (int i = 1; i <= steps; i++) {
    int32_t d = cur + (tgt - cur) * i / steps;
    ledc_set_duty(LIGHT_MODE, LIGHT_CH, (uint32_t)d);
    ledc_update_duty(LIGHT_MODE, LIGHT_CH);
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  ledc_set_duty(LIGHT_MODE, LIGHT_CH, (uint32_t)tgt);
  ledc_update_duty(LIGHT_MODE, LIGHT_CH);
  s_duty = (uint32_t)tgt;
  save_level(level);  // remember across reboots
}

int bluetti_light_get(void) { return s_level; }

int bluetti_light_get_freq(void) { return s_freq; }

// Change the PWM frequency at runtime and persist it. Higher = smaller 5V-rail
// droop but the MOSFET can't make the short low-duty pulses (dimming collapses);
// lower = better dimming but more droop. Lets the user find the sweet spot live.
void bluetti_light_set_freq(int hz) {
  if (hz < LIGHT_FREQ_MIN) hz = LIGHT_FREQ_MIN;
  if (hz > LIGHT_FREQ_MAX) hz = LIGHT_FREQ_MAX;
  if (ledc_set_freq(LIGHT_MODE, LIGHT_TIMER, (uint32_t)hz) != ESP_OK) return;  // keep old on failure
  s_freq = hz;
  save_freq(hz);
  // reassert the current duty so the output resumes at the same brightness
  ledc_set_duty(LIGHT_MODE, LIGHT_CH, (uint32_t)duty_for(s_level));
  ledc_update_duty(LIGHT_MODE, LIGHT_CH);
  s_duty = duty_for(s_level);
  ESP_LOGI(T, "PWM freq set to %d Hz", hz);
}

// Reapply the level saved before the last reboot. Called once from the UI loop
// after the board has run stably for a few seconds — NOT during early boot — so
// that if the light's current ever resets the board, it is not re-applied on a
// fast reboot and cannot form a reboot loop.
void bluetti_light_restore(void) {
  nvs_handle_t h;
  int32_t v = 0;
  if (nvs_open("blight", NVS_READONLY, &h) == ESP_OK) {
    nvs_get_i32(h, "lvl", &v);
    nvs_close(h);
  }
  if (v < 0) v = 0;
  if (v > 10) v = 10;
  s_saved = (int)v;             // already in NVS: keep save_level() from rewriting it
  if (v > 0) bluetti_light_set((int)v);  // soft-start ramps it back up
  s_known = true;
}
