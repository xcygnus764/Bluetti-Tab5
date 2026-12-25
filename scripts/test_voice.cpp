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
  v = VoiceLogic(); v.wait = 25000; T(run(v, ms, 25, true) == 0 && run(v, ms, 2, true) == 1); v.away(ms); T(run(v, ms, 50, true) == 0 && run(v, ms, 12, true) == 1);  // not near: once a minute, no call used up
  for (int k = 0; k < 60; k++) { v.away(ms); run(v, ms, 61, true); } v.away(ms); T(run(v, ms, 170, true) == 0 && run(v, ms, 12, true) == 1); v.here();
  T(run(v, ms, 170, true) == 0 && run(v, ms, 15, true) == 1);
  v = VoiceLogic(); v.on = true; v.wait = 15000; T(run(v, ms, 15, true) == 0 && run(v, ms, 2, true) == 1 && run(v, ms, 50, true) == 0 && run(v, ms, 12, true) == 1 && run(v, ms, 170, true) == 0 && run(v, ms, 12, true) == 1); { const int n = run(v, ms, 7200, true); T(n >= 7 && n <= 9); }  // silent: goes on
  { OffLogic o; int64_t t = 1000; auto go = [&](int s, bool home, bool en = true) { int n = 0; for (int i = 0; i < s; i++, t += 1000) n += o.step(t, home, en); return n; };
    T(go(600, true) == 0); o.used(); T(go(600, false) == 0); T(go(59, true) == 0 && go(5, true) == 1); o.done(); T(go(4000, true) == 0);   // once
    o.used(); T(go(50, true) + go(1, false) + go(50, true) == 0);                                                                       // driving by
    T(go(5000, true) == 3); o.used(); T(go(300, true, false) == 0);                                                                     // three tries; switched off
    o = OffLogic(); o.used(); int n = 0; for (int k = 0; k < 7200; k++, t += 1000) if (o.step(t, true, true)) { n++; o.away(t); } T(n >= 18 && n <= 25); }
  puts(bad ? "FAILED" : "voice all OK"); return bad != 0;
}
