// External light PWM — see bluetti_light.h.
#include "bluetti_light.h"

#include <cmath>

#include "driver/ledc.h"
#include "esp_log.h"

static const char *T = "bluetti_light";

// Tab5 Grove Port.A: GND / 5V(EXT_5V) / G53 / G54. Measured on this board the
// MOSFET SIG wire lands on G54 (the Grove colour/GPIO order is swapped vs the
// docs, same surprise as the CoreS3 board), so drive G54.
#define LIGHT_GPIO 54
#define LIGHT_MODE LEDC_LOW_SPEED_MODE
#define LIGHT_TIMER LEDC_TIMER_2    // avoid the display backlight's LEDC timer/ch
#define LIGHT_CH LEDC_CHANNEL_2
#define LIGHT_FREQ 1000
#define LIGHT_RES LEDC_TIMER_8_BIT  // 0..255

static int s_level = 0;

// gamma ~2 with a small floor so level 1 is visible (matches the CoreS3 light)
static uint32_t duty_for(int level) {
  if (level <= 0) return 0;
  // Level 10 = truly 100% on (duty 2^8): the output stays high with no 1 kHz
  // switching at all. 255 would still leave a tiny off pulse every cycle.
  if (level >= 10) return 256;
  float g = (float)level / 10.0f;
  g = g * g;
  uint32_t d = (uint32_t)(6.0f + (255.0f - 6.0f) * g + 0.5f);
  return d;
}

void bluetti_light_begin(void) {
  ledc_timer_config_t t = {};
  t.speed_mode = LIGHT_MODE;
  t.duty_resolution = LIGHT_RES;
  t.timer_num = LIGHT_TIMER;
  t.freq_hz = LIGHT_FREQ;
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

  bluetti_light_set(0);
  ESP_LOGI(T, "external light PWM ready on G%d", LIGHT_GPIO);
}

void bluetti_light_set(int level) {
  if (level < 0) level = 0;
  if (level > 10) level = 10;
  s_level = level;
  ledc_set_duty(LIGHT_MODE, LIGHT_CH, duty_for(level));
  ledc_update_duty(LIGHT_MODE, LIGHT_CH);
}

int bluetti_light_get(void) { return s_level; }
