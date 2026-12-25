// g++ -std=c++17 -I main scripts/test_pan.cpp -o t && ./t     A pretend iPhone and controller.
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <vector>
#include "bt_pan.h"
typedef std::vector<uint8_t> V;
static PanCore c;
static std::deque<std::pair<uint16_t, V>> cmds;
static std::deque<V> acls;
static uint8_t PH[6] = {1, 2, 3, 4, 5, 6}, KEY[16] = {7};
static int saved = 0, bad = 0, sniffs = 0, wakes = 0;
static V big; static int64_t T = 0; static int shy = 0, dh = 0, echo = 0, replies = 0;
static uint16_t chk(const uint8_t *d, int n) { uint32_t s = 0; for (int k = 0; k < n; k += 2) s += d[k] << 8 | d[k + 1]; while (s >> 16) s = (s & 0xFFFF) + (s >> 16); return ~s; }
#define CK(x) do { if (!(x)) { printf("NG %d: %s\n", __LINE__, #x); bad++; } } while (0)
static bool known = true, near_ = true, refusePan = false, pendFirst = true; static bool linked = false;
static uint16_t panCid = 0; static int arps = 0; static bool scanned = false; static uint8_t xc = 0; static int xshut = 0, xready = 0, xdata = 0, xsco = -9, scoAcc = 0, scoNo = 0; static V sdpAns; static int sent = 0, inqs = 0;
static void ev(uint8_t code, V p) { V e = {code, (uint8_t)p.size()}; e.insert(e.end(), p.begin(), p.end()); c.onEvent(e.data()); }
static V mac(V tail = {}) { V v(PH, PH + 6); v.insert(v.end(), tail.begin(), tail.end()); return v; }
static void l2(uint16_t cid, V d, int split = 0) {
  V p = {(uint8_t)d.size(), (uint8_t)(d.size() >> 8), (uint8_t)cid, (uint8_t)(cid >> 8)}; p.insert(p.end(), d.begin(), d.end());
  size_t cut = split ? split : p.size();
  for (size_t o = 0; o < p.size(); o += cut) { size_t n = std::min(cut, p.size() - o);
    V a = {0x0B, (uint8_t)(o ? 0x10 : 0x20), (uint8_t)n, (uint8_t)(n >> 8)}; a.insert(a.end(), p.begin() + o, p.begin() + o + n); c.onAcl(a.data(), a.size()); } }
static void sig(uint8_t code, uint8_t id, V d) { V s = {code, id, (uint8_t)d.size(), 0}; s.insert(s.end(), d.begin(), d.end()); l2(1, s); }
static void complete(uint8_t st) { V p = {st, 0x0B, 0}; V m = mac({1, 0}); p.insert(p.end(), m.begin(), m.end()); ev(3, p); linked = st == 0; }
static void world() {
  for (int k = 0; k < 400 && (!cmds.empty() || !acls.empty()); k++) {
    if (!cmds.empty()) { auto [op, p] = cmds.front(); cmds.pop_front();
      bool status = op == 0x0405 || op == 0x0401 || op == 0x0419 || op == 0x0409 || op == 0x040A || op == 0x0411 || op == 0x0413 || op == 0x0406 || op == 0x0803 || op == 0x0804;
      sniffs += op == 0x0803; wakes += op == 0x0804;
      if (status) ev(0x0F, {0, 1, (uint8_t)op, (uint8_t)(op >> 8)}); else ev(0x0E, {1, (uint8_t)op, (uint8_t)(op >> 8), 0});
      if (op == 0x0C1A) scanned = p[0] & 1;
      if (op == 0x0405) complete(near_ ? 0 : 4);
      if (op == 0x0409) { complete(0); }
      if (op == 0x0429) { scoAcc++; CK(p.size() == 21 && p[6] == 0x40 && p[7] == 0x1F && p[16] == 0x60); V x = {0, 0x0C, 0}; V m = mac({2, 6, 2, 60, 0, 60, 0, 2}); x.insert(x.end(), m.begin(), m.end()); ev(0x2C, x); }
      if (op == 0x0428) { CK(p.size() == 17 && p[0] == 0x0B); ev(0x0F, {0, 1, 0x28, 0x04}); V x = {0, 0x0C, 0}; V m = mac({2, 6, 2, 60, 0, 60, 0, 2}); x.insert(x.end(), m.begin(), m.end()); ev(0x2C, x); }
      if (op == 0x0406 && p[0] == 0x0C) { ev(5, {0, 0x0C, 0, 0x16}); continue; }
      if (op == 0x042A) scoNo++;
      if (op == 0x0401) { inqs++; V x(255, 0); V h = {1}; V m = mac({1, 0, 0x04, 0x01, 0x1C, 0x34, 0x12, 0xC0}); h.insert(h.end(), m.begin(), m.end()); std::copy(h.begin(), h.end(), x.begin()); x[4] = 99; ev(0x2F, x);  // a computer: not listed
        ev(0x22, [] { V v = {1}; V m = mac({1, 0, 0x0C, 0x02, 0x7A, 0x34, 0x12, 0xC0}); v.insert(v.end(), m.begin(), m.end()); return v; }()); ev(1, {0}); }
      if (op == 0x0419) { CK(p[8] == 0x34 && p[9] == 0x92); V v = {0}; V m = mac({'M', 'y', 0xE3, 0x81, 0x82}); v.insert(v.end(), m.begin(), m.end()); v.resize(255); ev(7, v); }
      if (op == 0x042B) { CK(p[6] == 1 && p[8] == 5); ev(0x33, mac({0x40, 0xE2, 0x01, 0})); }
      if (op == 0x042C) { ev(0x36, {0, 1, 2, 3, 4, 5, 6}); V m = mac(); m.insert(m.end(), KEY, KEY + 16); m.push_back(5); ev(0x18, m); known = true; ev(6, {0, 0x0B, 0});
        sig(0x0A, 1, {2, 0}); sig(0x0A, 2, {3, 0}); sig(2, 3, {1, 0, 0x70, 0}); }
      if (op == 0x042D) ev(0x36, {5, 1, 2, 3, 4, 5, 6});
      if (op == 0x0411) { ev(0x17, mac()); }
      if (op == 0x040C) { ev(0x31, mac()); ev(0x32, mac({1, 0, 5})); }
      if (op == 0x040B) { CK(!memcmp(p.data() + 6, KEY, 16)); if (known) ev(6, {0, 0x0B, 0}); else ev(6, {6, 0x0B, 0}); }
      if (op == 0x0413) ev(8, {0, 0x0B, 0, 1});
      if (op == 0x0406 && linked) { linked = false; ev(5, {0, 0x0B, 0, 0x16}); }
    } else { V a = acls.front(); acls.pop_front(); sent++; ev(0x13, {1, 0x0B, 0, 1, 0});
      if ((a[1] >> 4) == 1) { big.insert(big.end(), a.begin() + 4, a.end()); CK((size_t)(a[2] | a[3] << 8) == a.size() - 4); continue; }
      if (a.size() > 1000) { CK((size_t)(a[2] | a[3] << 8) == a.size() - 4 && a.size() <= 1025); big = a; big[4] = 0; continue; }
      CK((size_t)(a[2] | a[3] << 8) == a.size() - 4 && (a[4] | a[5] << 8) == (int)a.size() - 8);
      uint16_t cid = a[6] | a[7] << 8; uint8_t *d = a.data() + 8; int n = a.size() - 8;
      if (cid == 1) { uint8_t id = d[1], *q = d + 4;
        if (d[0] == 2 && q[0] == 3) { xc = q[2]; sig(3, id, {0x80, 0, q[2], q[3], 0, 0, 0, 0}); sig(4, 10, {q[2], q[3], 0, 0}); continue; }
        if (d[0] == 4 && q[0] == 0x80) { sig(5, id, {xc, 0, 0, 0, 0, 0}); continue; }
        if (d[0] == 6 && q[0] == 0x80) { xshut++; sig(7, id, {q[0], q[1], q[2], q[3]}); continue; }
        if (d[0] == 2) { CK(q[0] == 0x0F); if (refusePan) { sig(3, id, {0, 0, q[2], q[3], 2, 0, 0, 0}); continue; } if (pendFirst) sig(3, id, {0, 0, q[2], q[3], 1, 0, 0, 0}); panCid = q[2] | q[3] << 8; sig(3, id, {0x71, 0, q[2], q[3], 0, 0, 0, 0}); sig(4, 9, {q[2], q[3], 0, 0, 1, 2, 0x9B, 6}); }
        if (d[0] == 3 && q[4] == 0) { sig(4, 8, {q[0], q[1], 0, 0}); }
        if (d[0] == 4) { bool sdp = q[0] == 0x70; uint8_t mine = sdp ? 0x40 : panCid; sig(5, id, {mine, 0, 0, 0, 0, 0});
          if (sdp) { l2(0x40, {6, 0, 1, 0, 17, 0x35, 5, 0x1A, 0, 0, 1, 0, 3, 0xF0, 0x35, 5, 0x0A, 0, 0, 0xFF, 0xFF, 0}, 9); } } }
      else if (cid == 0x80) l2(xc, V(d, d + n));
      else if (cid == 0x70) sdpAns = V(d, d + n);
      else if (cid == 0x71) { if (d[0] == 1 && d[1] == 1) { V want = {1, 1, 2, 0x11, 0x16, 0x11, 0x15}; CK(V(d, d + n) == want); l2(panCid, {1, 3, 0, 0}); l2(panCid, {1, 2, 0, 0}); }
        else if (d[0] == 0 && shy > 0) { shy--; sig(6, 77, {panCid, (uint8_t)0, 0x71, 0}); }
        else if (d[0] == 0 && d[13] == 8 && d[14] == 0) { CK(chk(d + 15, 20) == 0);
          if (d[24] == 17) { CK(d[38] == 67 && (int)(d[17] << 8 | d[18]) == n - 15); uint8_t *b = d + 43; CK(b[242] == 1 || b[242] == 3); dh++;
            V r(3 + 28 + 240, 0); r[0] = 2; r[1] = 8; uint8_t *p = r.data() + 3; p[0] = 0x45; p[9] = 17; p[23] = 68; uint8_t *q = p + 28; q[0] = 2; memcpy(q + 4, b + 4, 4); q[16] = 172; q[17] = 20; q[18] = 10; q[19] = 7;
            V o = {53, 1, (uint8_t)(b[242] == 1 ? 2 : 5), 54, 4, 172, 20, 10, 1, 3, 4, 172, 20, 10, 1, 51, 4, 0, 1, 0, 0, 255}; if (b[242] == 3) CK(b[243] == 50 && b[248] == 7);
            r.insert(r.end(), o.begin(), o.end()); int L = r.size() - 3; r[3 + 2] = L >> 8; r[3 + 3] = L; l2(panCid, r, 50); }
          else if (d[24] == 1) { CK(chk(d + 35, 16) == 0 && d[35] == 8 && d[30] == 7); echo++; V r = {2, 8, 0}; r.insert(r.end(), d + 15, d + 51); memcpy(&r[3 + 12], d + 31, 4); memcpy(&r[3 + 16], d + 27, 4); r[3 + 20] = 0; l2(panCid, r); } }
        else if (d[0] == 0 && d[13] == 8 && d[14] == 6 && d[22] == 2) { replies++; }
        else if (d[0] == 0 && d[13] == 8 && d[14] == 6) { arps++; V r = {2, 8, 6, 0, 1, 8, 0, 6, 4, 0, 2}; r.resize(31); r[3+8]=0xAA; memcpy(&r[3+14], d+39, 4); l2(panCid, r); } }
    } }
  CK(cmds.empty() && acls.empty()); }
static void run(int s) { for (int k = 0; k < s * 10; k++) { T += 100; c.tick(T); world(); } }
int main() {
  c.sendCmd = [](uint16_t op, const uint8_t *p, int n) { cmds.push_back({op, V(p, p + n)}); };
  c.sendAcl = [](const uint8_t *p, int n) { acls.push_back(V(p, p + n)); return true; };
  c.saveKey = [](const uint8_t *, const uint8_t *k) { saved++; CK(!memcmp(k, KEY, 16)); };
  c.reset(); run(5);
  ev(4, mac({0x0C, 2, 0x7A, 1})); world(); CK(!linked);                                    // a stranger while closed
  c.setPairing(true); run(3); CK(inqs >= 1 && c.nph == 1 && !strcmp(c.ph[0].name, "My\xE3\x81\x82"));
  ev(4, mac({0x0C, 2, 0x7A, 1})); world(); CK(!linked);                                    // not from its side
  c.pick(0); world(); CK(linked && c.ask && c.number == 123456 && !c.have); run(30); CK(c.ask && linked);
  c.answer(true); world(); CK(saved == 1 && c.have && !c.pairing && c.st == PAN_UP);
  CK(sdpAns.size() > 60 && sdpAns[0] == 7 && sdpAns[4] == sdpAns.size() - 5 && sdpAns[6] == sdpAns.size() - 8 && sdpAns[8] == sdpAns.size() - 10);
  run(6); CK(c.st == PAN_UP);                                                               // goes on to the network link
  run(100); CK(c.st == PAN_UP && arps >= 1 && c.ip[3] == 7 && c.gw[3] == 1 && dh == 2 && echo >= 3 && (int)c.pongs == echo);
  { c.extReady = [](uint16_t p) { CK(p == 3); xready++; c.extSend(3, (const uint8_t *)"abc", 3); };   // a channel of another service, the net stays
    c.extData = [](uint16_t p, const uint8_t *d, int n) { CK(p == 3 && n == 3 && d[0] == 'a'); xdata++; }; c.onSco = [](int s, uint16_t, uint8_t) { xsco = s; };
    CK(c.extOpen(3)); world(); CK(xready == 1 && xdata == 1 && c.st == PAN_UP);
    ev(4, mac({0, 4, 0x24, 2})); world(); CK(scoAcc == 0 && scoNo == 1); c.scoYes = true;
    ev(4, mac({0, 4, 0x24, 2})); world(); CK(scoAcc == 1 && xsco == 0); ev(5, {0, 0x0C, 0, 0x13}); CK(xsco == -1 && c.st == PAN_UP);
    c.extShut(3); world(); CK(xshut == 1); c.scoYes = false; run(5); CK(c.st == PAN_UP); }
  { V q = {2, 8, 6, 0, 1, 8, 0, 6, 4, 0, 1, 1, 1, 1, 1, 1, 1, 172, 20, 10, 1, 0, 0, 0, 0, 0, 0, 172, 20, 10, 7}; l2(panCid, q); world(); CK(replies == 1); }
  printf("%s\n", c.trace);
  { static V got; c.onFrame = [](const uint8_t *e, const uint8_t *d, int n) { got = V(e, e + 14); got.insert(got.end(), d, d + n); };
    V in = {2, 0x86, 0xDD}; in.resize(1503, 0x5A); l2(panCid, in, 339); CK(got.size() == 1514 && got[12] == 0x86 && got[1513] == 0x5A && got[6] == 6);
    V f(1514); for (int k = 0; k < 1514; k++) f[k] = k * 7; f[12] = 0x86; f[13] = 0xDD; big.clear(); CK(c.sendFrame(f.data(), 1514)); world(); CK(big.size() == 1523 && big[8 - 4 + 0] == (uint8_t)0 && V(big.begin() + 9, big.end()) == f);
    int ok = 0; for (int k = 0; k < 20; k++) ok += c.sendFrame(f.data(), 1514); CK(ok >= 4 && ok < 20); world(); }
  { // rest beside a busy Wi-Fi: asked for, refused (asked again after 5 s), taken, woken up
    c.setWant(true); run(40); CK(c.st == PAN_UP); sniffs = wakes = 0; c.setSniff(true); run(2); CK(sniffs == 1); ev(0x14, {0x1A, 0x0B, 0, 0, 0, 0}); CK(c.sniffErr == 0x1A && !c.sniffIv);
    run(6); CK(sniffs == 2); ev(0x14, {0, 0x0B, 0, 2, 0x20, 3}); CK(c.sniffIv == 800 && !c.sniffErr); run(12); CK(sniffs == 2 && c.st == PAN_UP);
    c.setSniff(false); run(2); CK(wakes == 1); ev(0x14, {0, 0x0B, 0, 0, 0, 0}); CK(!c.sniffIv); run(12); CK(wakes == 1 && sniffs == 2); }
  c.setWant(true); linked = false; ev(5, {0, 0x0B, 0, 8}); near_ = false; run(120); CK(c.st != PAN_UP && c.lastErr == 4);  // out of range
  near_ = true; run(40); CK(c.st == PAN_UP);                                                // back in the car
  c.setWant(false); world(); run(60); CK(c.st == PAN_IDLE && !linked);                      // home: let go and stay away
  c.setWant(true); refusePan = true; run(30); CK(c.lastErr == 0x1002 && c.st != PAN_UP); refusePan = false; run(40); CK(c.st == PAN_UP);
  c.setWant(false); world(); c.setWant(true); T += 60000; c.tick(T); c.setWant(false); world(); CK(!linked && c.st == PAN_IDLE); c.setWant(true); run(40); CK(c.st == PAN_UP);
  linked = false; ev(5, {0, 0x0B, 0, 8}); shy = 3; run(8); CK(linked && c.st == PAN_UP && c.ip[3] == 7 && shy == 0);  // a sleepy iPhone: up again within seconds
  linked = false; ev(5, {0, 0x0B, 0, 8}); known = false; run(30); CK(c.keyLost && c.st != PAN_UP);
  c.setWant(false); c.setPairing(true); run(3); c.pick(0); world(); CK(c.ask); c.answer(false); world(); CK(saved == 1);
  // a headset's button while the hotspot is switched off: the link stays without the net, sound link from our side
  c.reset(); known = true; c.have = true; linked = false; world(); T += 1000; refusePan = true; c.setHold(true); c.setWant(true); run(3);
  CK(linked && c.sideReady() && c.st == PAN_OPENING); xready = xshut = 0; CK(c.extOpen(3)); world(); CK(xready == 1); run(40); CK(linked && c.linked());
  xsco = -9; c.scoOpen(0); world(); CK(xsco == 0 && c.scoHandle() == 0x0C); c.scoShut(); world(); CK(c.scoHandle() == 0xFFFF && linked);
  c.extShut(3); world(); refusePan = false; c.setHold(false); run(8); CK(c.st == PAN_UP && c.ip[3] == 7);     // switched on meanwhile: the net on the same link
  c.setHold(true); sig(6, 78, {(uint8_t)panCid, 0, 0x71, 0}); world(); run(3); CK(linked && c.linked() && c.st == PAN_OPENING && !c.ip[0]); c.setHold(false); run(8); CK(c.st == PAN_UP);
  // hands-free only: linked while held, never asks for the net, lets go afterwards, offers just that service
  c.setWant(false); world(); run(8); CK(!linked); c.reset(); c.have = true; c.noNet = true; xready = 0; c.setHold(true); c.setWant(true); { int d0 = dh; run(4); CK(linked && c.sideReady());
    sdpAns.clear(); sig(2, 5, {1, 0, 0x70, 0}); world(); l2(0x40, {6, 0, 1, 0, 15, 0x35, 3, 0x19, 0x11, 0x1E, 3, 0xF0, 0x35, 5, 0x0A, 0, 0, 0xFF, 0xFF, 0}); world(); CK(sdpAns.size() > 60 && sdpAns[0] == 7); 
    sdpAns.clear(); l2(0x40, {6, 0, 2, 0, 15, 0x35, 3, 0x19, 0x11, 0x15, 3, 0xF0, 0x35, 5, 0x0A, 0, 0, 0xFF, 0xFF, 0}); world(); CK(sdpAns.size() == 10); sig(6, 6, {0x40, 0, 0x70, 0}); world(); CK(c.extOpen(3)); world(); CK(xready == 1);
    run(30); CK(linked && dh == d0 && c.st == PAN_OPENING); c.extShut(3); world(); c.setHold(false); world(); CK(!linked); c.setWant(false); run(20); CK(!linked && c.st == PAN_IDLE); }
  { int d0 = dh; c.setProbe(true); c.setWant(true); run(8); CK(c.st == PAN_UP && c.ip[3] == 7 && dh > d0); c.setProbe(false); world(); CK(!linked); c.setWant(false); run(10); CK(!linked);   // is the sharing on? yes
    shy = 1000; c.setProbe(true); c.setWant(true); run(9); CK(linked && c.ups > 5 && c.lastErr == 0); for (int k = 0; k < 200 && c.lastErr != 0x2FFF; k++) { T += 100; c.tick(T); if (c.lastErr != 0x2FFF) world(); } CK(c.lastErr == 0x2FFF && c.ups == PanCore::CLOSES + 1 && c.st == PAN_IDLE); world(); c.setProbe(false); c.setWant(false); shy = 0; run(10); CK(!linked);  // no
    shy = 4; c.setProbe(true); c.setWant(true); run(12); CK(c.st == PAN_UP && c.ip[3] == 7); c.setProbe(false); c.setWant(false); world(); run(10); CK(!linked); }  // resting only
  c.noNet = false; c.setWant(true); run(8); CK(c.st == PAN_UP);
  srand(1); for (int k = 0; k < 300000; k++) { V a(rand() % 60 + 1); for (auto &b : a) b = rand(); if (a.size() > 8 && k % 2) { a[0] = 0x0B; a[1] = 0x20; a[2] = a.size() - 4; a[3] = 0; a[4] = a.size() - 8; a[5] = 0; a[6] = k % 4 == 0 ? 0x40 + k % 3 : k % 4 == 1 ? 1 : 0x40; if (a.size() > 40 && k % 3 == 0) { a[8] = 2; a[9] = 8; a[10] = k & 8 ? 6 : 0; a[11] = 0x45; a[20] = k & 16 ? 17 : 1; } a[7] = 0; } c.onAcl(a.data(), a.size()); acls.clear(); cmds.clear(); c.credits = 4; } c.credits = 0; c.reset(); complete(0); CK(c.credits == c.aclNum);
  printf(bad ? "%d NG\n" : "all OK\n", bad); return bad;
}
