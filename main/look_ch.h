// Which single channel to look on in turn t (plain code, scripts/test_ch.cpp): every
// other time the known one (or 1, 6, 11 if none is known), in between all the others.
#pragma once
#include <cstdint>
static inline uint8_t look_turn(uint8_t t, uint8_t known) {
  static const uint8_t A[3] = {1, 6, 11}, B[10] = {2, 3, 4, 5, 7, 8, 9, 10, 12, 13};
  if (!known) return t % 2 ? B[t / 2 % 10] : A[t / 2 % 3];
  if (t % 2 == 0) return known;
  const uint8_t u = t / 2;  // the others: 1, 6, 11 come first and most often, routers are there
  const uint8_t c = u % 4 == 3 ? B[u / 4 % 10] : A[u % 4 % 3];
  return c;
}
