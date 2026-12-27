// microWakeWord detection decision - pure logic, run on a PC by scripts/test_mww.cpp.
// The model gives a probability every ~30 ms that the word was just said. One word
// should be one hit, so we average a short sliding window (noise/one-frame spikes
// average out) and fire when it crosses the cutoff, then stay quiet for a moment.
#pragma once
#include <stdint.h>
struct MwwGate {
  static const int WIN = 5;      // inferences averaged (~150 ms at 30 ms each)
  int ring[WIN] = {0};           // recent probabilities, 0..1000 (permille)
  int at = 0, n = 0;
  int avg = 0;                   // last window average (permille): the score to show
  int cut = 900;                 // fire when the window average is at/above this (permille)
  int64_t muteTill = 0;          // refractory: no hit before this time
  int64_t refractory = 1200;     // ms kept quiet after a hit, so the word's tail is not a 2nd hit

  // prob: the model output for this inference, 0..1000 permille. ms: a monotonic clock.
  // Returns true exactly once per crossing (a fresh detection).
  bool step(int prob, int64_t ms) {
    if (prob < 0) prob = 0;
    else if (prob > 1000) prob = 1000;
    ring[at] = prob;
    at = (at + 1) % WIN;
    if (n < WIN) n++;
    int s = 0;
    for (int i = 0; i < n; i++) s += ring[i];
    avg = s / n;
    if (ms < muteTill) return false;        // still resting from the last hit
    if (n >= WIN && avg >= cut) {            // a full window, averaging high: a word
      muteTill = ms + refractory;
      for (int i = 0; i < WIN; i++) ring[i] = 0;  // forget it, so the tail does not re-fire
      n = 0;
      return true;
    }
    return false;
  }
  void clean() { for (int i = 0; i < WIN; i++) ring[i] = 0; n = at = 0; avg = 0; muteTill = 0; }
  int score() const { return avg; }          // 0..1000, the best the window currently sits at
};
