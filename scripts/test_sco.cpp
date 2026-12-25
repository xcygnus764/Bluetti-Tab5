// g++ -std=c++17 -I main scripts/test_sco.cpp -o t && ./t
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "bt_sco.h"
#define CK(x) do { if (!(x)) { printf("NG %d: %s\n", __LINE__, #x); bad++; } } while (0)
int main() {
  int bad = 0; ScoTalk a, b; uint8_t v[1000]; for (int k = 0; k < 1000; k++) v[k] = k;
  a.begin(0x00C, v, 1000, 100); b.begin(0x00C, v, 0, 0);
  std::vector<uint8_t> s; for (int k = 0; k < 100; k++) { uint8_t t[510]; a.fill(t, 510); s.insert(s.end(), t, t + 510); }
  CK(a.outN == 1000 && a.said()); std::vector<int16_t> pcm;
  for (size_t k = 0; k < s.size(); k += 51) { CK(s[k] == 0x0C && s[k + 1] == 0 && s[k + 2] == 48); for (int i = 0; i < 24; i++) pcm.push_back((int16_t)(s[k + 3 + i * 2] | s[k + 4 + i * 2] << 8)); }
  for (int k = 0; k < (int)pcm.size(); k++) { int16_t w = k >= 800 && k < 1800 ? ulaw16(v[k - 800]) : 0; if (pcm[k] != w) { CK(false); break; } }
  for (size_t k = 0; k < s.size(); k += 17) b.take(&s[k], 17);
  CK(b.inN == 1000 && b.bad == 0 && b.peak == 32124 && b.loud > 30);
  b.begin(0x00C, v, 0, 0); for (size_t k = 0; k < s.size(); k += 17) if (k / 17 % 50 != 7) b.take(&s[k], 17);  // lost pieces: finds back
  CK(b.inN > 850 && b.inN <= 1000);
  srand(1); for (int k = 0; k < 300000; k++) { uint8_t t[17]; for (auto &x : t) x = rand(); if (k % 3 == 0) { t[0] = 0x0C; t[1] = 0; } b.take(t, rand() % 18); }
  puts(bad ? "FAILED" : "sco all OK"); return bad != 0;
}
