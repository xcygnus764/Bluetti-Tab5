// g++ -std=c++17 -I main scripts/test_le.cpp -o t && ./t     Pretend stations and controller.
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <vector>
#include "adv_read.h"
#include "bt_le.h"
typedef std::vector<uint8_t> V;
static LeCore c; static int64_t T = 0; static int bad = 0;
#define CK(x) do { if (!(x)) { printf("NG %d: %s\n", __LINE__, #x); bad++; } } while (0)
static std::deque<std::pair<uint16_t, V>> cmds; static std::deque<V> acls;
struct R { uint8_t t, ch; V d; }; static std::vector<R> out;
struct St { uint8_t id; bool sub1 = false, sub3 = false; V rx, wr; }; static std::map<int, St> st;  // by handle
static int nextH = 0x10, advN = 0, reach = 1, pend = -1, layout = 0, ncp = 1, mute = 0, fz = 0, rssi = 0; static V advD;
static void ev(uint8_t code, V p) { V e = {code, (uint8_t)p.size()}; e.insert(e.end(), p.begin(), p.end()); c.onEvent(e.data()); }
static void acl(int h, uint16_t cid, V d, size_t cut = 27) { V p = {(uint8_t)d.size(), (uint8_t)(d.size() >> 8), (uint8_t)cid, 0}; p.insert(p.end(), d.begin(), d.end());
  for (size_t o = 0; o < p.size(); o += cut) { size_t n = std::min(cut, p.size() - o); V a = {(uint8_t)h, (uint8_t)(o ? 0x10 : 0x20), (uint8_t)n, 0}; a.insert(a.end(), p.begin() + o, p.begin() + o + n); c.onAcl(a.data(), a.size()); } }
static void up(uint8_t status, V mac) { int h = nextH; V p = {1, status, (uint8_t)h, 0, 0, 0}; p.insert(p.end(), mac.begin(), mac.end()); p.insert(p.end(), {24, 0, 0, 0, 0x90, 1, 0}); if (!status) { st[h] = St{mac[0]}; nextH++; } ev(0x3E, p); }
static V mac(uint8_t id) { return {id, 2, 3, 4, 5, 6}; }
static V pm; 
static void att(int h, V d) { St &s = st[h]; if (mute) return; auto w = [&](int o) { return d[o] | d[o + 1] << 8; };
  switch (d[0]) {
    case 2: CK(w(1) == 256); acl(h, 5, {0x12, 7, 8, 0, 24, 0, 40, 0, 0, 0, 0x90, 1}); acl(h, 4, {2, 0, 2}); acl(h, 6, {1, 3, 0, 1, 16, 7, 7}); acl(h, 4, {3, 0, 2}); break;
    case 3: case 1: case 0x1E: break;
    case 6: CK((d == V{6, 1, 0, 0xFF, 0xFF, 0, 0x28, 0, 0xFF})); if (layout == 2) acl(h, 4, {1, 6, 1, 0, 0x0A}); else acl(h, 4, {7, 14, 0, 25, 0}); break;
    case 8: { int f = w(1); V r = {9, 7}; int n = 0; static const int C[3][3] = {{15, 16, 0xFF01}, {18, 19, 0xFF02}, {20, 21, 0xFF03}};
      for (auto &x : C) if (x[0] >= f && n < (layout ? 1 : 2)) { r.insert(r.end(), {(uint8_t)x[0], 0, 0x10, (uint8_t)x[1], 0, (uint8_t)x[2], 0xFF}); n++; }
      if (n) acl(h, 4, r); else acl(h, 4, {1, 8, d[1], d[2], 0x0A}); break; }
    case 4: { int f = w(1); V r = {5, 1}; for (int k = f; k <= 25 && r.size() < 20; k++) { uint16_t u = k == 17 || k == 22 ? 0x2902 : k == 16 ? 0xFF01 : k == 23 ? 0x2901 : 0x2803; if (k > 23) break; r.insert(r.end(), {(uint8_t)k, 0, (uint8_t)u, (uint8_t)(u >> 8)}); }
      if (r.size() > 2) acl(h, 4, r); else acl(h, 4, {1, 4, d[1], d[2], 0x0A}); break; }
    case 0x12: CK(d.size() == 5 && d[3] == 1); if (w(1) == 17) { s.sub1 = true; acl(h, 4, {0x1B, 16, 0, 0x2A, 0x2A, s.id}); acl(h, 4, {0x13}); } else { CK(w(1) == 22); s.sub3 = true; acl(h, 4, {0x13}); } break;
    case 0x52: CK(w(1) == 19); s.wr.insert(s.wr.end(), d.begin() + 3, d.end()); break;
    default: CK(!"unknown"); } }
static void world() { for (int k = 0; k < 500 && (!cmds.empty() || !acls.empty()); k++) {
  if (!cmds.empty()) { auto [op, p] = cmds.front(); cmds.pop_front();
    if (op == 0x200D) { ev(0x0F, {0, 1, 0x0D, 0x20}); CK(p.size() == 25 && !c.scanning); V m(p.begin() + 6, p.begin() + 12); if (reach) up(0, m); else { pend = 1; pm = m; } }
    else if (op == 0x200E) { ev(0x0E, {1, 0x0E, 0x20, 0}); if (pend == 1) { pend = -1; up(2, pm); } }
    else if (op == 0x0406) { ev(0x0F, {0, 1, 6, 4}); int h = p[0]; if (st.erase(h)) ev(5, {0, (uint8_t)h, 0, 0x16}); }
    else ev(0x0E, {1, (uint8_t)op, (uint8_t)(op >> 8), 0});
  } else { V a = acls.front(); acls.pop_front(); int h = a[0]; CK((a[2] | a[3] << 8) == (int)a.size() - 4 && (int)a.size() - 4 <= c.aclLen);
    if (ncp) ev(0x13, {1, (uint8_t)h, 0, 1, 0});
    if (!st.count(h)) continue; V &r = st[h].rx; if ((a[1] >> 4) == 0) r.clear(); r.insert(r.end(), a.begin() + 4, a.end());
    if (r.size() >= 4 && r.size() == (size_t)(r[0] | r[1] << 8) + 4) { V d(r.begin() + 4, r.end()); int cid = r[2]; r.clear(); if (cid == 4) att(h, d); else if (cid == 5) CK(d[0] == 0x13); else CK(cid == 6 && d[0] == 5); } } } }
static void run(int s) { for (int k = 0; k < s * 10; k++) { T += 100; c.tick(T); world(); } }
static int cnt(uint8_t t, int ch) { int n = 0; for (auto &r : out) n += r.t == t && r.ch == ch; return n; }
static void con(uint8_t ch, uint8_t id) { V d = mac(id); d.push_back(0); c.frame(relay::H_CONNECT, ch, d.data(), 7); world(); }
int main() {
  { AdvRead r; const uint8_t a[] = {2, 1, 6, 3, 3, 0x00, 0xFF, 5, 9, 'A', 'C', '6', '0', 7, 0xFF, 0x4C, 0x42, 0xF0, 0x82, 1, 2};
    CK(adv_read(a, sizeof a, &r) && r.ff00 && !strcmp(r.name, "AC60") && r.mfgLen == 6 && r.mfg[3] == 0x82); CK(!adv_read(a, sizeof a - 1, &r)); CK(adv_read(a, 0, &r) && !r.name[0]);
    for (int k = 0; k < 300000; k++) { V v(rand() % 40); for (auto &b : v) b = rand() % (k & 1 ? 12 : 256); adv_read(v.data(), v.size(), &r); CK(r.name[31] == 0 && (!r.mfg || r.mfg + r.mfgLen <= v.data() + v.size())); } }
  c.sendCmd = [](uint16_t op, const uint8_t *p, int n) { cmds.push_back({op, V(p, p + n)}); };
  c.sendAcl = [](const uint8_t *p, int n) { acls.push_back(V(p, p + n)); return true; };
  c.emit = [](uint8_t t, uint8_t ch, const uint8_t *d, int n) { out.push_back({t, ch, V(d, d + n)}); };
  c.adv = [](const uint8_t *m, uint8_t, int r, const uint8_t *d, int n) { advN++; rssi = r; advD = V(d, d + n); if (!fz) CK(m[0] == 9 || m[0] == 8); };
  for (int len : {27, 251, 60}) for (layout = 0; layout < 2; layout++) {
    st.clear(); out.clear(); c.aclLen = len; c.aclNum = 3; c.reset(); c.setOn(true); run(1); CK(c.scanning);
    ev(0x3E, {2, 2, 0, 0, 9, 2, 3, 4, 5, 6, 3, 2, 1, 6, 0xC0, 4, 1, 8, 2, 3, 4, 5, 6, 0, 0xB0}); CK(advN == 2 && rssi == -80 && advD.empty()); advN = 0;
    for (int k = 0; k < 8; k++) { con(k, 0x20 + k); run(1); CK(cnt(relay::R_CONNECTED, k) == 1 && cnt(relay::R_NOTIFY1, k) == 1); }
    CK(c.links() == 8 && c.scanning); for (auto &[h, s] : st) CK(s.sub1 && s.sub3);
    for (auto &r : out) if (r.t == relay::R_CONNECTED) CK(r.d.size() == 8 && r.d[6] == 0 && r.d[7] == 1 && r.d[0] == 0x20 + r.ch);
    V m(200); for (int k = 0; k < 200; k++) m[k] = k; for (int k = 0; k < 8; k++) { c.frame(relay::H_WRITE, k, m.data(), 200); world(); } run(1);
    for (auto &[h, s] : st) CK(s.wr == m);
    V big = {0x1B, 16, 0}; big.resize(240, 0x77); int h0 = st.begin()->first; out.clear(); acl(h0, 4, big); CK(out.size() == 1 && out[0].t == relay::R_NOTIFY1 && out[0].ch == 0 && out[0].d.size() == 237);
    acl(h0, 4, {0x1B, 21, 0, 5}); CK(out.back().t == relay::R_NOTIFY3); acl(h0, 4, {0x1D, 16, 0, 5}); CK(out.back().t == relay::R_NOTIFY1); world();
    // lost with packets on the way: the room comes back
    ncp = 0; c.frame(relay::H_WRITE, 1, m.data(), 20); acls.clear(); const int cr = c.credits; CK(cr < 3); ncp = 1; st.erase(h0 + 1); ev(5, {0, (uint8_t)(h0 + 1), 0, 8}); CK(c.credits == 3 && cnt(relay::R_DISCONNECTED, 1) == 1 && c.links() == 7);
    con(1, 0x21); run(1); CK(c.links() == 8);
    { auto cu = [&]() { int n = 0; for (auto &x : cmds) if (x.first == 0x2013) n++; return n; };  // calm: every link once slower, once back
      T += 5000; run(4); cmds.clear(); c.setCalm(true); T += 5000; for (int j = 0; j < 40; j++) { T += 100; c.tick(T); } CK(cu() == 0); CK(c.scanning);  // eight links are slow already
      c.setCalm(true); for (int j = 0; j < 20; j++) { T += 100; c.tick(T); } CK(cu() == 0);
      c.setCalm(false); for (int j = 0; j < 40; j++) { T += 100; c.tick(T); } CK(cu() == 0); cmds.clear(); }
    for (int k = 0; k < 8; k++) c.frame(relay::H_DISCONNECT, k, nullptr, 0); world(); run(1); CK(c.links() == 0 && st.empty() && c.credits == 3); c.frame(relay::H_DISCONNECT, 3, nullptr, 0); CK(cnt(relay::R_DISCONNECTED, 3) == 2);
    reach = 0; out.clear(); con(2, 0x30); run(5); CK(out.empty() && !c.scanning); run(6); CK(cnt(relay::R_CONNECT_FAIL, 2) == 1 && c.scanning);  // out of reach
    con(2, 0x30); c.frame(relay::H_DISCONNECT, 2, nullptr, 0); world(); run(1); CK(cnt(relay::R_CONNECT_FAIL, 2) == 2);
    reach = 1; mute = 1; con(2, 0x30); run(8); CK(cnt(relay::R_CONNECT_FAIL, 2) == 3 && st.empty()); mute = 0; }
  { // two links: quick, slower when calm; from the third on slower; calls that come to nothing spread the meetings
    layout = 0; ncp = 1; c.reset(); c.setOn(true); run(1); auto send = c.sendCmd;
    static std::vector<std::pair<uint16_t, V>> seen; c.sendCmd = [](uint16_t op, const uint8_t *p, int n) { seen.push_back({op, V(p, p + n)}); cmds.push_back({op, V(p, p + n)}); };
    auto n13 = [&]() { int n = 0; for (auto &x : seen) n += x.first == 0x2013 && x.second.size() == 14 && x.second[2] == 80; return n; };
    con(0, 0x20); con(1, 0x21); run(3); CK(n13() == 0 && c.links() == 2);
    c.setCalm(true); run(3); CK(n13() == 2); c.setCalm(false); run(3); seen.clear();
    con(2, 0x22); run(4); CK(c.links() == 3 && n13() == 3); con(3, 0x23); run(3); CK(c.links() == 4 && n13() == 4);
    for (int k = 0; k < 4; k++) c.frame(relay::H_DISCONNECT, k, nullptr, 0); world(); run(2); CK(c.links() == 0); seen.clear();
    std::vector<int> iv; for (int k = 0; k < 4; k++) { pend = -1; reach = 0; con(5, 0x40); reach = 1; pend = -1; up(0x3E, mac(0x40)); st.clear(); run(1); }
    con(5, 0x40); run(1); CK(c.links() == 1); for (auto &x : seen) if (x.first == 0x200D) iv.push_back(x.second[13]);
    CK((iv == std::vector<int>{24, 80, 160, 24, 80}));
    c.limit = 1; T += 130000; run(1); CK(c.limit == LeCore::MAXL);
    c.frame(relay::H_DISCONNECT, 5, nullptr, 0); world(); run(1); c.sendCmd = send; cmds.clear(); c.reset(); c.setOn(true); run(1); }
  layout = 2; con(4, 0x31); run(1); CK(cnt(relay::R_CONNECT_FAIL, 4) == 1 && !c.busy()); layout = 0;
  c.setOn(false); world(); run(3); CK(!c.scanning); c.setOn(true); run(1); CK(c.scanning);
  run(12); CK(c.deaf == 1 && c.scanning); run(11); CK(c.deaf == 2 && c.scanning); ev(0x3E, {2, 1, 0, 0, 9, 2, 3, 4, 5, 6, 0, 0xC0}); CK(c.deaf == 0);  // hears nothing: starts listening anew
  fz = 1; srand(1); for (int k = 0; k < 8; k++) con(k, 0x20 + k);
  for (int k = 0; k < 400000; k++) { V a(rand() % 60 + 1); for (auto &b : a) b = rand(); if (k & 1) { if (a.size() > 8) { a[0] = st.empty() ? 0x10 : st.begin()->first + rand() % 8; a[1] = 0x20; a[2] = a.size() - 4; a[3] = 0; a[4] = a.size() - 8; a[5] = 0; a[6] = 4 + rand() % 3; a[7] = 0; if (k & 2) a[8] = 1 + rand() % 10; } c.onAcl(a.data(), a.size()); }
    else { V e = {(uint8_t)(k & 2 ? 0x3E : k & 4 ? 0x13 : 0x0E), (uint8_t)a.size()}; e.insert(e.end(), a.begin(), a.end()); if (k & 2) e[2] = 1 + rand() % 5; c.onEvent(e.data()); } acls.clear(); cmds.clear(); if (k % 50 == 0) { T += 100; c.tick(T); } if (k % 5000 == 0) { st.clear(); c.reset(); c.setOn(true); for (int j = 0; j < 8; j++) con(j, 0x20 + j); } }
  printf(bad ? "%d NG\n" : "all OK\n", bad); return bad;
}
