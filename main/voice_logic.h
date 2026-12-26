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
  // looked for on and on (15 s, 5 s pause), after 12 hours once a minute. It was every 3 minutes after half an hour:
  // back at the car after 3 hours, CarPlay had the iPhone long before (nonchan 2026-12-26).
  void away(int64_t ms) {
    calls = 0;
    if (!awayAt) awayAt = ms;
    rest = ms + (ms - awayAt > 43200000LL ? 60000 : ms < rushTo ? 300 : 5000);
  }
  // A loud sound at the parked car (a door): its owner is back, no pause for 3 minutes.
  void bang(int64_t ms) { if (awayAt) { awayAt = ms; rest = 0; rushTo = ms + 180000; } }
  int64_t rushTo = 0;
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
// After "sharing off" was asked at home: is it off? Not hearing the phone's Wi-Fi proves nothing
// (it sleeps when nobody uses it), hearing it proves "on". The other witness is the net over
// Bluetooth: with the sharing on the iPhone gives an address, off it closes every try. That counts
// as "off" only when this very pairing got an address before, or it might refuse for other reasons.
struct OffCheck {
  enum Act { NONE, SIRI, LOOK, PROBE };
  enum Verdict { V_NONE, V_OFF, V_ON, V_ON_AGAIN, V_UNKNOWN, V_NOT_ASKED };  // ..._AGAIN: still on, asked once more
  enum St { IDLE, PRE, ASK, ASKING, WAIT, LOOKING, PROBING };
  enum Pr { P_RUN, P_NET, P_CLOSED, P_OTHER };  // the try over Bluetooth
  static const int REPEATS = 3;
  St st = IDLE;
  int64_t t0 = 0;
  int asked = 0, looks = 0;
  bool heard = false;      // which witness said "on"
  int siriRes = 0;
  Pr pr = P_RUN;
  bool active() const { return st != IDLE; }
  void go(St s, int64_t ms) { st = s; t0 = ms; }
  void start(int64_t ms, bool known) { if (st != IDLE) return; asked = 0; go(known ? ASK : PRE, ms); looks = 0; begun = false; }
  // siri: -1 busy, else its last result (3 asked, 4 not, 5 not near, 6 in a call); look: -1 running;
  // known: this pairing has got an address before (set by the owner when a try says P_NET)
  Verdict step(int64_t ms, bool home, int siri, int look, bool heardNow, Pr p, bool known, Act &act) {
    act = NONE;
    if (st == IDLE) return V_NONE;
    if (!home) { const bool a = asked > 0; go(IDLE, ms); pr = P_RUN; return a ? V_UNKNOWN : V_NOT_ASKED; }
    switch (st) {
      case PRE:  // the sharing should be on now: can this pairing get an address at all?
        if (!begun) { if (siri == -1) break; begun = true; act = PROBE; t0 = ms; break; }
        if (p != P_RUN || ms - t0 > 60000) go(ASK, ms);
        break;
      case ASK:
        if (siri == -1 || (asked && ms - t0 < 5000)) break;
        asked++;
        act = SIRI;
        go(ASKING, ms);
        break;
      case ASKING:
        if (siri == -1 || ms - t0 < 1500) break;
        siriRes = siri;
        if (siri == 5 || siri == 6) {
          if (asked > 1) { go(IDLE, ms); pr = P_OTHER; return V_UNKNOWN; }
          go(IDLE, ms);
          return V_NOT_ASKED;
        }
        looks = 0;
        go(WAIT, ms);
        break;
      case WAIT:
        if (ms - t0 < 3000) break;
        looks++;
        act = LOOK;
        go(LOOKING, ms);
        break;
      case LOOKING:
        if (heardNow || look == 1) return on(ms, true);
        if (look == -1 && ms - t0 < 13000) break;
        if (looks < 3) { go(WAIT, ms); break; }
        act = PROBE;
        go(PROBING, ms);
        break;
      case PROBING:
        if (heardNow) return on(ms, true);
        if (ms - t0 < 1500 || (p == P_RUN && ms - t0 < 60000)) break;
        pr = p;
        if (p == P_NET) return on(ms, false);
        go(IDLE, ms);
        return p == P_CLOSED && known ? V_OFF : V_UNKNOWN;
      default: break;
    }
    return V_NONE;
  }
 private:
  bool begun = false;
  Verdict on(int64_t ms, bool h) {
    heard = h;
    if (asked > REPEATS) { go(IDLE, ms); return V_ON; }
    go(ASK, ms);
    return V_ON_AGAIN;
  }
};
