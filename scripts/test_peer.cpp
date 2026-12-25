// g++ -std=c++17 -I main scripts/test_peer.cpp -o t && ./t
#include <cstdio>
#include <cstdlib>
#include "peer_logic.h"
static int bad = 0;
#define CK(x) do { if (!(x)) { printf("NG %d: %s\n", __LINE__, #x); bad++; } } while (0)
int main() {
  CK(peer_calls("B00000", "A00000") && !peer_calls("A00000", "B00000"));
  CK(peer_before(1, "F", 2, "A") && !peer_before(2, "A", 1, "F") && peer_before(1, "A", 1, "B") && !peer_before(1, "B", 1, "A"));
  { const char *id[] = {"A1", "C1"}; int no[] = {1, 2}; CK(peer_renumber(1, "B1", no, id, 2) == 3); CK(peer_renumber(2, "B1", no, id, 2) == 0); CK(peer_renumber(3, "B1", no, id, 2) == 0); }
  // three out of the box, all number 1: settles with three different ones
  { const char *id[] = {"A", "B", "C"}; int no[] = {1, 1, 1}; for (int r = 0; r < 5; r++) for (int m = 0; m < 3; m++) { const char *o[2]; int n[2], c = 0; for (int k = 0; k < 3; k++) if (k != m) { o[c] = id[k]; n[c++] = no[k]; } if (int v = peer_renumber(no[m], id[m], n, o, 2)) no[m] = v; } CK(no[0] == 1 && no[1] != no[0] && no[2] != no[1] && no[2] != no[0]); }
  { char q[] = "Q 12 0123456789abcdef /api/ac?st=3&on=1&confirm=1"; unsigned long s; char *m, *p; CK(peer_parse(q, &s, &m, &p) && s == 12 && !strcmp(m, "0123456789abcdef") && peer_arg(p, "st", 0) == 3 && peer_arg(p, "on", 9) == 1 && peer_arg(p, "m", 7) == 7 && !strncmp(p, "/api/ac", 7)); }
  const char *B[] = {"", "Q", "Q ", "Q 1", "Q 1 2", "Q 1 0123456789abcde /x", "Q 1 0123456789abcdef x", "Q x 0123456789abcdef /x", "HELLO"};
  for (auto b : B) { char q[64]; snprintf(q, 64, "%s", b); unsigned long s; char *m, *p; CK(!peer_parse(q, &s, &m, &p)); }
  srand(1); for (int k = 0; k < 200000; k++) { char q[60]; int n = rand() % 59; for (int i = 0; i < n; i++) q[i] = "Q 0a/?=&x"[rand() % 9]; q[n] = 0; unsigned long s; char *m, *p; if (peer_parse(q, &s, &m, &p)) peer_arg(p, "a", 0); }
  puts(bad ? "FAILED" : "peer all OK"); return bad != 0;
}
