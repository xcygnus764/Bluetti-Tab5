// What the Tab5 tells the light, and the way to a brightness. No hardware: scripts/test_light.cpp
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
struct LampSet { int level, hz; };
// "L <level 0-10> <PWM Hz>\n"; anything else is not one
static inline bool l_parse(const char *b, int n, LampSet *o) {
  if (n < 6 || n > 20 || b[0] != 'L' || b[1] != ' ' || b[n - 1] != '\n') return false;
  char t[24];
  memcpy(t, b, n);
  t[n] = 0;
  int l = -1, hz = 0, used = 0;
  if (sscanf(t, "L %d %d%n", &l, &hz, &used) != 2 || t[used] != '\n' || l < 0 || l > 10 || hz < 100 || hz > 40000) return false;
  o->level = l;
  o->hz = hz;
  return true;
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
// the same curve as on the Tab5 (main/bluetti_light.cpp): 0..256 of 256
static inline uint32_t l_duty(int level) {
  if (level <= 0) return 0;
  if (level >= 10) return 256;
  const float g = level / 10.0f;
  return (uint32_t)(6.0f + 249.0f * g * g + 0.5f);
}
// Which brightness counts. The Tab5's while linked; a press here at once, and until the Tab5
// has taken it over an older number from there does not turn it back.
struct Lamp {
  int level = 0, last = 5;   // now; the last one that was not off
  int mine = -1;             // pressed here, the Tab5 does not know yet
  uint32_t mineAt = 0;
  bool held = false;         // started after a voltage drop: stays off until somebody asks for light
  int heldFrom = -1;
  void set(int l) { level = l; if (l > 0) last = l; }
  void press(int l, uint32_t now) { held = false; set(l); mine = l; mineAt = now; }
  void tab(int l, uint32_t now) {
    if (mine >= 0) {
      if (l != mine && now - mineAt < 5000) return;
      mine = -1;
    }
    if (held) {  // the level that pulled it down is not taken again by itself
      if (heldFrom < 0) heldFrom = l;
      if (l == heldFrom && l > 0) return;
      held = false;
    }
    set(l);
  }
  bool toSend() const { return mine >= 0; }
};
