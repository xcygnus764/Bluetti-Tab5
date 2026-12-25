// g++ -std=c++17 -I unit-remote-sticks3/src scripts/test_stick.cpp -o t && ./t
#include <cstdlib>
#include "remote_logic.h"
static int bad = 0;
#define CK(x) do { if (!(x)) { printf("NG %d: %s\n", __LINE__, #x); bad++; } } while (0)
int main() {
  static RState s;
  CK(r_parse("T 1 20 1 1 3 5\nU 0 1 87 1 120 45 1 0 AORA300\nU 2 3 -1 0 0 0 0 0 -\nU 1102 T2-2 55 1 0 300 1 1 AC200L\nU x\n", &s));
  CK(s.n == 3 && s.light == 5 && s.siriSt == 3 && s.u[0].soc == 87 && s.u[0].ac == 1 && !s.u[1].on && !strcmp(s.u[2].label, "T2-2") && !strcmp(s.u[2].model, "AC200L"));
  CK(!r_parse("no", &s) && !r_parse("", &s));
  auto mk = [&](int soc, bool on) { s.n = 1; s.u[0] = {0, "1", soc, on, 0, 0, 0, 0, "X"}; };
  { RWatch w; mk(15, true); CK(!w.step(s, 1).kind); mk(10, true); CK(w.step(s, 2).kind == 1); mk(10, true); CK(!w.step(s, 3).kind); }
  { RWatch w; mk(21, true); w.step(s, 1); int n = 0; int v[] = {20, 21, 20, 21, 20, 19}; for (int x : v) { mk(x, true); n += w.step(s, 2).kind == 1; } CK(n == 1); mk(30, true); w.step(s, 3); mk(20, true); CK(w.step(s, 4).kind == 1); }
  { RWatch w; mk(99, true); w.step(s, 1); mk(100, true); CK(w.step(s, 2).kind == 2); CK(!w.step(s, 3).kind); }
  { RWatch w; mk(50, true); w.step(s, 1000); mk(50, false); CK(!w.step(s, 2000).kind); CK(!w.step(s, 61000).kind); CK(w.step(s, 62000).kind == 3); CK(!w.step(s, 200000).kind);
    mk(50, true); w.step(s, 201000); s.n = 0; w.step(s, 202000); CK(w.step(s, 263000).kind == 3); }
  { RWatch w; mk(50, false); w.step(s, 1); CK(!w.step(s, 100000).kind); }  // never seen on: silent
  CK(r_night(23) && r_night(0) && r_night(6) && !r_night(7) && !r_night(21) && !r_night(-1));
  CK(r_duty(0) == 0 && r_duty(10) == 256 && r_duty(1) == 8 && r_duty(9) < 256);
  srand(1);
  for (int k = 0; k < 100000; k++) { char b[90]; int n = snprintf(b, 90, "T 1 2 3 4 5 6\n"); while (n < 80) b[n++] = "U 1-%\nx"[rand() % 7]; b[n] = 0; r_parse(b, &s); }
  puts(bad ? "FAILED" : "stick all OK"); return bad != 0;
}
