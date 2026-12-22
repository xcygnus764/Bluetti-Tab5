#include "esp_attr.h"
#include "bluetti_trend.h"

#include <stdint.h>
#include "esp_timer.h"

// one point every ~15 s -> BT_TREND_CAP points cover ~30 min
static const int64_t MIN_INTERVAL_US = 15LL * 1000 * 1000;

struct Pt {
  int16_t soc, inW, outW;
};
EXT_RAM_BSS_ATTR static Pt s_buf[BT_TREND_UNITS][BT_TREND_CAP];
static int s_head[BT_TREND_UNITS];
static int s_cnt[BT_TREND_UNITS];
static int64_t s_last[BT_TREND_UNITS];
static int s_pkIn[BT_TREND_UNITS], s_pkOut[BT_TREND_UNITS], s_mnSoc[BT_TREND_UNITS];
static bool s_init;

static void ensure_init(void) {
  if (s_init) return;
  for (int i = 0; i < BT_TREND_UNITS; i++) {
    s_head[i] = s_cnt[i] = 0;
    s_last[i] = 0;
    s_pkIn[i] = s_pkOut[i] = 0;
    s_mnSoc[i] = 101;
  }
  s_init = true;
}

void bluetti_trend_sample(int u, int soc, int inW, int outW) {
  if (u < 0 || u >= BT_TREND_UNITS) return;
  ensure_init();
  int64_t now = esp_timer_get_time();
  if (s_last[u] != 0 && now - s_last[u] < MIN_INTERVAL_US) return;
  s_last[u] = now;

  Pt &p = s_buf[u][s_head[u]];
  p.soc = (int16_t)soc;
  p.inW = (int16_t)inW;
  p.outW = (int16_t)outW;
  s_head[u] = (s_head[u] + 1) % BT_TREND_CAP;
  if (s_cnt[u] < BT_TREND_CAP) s_cnt[u]++;

  if (inW > s_pkIn[u]) s_pkIn[u] = inW;
  if (outW > s_pkOut[u]) s_pkOut[u] = outW;
  if (soc >= 0 && soc < s_mnSoc[u]) s_mnSoc[u] = soc;
}

int bluetti_trend_count(int u) {
  if (u < 0 || u >= BT_TREND_UNITS) return 0;
  ensure_init();
  return s_cnt[u];
}

int bluetti_trend_get(int u, int *soc, int *inW, int *outW) {
  if (u < 0 || u >= BT_TREND_UNITS) return 0;
  ensure_init();
  int n = s_cnt[u];
  int start = (s_head[u] - n + BT_TREND_CAP) % BT_TREND_CAP;
  for (int i = 0; i < n; i++) {
    const Pt &p = s_buf[u][(start + i) % BT_TREND_CAP];
    if (soc) soc[i] = p.soc;
    if (inW) inW[i] = p.inW;
    if (outW) outW[i] = p.outW;
  }
  return n;
}

void bluetti_trend_peaks(int u, int *pi, int *po, int *ms) {
  if (u < 0 || u >= BT_TREND_UNITS) {
    if (pi) *pi = 0;
    if (po) *po = 0;
    if (ms) *ms = 0;
    return;
  }
  ensure_init();
  if (pi) *pi = s_pkIn[u];
  if (po) *po = s_pkOut[u];
  if (ms) *ms = (s_mnSoc[u] <= 100) ? s_mnSoc[u] : 0;
}
