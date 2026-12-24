// Which of the three channels that do not overlap (1, 6, 11) has the least
// around it. Plain code, tested on the PC by scripts/test_ch.cpp.
#pragma once
#include <cstdint>
#include <cstring>
struct ChSeen { int ch, rssi; };
// how much is going on near channel c: every network counts by its strength,
// less the further away its channel is (5 apart: not at all)
static inline int ch_load(const ChSeen *a, int n, int c) {
  static const int W[5] = {100, 90, 70, 40, 15};
  int s = 0;
  for (int i = 0; i < n; i++) {
    const int d = a[i].ch > c ? a[i].ch - c : c - a[i].ch, p = a[i].rssi + 95;
    if (a[i].ch >= 1 && a[i].ch <= 14 && d < 5 && p > 0) s += p * W[d] / 100;
  }
  return s;
}
// `now` stays unless another one is better by the share `need` (percent)
static inline int ch_pick(const ChSeen *a, int n, int now, int need) {
  static const int C[3] = {6, 1, 11};
  int best = 6;
  for (int c : C) if (ch_load(a, n, c) < ch_load(a, n, best)) best = c;
  if (now < 1 || now > 13) return best;
  const int old = ch_load(a, n, now);
  return ch_load(a, n, best) * 100 < old * (100 - need) ? best : now;
}
// Bluetooth beside a Wi-Fi channel (0 = none): the maps that tell the dongle which
// of its channels to use. The Wi-Fi takes its middle +-10 MHz.
static inline bool ch_clear(int mhz, int wifi) {
  const int m = 2407 + 5 * wifi;
  return wifi < 1 || wifi > 13 || mhz < m - 10 || mhz > m + 10;
}
static inline void ch_bt_map(int wifi, uint8_t out[10]) {  // classic: 79 channels from 2402 MHz
  memset(out, 0, 10);
  for (int k = 0; k < 79; k++) if (ch_clear(2402 + k, wifi)) out[k / 8] |= 1 << (k % 8);
}
static inline void ch_le_map(int wifi, uint8_t out[5]) {  // BLE: 37 data channels, 2 MHz apart, a gap at 2426
  memset(out, 0, 5);
  for (int k = 0; k < 37; k++) if (ch_clear(k < 11 ? 2404 + 2 * k : 2428 + 2 * (k - 11), wifi)) out[k / 8] |= 1 << (k % 8);
}
