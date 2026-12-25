// The Tab5's answer read into a table, and what deserves a sound. No hardware: scripts/test_stick.cpp
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
struct RUnit { int code; char label[10]; int soc; bool on; int in, out, ac, dc; char model[20]; };
#define R_MAX 40
struct RState { int tab, hour, hot, siri, siriSt, light, n; RUnit u[R_MAX]; };
static inline bool r_parse(const char *b, RState *s) {
  RState &r = *s;
  if (sscanf(b, "T %d %d %d %d %d %d", &r.tab, &r.hour, &r.hot, &r.siri, &r.siriSt, &r.light) != 6) return false;
  r.n = 0;
  for (const char *p = strchr(b, '\n'); p && r.n < R_MAX; p = strchr(p, '\n')) {
    p++;
    RUnit u;
    memset(&u, 0, sizeof(u));
    int on = 0;
    if (sscanf(p, "U %d %9s %d %d %d %d %d %d %19[^\n]", &u.code, u.label, &u.soc, &on, &u.in, &u.out, &u.ac, &u.dc, u.model) != 9) continue;
    u.on = on != 0;
    r.u[r.n++] = u;
  }
  return true;
}
// ---- alerts: 20 %, 10 %, full, a unit gone for a minute ----
struct RAlert { int kind; char text[32]; };  // kind 0 none, 1 low, 2 full, 3 gone
struct RWatch {
  struct W { int code, soc; bool was, told; uint32_t gone; char label[10]; } w[R_MAX];
  int n = 0;
  RAlert step(const RState &s, uint32_t now) {
    RAlert a = {0, ""};
    for (int i = 0; i < s.n; i++) {
      const RUnit &u = s.u[i];
      int k = 0;
      while (k < n && w[k].code != u.code) k++;
      if (k == n) {
        if (n >= R_MAX) continue;
        n++;
        memset(&w[k], 0, sizeof(W));
        w[k].code = u.code;
        w[k].soc = u.on ? u.soc : -1;
        w[k].was = u.on;
      }
      snprintf(w[k].label, sizeof(w[k].label), "%s", u.label);
      if (!u.on) continue;
      const int p = w[k].soc, c = u.soc;
      w[k].was = true;
      w[k].told = false;
      w[k].gone = 0;
      if (c >= 0) {
        if (p >= 0 && !a.kind) {
          if ((p > 10 && c <= 10) || (p > 20 && c <= 20)) { a.kind = 1; snprintf(a.text, sizeof(a.text), "%s  %d%%", u.label, c); }
          else if (p < 100 && c == 100) { a.kind = 2; snprintf(a.text, sizeof(a.text), "%s", u.label); }
          if (a.kind) { w[k].soc = c; continue; }
        }
        // small steps back and forth around a limit do not sound again
        if (p < 0 || c < p || c >= p + 2 || c == 100) w[k].soc = c;
      }
    }
    for (int k = 0; k < n && !a.kind; k++) {
      bool on = false;
      for (int i = 0; i < s.n; i++) if (s.u[i].code == w[k].code && s.u[i].on) on = true;
      if (on || !w[k].was || w[k].told) continue;
      if (!w[k].gone) w[k].gone = now ? now : 1;
      else if (now - w[k].gone >= 60000) { w[k].told = true; a.kind = 3; snprintf(a.text, sizeof(a.text), "%s", w[k].label); }
    }
    return a;
  }
};
static inline bool r_night(int hour) { return hour >= 22 || (hour >= 0 && hour < 7); }
// the external light's PWM, as on the Tab5 (bluetti_light.cpp): 0..256 of 256
static inline uint32_t r_duty(int level) {
  if (level <= 0) return 0;
  if (level >= 10) return 256;
  const float g = level / 10.0f;
  return (uint32_t)(6.0f + 249.0f * g * g + 0.5f);
}
// The shared key as the Tab5 signs with it: the 16 bytes, not their 32 letters. false: no key
static inline bool l_key(const char *hex, uint8_t k[16]) {
  if (strlen(hex) != 32) return false;
  for (int i = 0; i < 16; i++) {
    unsigned v;
    if (sscanf(hex + i * 2, "%2x", &v) != 1) return false;
    k[i] = (uint8_t)v;
  }
  return true;
}
