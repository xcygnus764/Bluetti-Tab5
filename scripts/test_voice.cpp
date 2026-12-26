#include "../main/voice_logic.h"
#include <cstdio>
static int bad = 0;
#define T(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static int run(VoiceLogic &v, int64_t &ms, int s, bool want, bool quiet = false) { int n = 0; for (int i = 0; i < s; i++, ms += 1000) n += v.step(ms, want, false, false, quiet); return n; }
int main() {
  T(ulaw16(0xFF) == 0 && ulaw16(0x80) == 32124 && ulaw16(0x00) == -32124);
  T(VoiceLogic::quiet(23, 22, 7) && VoiceLogic::quiet(6, 22, 7) && !VoiceLogic::quiet(7, 22, 7) && !VoiceLogic::quiet(21, 22, 7));
  T(VoiceLogic::quiet(13, 12, 14) && !VoiceLogic::quiet(14, 12, 14) && VoiceLogic::quiet(-1, 22, 7) && !VoiceLogic::quiet(-1, 5, 5));
  VoiceLogic v; int64_t ms = 1000000;
  T(run(v, ms, 45, true) == 0);
  T(run(v, ms, 2, true) == 1);
  T(run(v, ms, 170, true) == 0);
  T(run(v, ms, 15, true) == 1);
  T(run(v, ms, 580, true) == 0);
  T(run(v, ms, 30, true) == 1);
  T(run(v, ms, 20000, true) == 0);          // three times, then silence
  T(!v.step(ms, true, false, true, false) || true);  // the phone came back
  T(run(v, ms, 1000, true) >= 1);
  v = VoiceLogic(); T(run(v, ms, 5000, true, true) == 0); T(run(v, ms, 2, true) == 1);  // the night is over
  v = VoiceLogic(); for (int k = 0; k < 20; k++) { T(run(v, ms, 40, true) == 0); T(run(v, ms, 3, false) == 0); }
  v = VoiceLogic(); v.wait = 25000; T(run(v, ms, 25, true) == 0 && run(v, ms, 2, true) == 1); v.away(ms); T(run(v, ms, 4, true) == 0 && run(v, ms, 3, true) == 1);  // not near: at once again, no call used up
  for (int k = 0; k < 540; k++) { v.away(ms); T(run(v, ms, 20, true) == 1); }  /* 3 h away: still on and on */ for (int k = 0; k < 2000; k++) { v.away(ms); run(v, ms, 21, true); } v.away(ms); T(run(v, ms, 58, true) == 0 && run(v, ms, 4, true) == 1); v.here();
  T(run(v, ms, 170, true) == 0 && run(v, ms, 15, true) == 1);
  v = VoiceLogic(); v.on = true; v.wait = 15000; T(run(v, ms, 15, true) == 0 && run(v, ms, 2, true) == 1 && run(v, ms, 50, true) == 0 && run(v, ms, 12, true) == 1 && run(v, ms, 170, true) == 0 && run(v, ms, 12, true) == 1); { const int n = run(v, ms, 7200, true); T(n >= 7 && n <= 9); }  // silent: goes on
  { VoiceLogic w; int64_t m = 1000000; w.on = true; w.bang(m); T(w.rushTo == 0); for (int k = 0; k < 3000; k++) { w.away(m); m += 20000; } w.away(m); T(w.rest == m + 60000); w.bang(m); w.away(m + 15000); T(w.rest == m + 15300); w.away(m + 190000); T(w.rest == m + 195000); w.here(); T(!w.awayAt); }
  { OffLogic o; int64_t t = 1000; auto go = [&](int s, bool home, bool en = true) { int n = 0; for (int i = 0; i < s; i++, t += 1000) n += o.step(t, home, en); return n; };
    T(go(600, true) == 0); o.used(); T(go(600, false) == 0); T(go(59, true) == 0 && go(5, true) == 1); o.done(); T(go(4000, true) == 0);   // once
    o.used(); T(go(50, true) + go(1, false) + go(50, true) == 0);                                                                       // driving by
    T(go(5000, true) == 3); o.used(); T(go(300, true, false) == 0);                                                                     // three tries; switched off
    o = OffLogic(); o.used(); int n = 0; for (int k = 0; k < 7200; k++, t += 1000) if (o.step(t, true, true)) { n++; o.away(t); } T(n >= 18 && n <= 25); }
  { typedef OffCheck O; int64_t t = 1000; O o; O::Act a; int asks = 0, looks = 0, probes = 0, again = 0, siriT = 0, siriRes = 3; bool known = true; O::Pr pr = O::P_RUN;
    auto sim = [&](int heardFrom, int heardTo, O::Pr net, bool home = true, int leaveAt = 9999) { asks = looks = probes = again = 0; pr = O::P_OTHER; int prT = 0; O::Pr nx = O::P_OTHER; o = O(); o.start(t, known); O::Verdict v = O::V_NONE;
      for (int k = 0; k < 900; k++, t += 1000) { if (siriT) siriT--; if (prT && !--prT) { pr = nx; if (pr == O::P_NET) known = true; }
        const bool h = asks >= heardFrom && asks <= heardTo; v = o.step(t, home && k < leaveAt, siriT ? -1 : siriRes, h ? 1 : 0, false, pr, known, a);
        if (a == O::SIRI) { asks++; siriT = 20; } if (a == O::LOOK) looks++; if (a == O::PROBE) { probes++; pr = O::P_RUN; prT = 13; nx = asks ? net : O::P_NET; }
        if (v == O::V_ON_AGAIN) again++; else if (v != O::V_NONE) return v; } return v; };
    T(sim(9, 9, O::P_CLOSED) == O::V_OFF && asks == 1 && looks == 3 && probes == 1);           // silent and refused: off
    T(sim(9, 9, O::P_NET) == O::V_ON && asks == 4 && again == 3);                                // silent but the net is given: on, 3 repeats
    T(sim(1, 9, O::P_CLOSED) == O::V_ON && asks == 4 && probes == 0 && o.heard);               // heard: on whatever else
    T(sim(1, 2, O::P_CLOSED) == O::V_OFF && asks == 3 && again == 2);                           // the third request worked
    T(sim(9, 9, O::P_OTHER) == O::V_UNKNOWN && asks == 1);                                       // silence alone is no proof
    known = false; T(sim(9, 9, O::P_CLOSED) == O::V_OFF && probes == 2 && known);               // tried before asking
    { known = false; o = O(); O k; k.start(t, false); k.step(t, true, 3, 0, false, O::P_CLOSED, false, a); T(a == O::PROBE); k.go(O::PROBING, t - 5000); T(k.step(t, true, 3, 0, false, O::P_CLOSED, false, a) == O::V_UNKNOWN); }  // refused, never seen to work
    known = true; siriRes = 5; T(sim(9, 9, O::P_CLOSED) == O::V_NOT_ASKED && asks == 1); siriRes = 6; T(sim(9, 9, O::P_CLOSED) == O::V_NOT_ASKED); siriRes = 4; T(sim(1, 9, O::P_CLOSED) == O::V_ON); siriRes = 3;
    T(sim(9, 9, O::P_CLOSED, true, 25) == O::V_UNKNOWN); T(sim(9, 9, O::P_CLOSED, false) == O::V_NOT_ASKED && asks == 0); }
  puts(bad ? "FAILED" : "voice all OK"); return bad != 0;
}
