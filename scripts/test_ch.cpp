#include "ch_pick.h"
#include "look_ch.h"
#include <cstdio>
static int bad = 0;
#define T(x) do { if (!(x)) { printf("FAIL %s\n", #x); bad++; } } while (0)
int main() {
  T(ch_pick(nullptr, 0, 0, 0) == 6);           // nothing heard: as before
  T(ch_pick(nullptr, 0, 11, 0) == 11);         // and no needless move
  ChSeen a[] = {{6, -40}, {6, -60}, {1, -80}, {11, -50}};
  T(ch_pick(a, 4, 0, 0) == 1);
  T(ch_pick(a, 4, 6, 50) == 1);
  ChSeen b[] = {{1, -50}, {6, -55}, {11, -52}};
  T(ch_pick(b, 3, 0, 0) == 6);
  T(ch_pick(b, 3, 1, 50) == 1);                // only a little better: stays
  ChSeen c[] = {{3, -40}, {4, -45}, {8, -90}}; // in between: both sides suffer
  T(ch_pick(c, 3, 0, 0) == 11);
  ChSeen d[] = {{36, -30}, {0, -30}, {13, -100}};
  T(ch_load(d, 3, 11) == 0);                   // other band, nonsense, too weak
  T(ch_pick(b, 3, 13, 0) != 0);
  auto bits = [](const uint8_t *m, int n) { int s = 0; for (int i = 0; i < n * 8; i++) s += m[i / 8] >> (i % 8) & 1; return s; };
  uint8_t m[10], l[5];
  ch_bt_map(0, m); ch_le_map(0, l);
  T(bits(m, 10) == 79 && !(m[9] & 0x80)); T(bits(l, 5) == 37 && !(l[4] & 0xE0));
  for (int w = 1; w <= 13; w++) { ch_bt_map(w, m); ch_le_map(w, l); T(bits(m, 10) >= 58 && bits(m, 10) < 79); T(bits(l, 5) >= 26 && bits(l, 5) < 37); T(!(m[9] & 0x80) && !(l[4] & 0xE0)); }
  ch_bt_map(6, m);  // 2437 MHz: 2427..2447 = channels 25..45
  T(m[24 / 8] >> (24 % 8) & 1); T(!(m[25 / 8] >> (25 % 8) & 1)); T(!(m[45 / 8] >> (45 % 8) & 1)); T(m[46 / 8] >> (46 % 8) & 1);
  for (int known = 0; known <= 13; known++) {  // every channel comes, the known one every other time, never "all"
    int seen[14] = {0}, k = 0;
    for (int t = 0; t < 240; t++) { const int c = look_turn((uint8_t)t, (uint8_t)known); T(c >= 1 && c <= 13); if (c >= 1 && c <= 13) seen[c]++; k += c == known; }
    for (int c = 1; c <= 13; c++) T(seen[c] > 0);
    if (known) T(k >= 120);
  }
  puts(bad ? "FAILED" : "all OK");
  return bad;
}
