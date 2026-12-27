// Host test for the microWakeWord detection gate.
//   g++ -std=c++17 -I main scripts/test_mww.cpp -o t && ./t
#include "mww_logic.h"
#include <cstdio>
static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } } while (0)

// feed `k` inferences at probability `p` from time `t0` (30 ms apart); return hits.
static int feed(MwwGate &g, int p, int k, int64_t &t) {
  int hits = 0;
  for (int i = 0; i < k; i++) { if (g.step(p, t)) hits++; t += 30; }
  return hits;
}

int main() {
  // 1) a sustained high run fires exactly once (not every frame)
  { MwwGate g; int64_t t = 0; int h = feed(g, 980, 20, t);
    CHECK(h == 1, "sustained high -> exactly one hit"); }

  // 2) low probability never fires
  { MwwGate g; int64_t t = 0; int h = feed(g, 100, 50, t);
    CHECK(h == 0, "low -> no hit"); }

  // 3) a single one-frame spike in a quiet stream does not fire (window averages it down)
  { MwwGate g; int64_t t = 0; int h = 0;
    for (int i = 0; i < 30; i++) { int p = (i == 10) ? 1000 : 50; if (g.step(p, t)) h++; t += 30; }
    CHECK(h == 0, "one spike -> no hit"); }

  // 4) two separate words (high, gap, high) fire twice thanks to the refractory expiring
  { MwwGate g; int64_t t = 0; int h = 0;
    h += feed(g, 980, 8, t);     // word 1
    h += feed(g, 50, 60, t);     // ~1.8 s of quiet (> refractory)
    h += feed(g, 980, 8, t);     // word 2
    CHECK(h == 2, "two words -> two hits"); }

  // 5) the refractory blocks a second hit right after the first
  { MwwGate g; int64_t t = 0; int h = 0;
    h += feed(g, 980, 8, t);     // fires
    h += feed(g, 980, 8, t);     // still inside 1200 ms refractory from the first -> no 2nd
    CHECK(h == 1, "refractory blocks an immediate re-fire"); }

  // 6) a cutoff just not reached does not fire; raising cut makes a borderline run quiet
  { MwwGate g; g.cut = 950; int64_t t = 0; int h = feed(g, 900, 20, t);
    CHECK(h == 0, "below cutoff -> no hit"); }

  // 7) score tracks the window average
  { MwwGate g; int64_t t = 0; feed(g, 600, 10, t);
    CHECK(g.score() == 600, "score == window average"); }

  // 8) clean() resets so a half-filled high window does not carry over into a hit
  { MwwGate g; int64_t t = 0; g.step(980, t); t += 30; g.step(980, t); t += 30;
    g.clean(); int h = feed(g, 50, 10, t);
    CHECK(h == 0 && g.score() == 50, "clean resets the window"); }

  if (fails == 0) printf("all mww_logic tests passed\n");
  return fails ? 1 : 0;
}
