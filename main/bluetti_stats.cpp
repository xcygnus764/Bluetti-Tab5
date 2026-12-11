// Energy statistics — see bluetti_stats.h.
#include "bluetti_stats.h"

#include <cstring>
#include <ctime>

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *T = "bluetti_stats";

static bluetti_stats_t s;
static int64_t s_last_us = 0;   // last sample (monotonic)
static int64_t s_save_us = 0;   // last NVS save
static int s_lastDay = -1, s_lastMon = -1, s_lastYear = -1;

static void cur_date(int *y, int *m, int *d) {
  time_t t = time(nullptr);
  struct tm tmv;
  localtime_r(&t, &tmv);
  *y = tmv.tm_year + 1900;
  *m = tmv.tm_mon + 1;
  *d = tmv.tm_mday;
}

static void load(void) {
  nvs_handle_t h;
  if (nvs_open("bstats", NVS_READONLY, &h) != ESP_OK) return;
  size_t sz = sizeof(s);
  nvs_get_blob(h, "e", &s, &sz);
  int32_t v;
  if (nvs_get_i32(h, "d", &v) == ESP_OK) s_lastDay = v;
  if (nvs_get_i32(h, "m", &v) == ESP_OK) s_lastMon = v;
  if (nvs_get_i32(h, "y", &v) == ESP_OK) s_lastYear = v;
  nvs_close(h);
}

static void save(void) {
  nvs_handle_t h;
  if (nvs_open("bstats", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_blob(h, "e", &s, sizeof(s));
  nvs_set_i32(h, "d", s_lastDay);
  nvs_set_i32(h, "m", s_lastMon);
  nvs_set_i32(h, "y", s_lastYear);
  nvs_commit(h);
  nvs_close(h);
}

void bluetti_stats_begin(void) {
  esp_err_t e = nvs_flash_init();
  if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    nvs_flash_init();
  }
  memset(&s, 0, sizeof(s));
  load();
  s_last_us = esp_timer_get_time();
  if (s_lastDay < 0) cur_date(&s_lastYear, &s_lastMon, &s_lastDay);
  ESP_LOGI(T, "stats ready: today in/out=%.0f/%.0f Wh", s.todayIn, s.todayOut);
}

void bluetti_stats_sample(int inW, int outW) {
  int64_t now = esp_timer_get_time();
  double dt_h = (double)(now - s_last_us) / 3600.0e6;  // hours
  s_last_us = now;
  if (dt_h <= 0.0 || dt_h > 1.0) return;  // ignore gaps (reboot/sleep/disconnect)

  int y, m, d;
  cur_date(&y, &m, &d);
  if (d != s_lastDay) { s.todayIn = s.todayOut = 0; s_lastDay = d; }
  if (m != s_lastMon) { s.monthIn = s.monthOut = 0; s_lastMon = m; }
  if (y != s_lastYear) { s.yearIn = s.yearOut = 0; s_lastYear = y; }

  float ein = (float)(inW * dt_h);
  float eout = (float)(outW * dt_h);
  s.todayIn += ein;   s.todayOut += eout;
  s.monthIn += ein;   s.monthOut += eout;
  s.yearIn += ein;    s.yearOut += eout;

  if (now - s_save_us > 60.0e6) {  // persist once a minute
    s_save_us = now;
    save();
  }
}

void bluetti_stats_get(bluetti_stats_t *out) { *out = s; }

void bluetti_stats_reset(void) {
  memset(&s, 0, sizeof(s));
  save();
}
