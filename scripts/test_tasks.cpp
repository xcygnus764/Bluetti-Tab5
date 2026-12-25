// g++ -std=c++17 -I main scripts/test_tasks.cpp -o t && ./t
#include <stdio.h>
#include "task_view.h"
static int bad = 0;
#define CK(x) do { if (!(x)) { printf("NG %d: %s\n", __LINE__, #x); bad++; } } while (0)
static TvRow R(const char *n, uint32_t id, uint32_t run) { TvRow r = {}; strncpy(r.name, n, 16); r.id = id; r.run = run; return r; }
int main() {
  static TaskView v;
  TvRow a[5] = {R("IDLE0", 1, 100), R("ui", 2, 50), R("IDLE1", 3, 100), R("b", 4, 7), R("a", 5, 7)};
  CK(v.step(a, 5, 1000) == 3 && v.busy[0] == -1 && a[0].pm == 0);
  TvRow b[6] = {R("IDLE0", 1, 700), R("ui", 2, 450), R("IDLE1", 3, 1100), R("b", 4, 7), R("a", 5, 7), R("new", 9, 100)};
  CK(v.step(b, 6, 2000) == 4 && v.busy[0] == 400 && v.busy[1] == 0);
  CK(!strcmp(b[0].name, "ui") && b[0].pm == 400 && !strcmp(b[1].name, "new") && b[1].pm == 100 && !strcmp(b[2].name, "a") && !strcmp(b[3].name, "b"));
  TaskView w;  // the counter turns over
  TvRow c[2] = {R("IDLE0", 1, 0xFFFFFF00u), R("x", 2, 0xFFFFFFF0u)};
  w.step(c, 2, 0xFFFFFF00u);
  TvRow d[2] = {R("IDLE0", 1, 0x000000F4u), R("x", 2, 0x000000EA)};
  CK(w.step(d, 2, 0x000002E8u) == 1 && d[0].pm == 250 && w.busy[0] == 500);
  CK(!strcmp(tv_what("bluetti_poll_s3"), "units over the dongle / sub unit") && !strcmp(tv_what("bluetti_poll"), "units over the Tab5's radio") && !strcmp(tv_what("zz"), "-"));
  printf(bad ? "%d bad\n" : "tasks all OK\n", bad);
  return bad != 0;
}
