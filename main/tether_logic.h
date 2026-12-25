// When to ask the iPhone for its Personal Hotspot. Pure logic (no ESP-IDF), so
// it can be run on a PC (scripts/test_tether.cpp).
//
//   on the net            -> nothing to do, no adverts
//   off for 15 s          -> look for the home network (twice), then the hotspot
//   home in range         -> join it (60 s); only if that fails go on
//   hotspot in range      -> join it, no signal needed
//   neither               -> advertise: the iPhone links by itself, its Shortcut
//                            switches the hotspot on, the Tab5 joins it
// While it waits for the iPhone it looks for both networks again every minute.
#pragma once
#include <stdint.h>

struct TetherIn {
  int64_t ms;
  bool on;        // switched on, iPhone paired, hotspot network known
  bool paused;    // the Wi-Fi screen is open, an update runs
  bool haveHome;  // the other saved network
  bool online;
  bool linked;    // the paired iPhone is linked (encrypted)
  int scan;       // last look: -1 still running, 0 not there, 1 there
  bool nearHome = false;  // was on the hotspot and heard the home network in the last minutes
  bool homeTrying = false;  // the home network is being joined right now
  bool quick = false;  // hotspot mode: look at once, only join what was seen
  bool phoneNow = false;  // the phone just linked over Bluetooth: its Wi-Fi is on or coming, look for it first
  bool bt = false;        // that link is up: mostly look for the phone, home every 4th time
  int relook = 60000;  // while nothing is there: look again after this time
  int homeEvery = 4;      // with the Bluetooth link up: home is looked for every so many times
  bool hsNow = false;     // the phone's hotspot is being switched on: only that one is looked for
  bool noHs = false;      // the net goes over Bluetooth: leave the phone's Wi-Fi alone, look for home only
};
enum TetherAct { TA_NONE = 0, TA_LOOK_HOME, TA_LOOK_HS, TA_JOIN_HOME, TA_JOIN_HS, TA_RELEASE };
struct TetherOut {
  TetherAct act;
  bool adv;   // level: should be advertising
  bool drop;  // let the iPhone's link go
  bool quick = false;  // that look: only the channel the network was last on (0.3 s, all of them take 6)
};
enum TetherSt { TS_OFF = 0, TS_ONLINE, TS_WAIT, TS_LOOK_HOME, TS_LOOK_HS, TS_TRY_HOME, TS_TRY_HS, TS_CALL, TS_LINKED };

struct TetherLogic {
  TetherSt st = TS_OFF;
  int64_t offAt = 0;  // when the net went away
  int64_t t0 = 0, callAt = 0, homeBad = 0, linkAt = 0;
  int looks = 0, fails = 0, btLooks = 0;
  // First a short round over both networks on their last channels, then the long one over all
  // channels; later rounds are short, every third one long as well.
  bool brief = false;
  int rounds = 0;
  bool joinSent = false;

  void go(TetherSt s, int64_t now) { st = s; t0 = now; }
  TetherAct look(int64_t now, bool home, bool noHs) {
    looks = 0;
    if (home && now >= homeBad) { go(TS_LOOK_HOME, now); return TA_LOOK_HOME; }
    if (noHs) { go(TS_CALL, now); return TA_NONE; }
    go(TS_LOOK_HS, now);
    return TA_LOOK_HS;
  }
  TetherOut step(const TetherIn &i) {
    TetherOut o = decide(i);
    o.quick = brief && (o.act == TA_LOOK_HOME || o.act == TA_LOOK_HS);
    return o;
  }
  TetherOut decide(const TetherIn &i) {
    TetherOut o = {TA_NONE, false, false};
    if (!i.on || i.paused) {
      if (st != TS_OFF) {
        o.act = TA_RELEASE;
        o.drop = i.linked;
        go(TS_OFF, i.ms);
      }
      return o;
    }
    if (i.online) {
      if (st != TS_ONLINE) {
        if (st != TS_OFF) o.act = TA_RELEASE;
        go(TS_ONLINE, i.ms);
        fails = 0;
        callAt = homeBad = 0;
      }
      if (i.linked && i.ms - t0 > 8000) o.drop = true;
      return o;
    }
    // the iPhone linked while we were looking: that was the signal
    if (i.linked && st >= TS_LOOK_HOME && st != TS_LINKED && st != TS_TRY_HOME && st != TS_TRY_HS) {
      go(TS_LINKED, i.ms);
      joinSent = false;
    }
    // (not while the home network is being joined: leaving the phone's Wi-Fi makes Bluetooth
    // the way out for a moment, that is no phone just come. It broke off every way home.)
    if (i.phoneNow && !i.noHs && !i.homeTrying && st != TS_TRY_HS && st != TS_LINKED && !(st == TS_TRY_HOME)) {
      looks = 0;
      go(TS_LOOK_HS, i.ms);
      o.act = TA_LOOK_HS;
      return o;
    }
    const int64_t in = i.ms - t0;
    switch (st) {
      case TS_OFF:
      case TS_ONLINE:
        go(TS_WAIT, i.ms);
        offAt = i.ms;
        brief = i.quick && !i.bt;
        rounds = 0;
        break;
      case TS_WAIT:  // the usual reconnects get their chance first
        if (in >= (i.homeTrying ? 15000 : i.nearHome && !i.bt ? 0 : i.quick ? 0 : 15000)) o.act = look(i.ms, i.haveHome, i.noHs);
        break;
      case TS_LOOK_HOME:
        if (i.scan == 1) { go(TS_TRY_HOME, i.ms); o.act = TA_JOIN_HOME; }
        else if (i.nearHome && !i.bt && i.ms - offAt < 150000) {
          // The hotspot was let go near home. The iPhone goes on sending it for
          // about 90 s: joining that again would undo it, so only home counts.
          if (in > 5000) { t0 = i.ms; o.act = TA_LOOK_HOME; }
        } else if (i.scan == 0 || in > 8000) {
          if (brief && !i.noHs) { go(TS_LOOK_HS, i.ms); o.act = TA_LOOK_HS; }
          else if (brief) { brief = false; t0 = i.ms; o.act = TA_LOOK_HOME; }
          else if (++looks < (i.bt ? 1 : 2)) { t0 = i.ms; o.act = TA_LOOK_HOME; }
          else if (i.noHs) go(TS_CALL, i.ms);
          else { go(TS_LOOK_HS, i.ms); o.act = TA_LOOK_HS; }
        }
        break;
      case TS_LOOK_HS:
        if (i.noHs) go(TS_CALL, i.ms);
        else if (i.scan == 1) { go(TS_TRY_HS, i.ms); o.act = TA_JOIN_HS; }
        else if (i.scan == 0 || in > 8000) {
          const bool shortOne = brief;
          brief = false;
          if (shortOne && !i.hsNow && rounds++ % 3 == 0) { o.act = look(i.ms, i.haveHome, i.noHs); looks = 1; }  // now everywhere, once
          else go(TS_CALL, i.ms);
        }
        break;
      case TS_TRY_HOME:  // seen but not joined (weak signal in the car park)
        if (in > (i.quick ? 25000 : 60000)) { homeBad = i.ms + 600000; o.act = look(i.ms, false, i.noHs); }
        break;
      case TS_TRY_HS:
        if (in > 40000 || (i.noHs && i.bt)) {
          if (i.noHs && i.haveHome) o.act = look(i.ms, true, true);  // stops that join
          else go(TS_CALL, i.ms);
        }
        break;
      case TS_CALL:
        if (in >= i.relook && i.hsNow && !i.noHs) {
          brief = i.quick && rounds++ % 4 != 3;  // mostly the channel it always had
          go(TS_LOOK_HS, i.ms);
          o.act = TA_LOOK_HS;
        } else if (in >= i.relook) {
          brief = i.quick && !i.bt;
          o.act = look(i.ms, i.haveHome && (!i.bt || i.noHs || ++btLooks % i.homeEvery == 0), i.noHs);
        }
        break;
      case TS_LINKED:
        if (!joinSent && in >= 7000) { joinSent = true; o.act = TA_JOIN_HS; }  // the Shortcut needs a moment, and our signal network must be down
        if (in > 90000) {  // no hotspot came: let go, signal again later
          static const int64_t REST[4] = {60000, 180000, 600000, 600000};
          callAt = i.ms + REST[fails > 3 ? 3 : fails];
          fails++;
          o.drop = i.linked;
          go(TS_CALL, i.ms);
        }
        break;
    }
    // adverts: from the first look that found nothing until the iPhone links
    o.adv = (st == TS_CALL || ((st == TS_LOOK_HOME || st == TS_LOOK_HS) && callAt >= 0 && called)) && i.ms >= callAt && !i.linked;
    if (st == TS_CALL) called = true;
    if (st == TS_WAIT || st == TS_TRY_HOME || st == TS_TRY_HS || st == TS_LINKED) called = false;
    return o;
  }
  bool called = false;
};
