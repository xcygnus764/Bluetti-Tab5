// g++ -std=c++17 -I main scripts/test_hfp.cpp -o t && ./t     A pretend iPhone's audio gateway.
#include <cstdio>
#include <deque>
#include <string>
#include <vector>
#include "bt_hfp.h"
typedef std::vector<uint8_t> V;
static HfpCore h; static std::deque<std::pair<int, V>> out; static int bad = 0, opens = 0, shuts = 0, siri = 0, off = 0, disc = 0, msc = 0, credits = 0; static std::vector<std::string> cmds;
static bool inCall = false, noApl = false, told = false, early = false; static int late = 0; static bool noSdp = false, refuseSiri = false, mute = false, endsItself = false;
#define CK(x) do { if (!(x)) { printf("NG %d: %s\n", __LINE__, #x); bad++; } } while (0)
static uint8_t crc(const uint8_t *p, int n) { uint8_t f = 0xFF; while (n--) { f ^= *p++; for (int k = 0; k < 8; k++) f = f & 1 ? f >> 1 ^ 0xE0 : f >> 1; } return 0xFF - f; }
static void rf(int dl, uint8_t c, V d, int cr = 0) { V b = {(uint8_t)(dl << 2 | 1), (uint8_t)(c | (cr ? 0x10 : 0)), (uint8_t)(d.size() << 1 | 1)}; uint8_t f = crc(b.data(), (c & 0xEF) == 0xEF ? 2 : 3); if (cr) b.push_back(cr); b.insert(b.end(), d.begin(), d.end()); b.push_back(f); h.data(3, b.data(), b.size()); }
static void say(std::string s) { s = "\r\n" + s + "\r\n"; for (size_t k = 0; k < s.size(); k += 100) rf(16, 0xEF, V(s.begin() + k, s.begin() + std::min(s.size(), k + 100))); }
static void world() { while (!out.empty()) { auto [psm, d] = out.front(); out.pop_front();
  if (psm == 1) { CK(d[0] == 6 && d.size() == 20u && (d[3] << 8 | d[4]) == (int)d.size() - 5); V a = {7, 0, 1, 0, 30, 0, 20, 0x35, 18, 0x35, 16, 0x09, 0, 4, 0x35, 12, 0x35, 3, 0x19, 1, 0, 0x35, 5, 0x19, 0, 3, 0x08, 8, 0}; if (noSdp) a = {7, 0, 1, 0, 5, 0, 2, 0x35, 0, 0}; h.data(1, a.data(), a.size()); continue; }
  const bool uih = (d[1] & 0xEF) == 0xEF; CK(d.back() == crc(d.data(), uih ? 2 : 3)); CK((d[0] & 1) == 1); const int dl = d[0] >> 2; int o = 3; if (uih && (d[1] & 0x10)) { credits += d[3]; o++; }
  V p(d.begin() + o, d.end() - 1); CK((d[2] >> 1) == (int)p.size());
  if (mute) continue;
  if (d[1] == 0x3F) rf(dl, 0x73, {});
  else if (d[1] == 0x53) { disc++; rf(dl, 0x73, {}); }
  else if (uih && dl == 0) { if (p[0] == 0x83) { CK(p[2] == 16); V r = p; r[0] = 0x81; r[3] = 0xE0; r[9] = 0; rf(0, 0xEF, r); } else if (p[0] == 0xE3) { CK(p[2] == 0x43); msc++; rf(0, 0xEF, {0xE1, 5, 0x43, 0x8D}); rf(0, 0xEF, {0xE3, 5, 0x43, 0x8D}); } else { CK(p[0] == 0xE1); told = true; rf(16, 0xEF, {}, 7); } }
  else if (uih && dl == 16 && !p.empty()) { std::string s(p.begin(), p.end()); CK(s.back() == '\r'); s.pop_back(); if (!told) { early = true; continue; } if (late > 0) { late--; continue; } cmds.push_back(s);
    if (s == "AT+BRSF=24") { rf(16, 0xEF, {}, 7); say("+BRSF: 879"); say("OK"); } else if (s == "AT+CIND=?") { say("+CIND: (\"service\",(0,1)),(\"call\",(0,1)),(\"callsetup\",(0-3)),(\"battchg\",(0-5)),(\"signal\",(0-5)),(\"roam\",(0,1)),(\"callheld\",(0-2)),(\"a\",(0-2)),(\"b\",(0-2))"); say("OK"); }
    else if (s == "AT+CIND?") { say(inCall ? "+CIND: 1,1,0,4,3,0,0,0,0" : "+CIND: 1,0,0,4,3,1,0,1,1"); say("OK"); } else if (s == "AT+APLSIRI?") { if (!noApl) { say("+APLSIRI:1"); say("OK"); } } else if (s == "AT+BVRA=1") { siri++; if (refuseSiri) say("ERROR"); else { say("OK"); if (endsItself) say("+BVRA: 0"); } } else if (s == "AT+BVRA=0") { off++; say("OK"); } else say("OK"); } } }
static int64_t T = 0; static void run(int s) { for (int k = 0; k < s * 50; k++) { T += 20; h.tick(T); world(); } }
static void go() { told = false; cmds.clear(); siri = off = disc = shuts = opens = 0; h.start(T); world(); }
int main() {
  h.open = [](uint16_t p) { opens++; h.ready(p); return true; }; h.send = [](uint16_t p, const uint8_t *d, int n) { out.push_back({p, V(d, d + n)}); }; h.shut = [](uint16_t) { shuts++; };
  go(); run(4); CK(h.st == HfpCore::SIRI && h.result == 1 && siri == 1 && off == 0 && msc == 1 && credits >= 6); CK(cmds.size() == 7 && cmds[3] == "AT+CMER=3,0,0,1");
  run(23); CK(!h.busy() && off == 1 && disc == 2 && h.result == 1 && shuts == 2);
  CK(!early); late = 1; go(); run(5); CK(h.result == 1 && siri == 1); run(23); CK(!h.busy());  noApl = true; go(); run(6); CK(h.st == HfpCore::SIRI && siri == 1); run(23); CK(!h.busy()); noApl = false;  // the first word was not heard
  endsItself = true; go(); run(6); CK(!h.busy() && siri == 1 && h.result == 1); endsItself = false;
  refuseSiri = true; go(); run(5); CK(!h.busy() && h.result == -10); refuseSiri = false;
  noSdp = true; go(); run(1); CK(!h.busy() && h.result == -4 && opens == 1); noSdp = false;
  mute = true; go(); run(8); CK(!h.busy() && h.result < 0); mute = false;
  go(); run(1); h.lost(); CK(!h.busy()); go(); run(1); h.closed(3); CK(!h.busy());
  inCall = true; go(); run(5); CK(!h.busy() && h.result == -12 && siri == 0); inCall = false;
  told = false; cmds.clear(); siri = 0; h.start(T, false); world(); run(8); CK(!h.busy() && h.result == 2 && siri == 0 && cmds.size() == 6); go(); run(4); CK(siri == 1); run(23);
  h.waitMs = 6000; go(); run(5); CK(siri == 0 && h.busy()); run(4); CK(siri == 1); h.stop(); run(3); CK(!h.busy() && off == 1 && h.result == 1); h.waitMs = 1500;
  h.open = [](uint16_t) { return false; }; go(); CK(!h.busy() && h.result == -1);
  puts(bad ? "FAILED" : "hfp all OK"); return bad != 0;
}
