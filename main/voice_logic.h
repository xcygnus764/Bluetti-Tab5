// When the Tab5 plays the owner's recorded words to the iPhone by itself ("Hey Siri,
// Personal Hotspot on"). Pure logic, run on a PC by scripts/test_voice.cpp.
//   the phone's Wi-Fi is wanted and not there for 45 s -> call; again after 3 and 10 min;
//   then no more until some Wi-Fi was joined or the phone has just linked over Bluetooth.
//   Never in the quiet hours, nor while the clock is not set.
#pragma once
#include <stdint.h>
// 8-bit mu-law to 16 bit
static inline int16_t ulaw16(uint8_t u) {
  u = ~u;
  const int v = (((u & 15) << 3) + 132) << (u >> 4 & 7);
  return (int16_t)(u & 0x80 ? 132 - v : v - 132);
}
struct VoiceLogic {
  int64_t since = -1, last = 0, rest = 0, awayAt = 0;
  int calls = 0;
  static bool quiet(int hour, int from, int to) {  // from == to: no quiet hours
    if (from == to) return false;
    if (hour < 0) return true;
    return from < to ? hour >= from && hour < to : hour >= from || hour < to;
  }
  // The phone was not reached: it is not here. That was no call, and it may come any time:
  // looked for once a minute, after half an hour every 3 minutes.
  void away(int64_t ms) {
    calls = 0;
    if (!awayAt) awayAt = ms;
    rest = ms + (ms - awayAt > 1800000 ? 180000 : 60000);
  }
  void here() { awayAt = 0; }
  int wait = 45000;
  bool on = false;  // silent (hands-free): goes on, after 1 and 3 min, then every 10, after an hour every 30 min
  bool step(int64_t ms, bool want, bool online, bool phoneNow, bool isQuiet) {
    if (online || phoneNow) calls = 0;
    if (!want) { since = -1; return false; }
    if (since < 0) since = ms;
    static const int64_t REST[3] = {0, 180000, 600000};
    if ((calls >= 3 && !on) || isQuiet || ms - since < wait || ms < rest) return false;
    if (calls && ms - last < (!on ? REST[calls] : calls == 1 ? 60000 : calls == 2 ? 180000 : calls < 9 ? 600000 : 1800000)) return false;
    calls++;
    last = ms;
    return true;
  }
};
// Sharing off again at home: the phone's Wi-Fi was used (or Siri switched it on), and now the
// home Wi-Fi has held for a minute. Once; again only when that did not work.
struct OffLogic {
  bool due = false;  // the sharing may be on (kept over a restart by the owner)
  int64_t homeAt = -1, rest = 0;
  int tries = 0, misses = 0;
  void used() { due = true; tries = misses = 0; rest = 0; homeAt = -1; }
  void done() { due = false; }
  void away(int64_t ms) { if (tries) tries--; misses++; rest = ms + (misses > 10 ? 600000 : 120000); }
  bool step(int64_t ms, bool onHome, bool enabled) {
    if (!onHome) { homeAt = -1; return false; }
    if (homeAt < 0) homeAt = ms;
    if (!enabled || !due || tries >= 3 || ms < rest || ms - homeAt < 60000) return false;
    tries++;
    rest = ms + 120000;
    return true;
  }
};
