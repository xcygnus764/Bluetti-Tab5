// g++ -std=c++17 -I light-sticks3/src scripts/test_light.cpp -o t && ./t
#include "light_logic.h"
static int bad = 0;
#define CK(x) do { if (!(x)) { printf("NG %d: %s\n", __LINE__, #x); bad++; } } while (0)
static bool p(const char *s, LampSet *o) { return l_parse(s, (int)strlen(s), o); }
int main() {
  LampSet s;
  CK(p("L 5 1000\n", &s) && s.level == 5 && s.hz == 1000);
  CK(p("L 10 40000\n", &s) && s.level == 10);
  CK(!p("L 11 1000\n", &s) && !p("L 5 50\n", &s) && !p("L 5 1000", &s) && !p("R 5 1000\n", &s) && !p("L 5 1000 x\n", &s) && !p("L \n", &s) && !p("L 5\n", &s) && !p("L 5 10000000000000000\n", &s));
  CK(l_duty(0) == 0 && l_duty(10) == 256 && l_duty(1) == 8 && l_duty(9) < 256);
  { Lamp a; a.tab(4, 1); CK(a.level == 4 && a.last == 4); a.tab(0, 2); CK(a.level == 0 && a.last == 4); }
  { Lamp a; a.tab(4, 1); a.press(7, 1000); CK(a.level == 7 && a.toSend()); a.tab(4, 1200); CK(a.level == 7); a.tab(7, 1500); CK(a.level == 7 && !a.toSend()); a.tab(3, 1600); CK(a.level == 3); }
  { Lamp a; a.press(7, 1000); a.tab(4, 6100); CK(a.level == 4 && !a.toSend()); }
  { Lamp a; a.held = true; a.tab(8, 1); a.tab(8, 2); CK(a.level == 0); a.tab(3, 3); CK(a.level == 3); }
  { Lamp a; a.held = true; a.tab(8, 1); a.press(5, 2); CK(a.level == 5); }
  { Lamp a; a.held = true; a.tab(0, 1); a.tab(6, 2); CK(a.level == 6); }
  { uint8_t k[16]; CK(l_key("000102030405060708090a0b0c0d0eff", k) && k[0] == 0 && k[10] == 10 && k[15] == 255); CK(!l_key("", k) && !l_key("0001", k)); }
  printf(bad ? "%d bad\n" : "light all OK\n", bad);
  return bad != 0;
}
