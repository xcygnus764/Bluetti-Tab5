// After a change of the network behind us (and after a restart) the connections the
// devices still have open are dead: the address translation knows nothing of them and
// drops their packets without a word, the device waits for minutes. So they get a
// "closed" (TCP RST) at once and connect anew. Pure functions: scripts/test_oldconn.cpp.
#pragma once
#include <stdint.h>
#include <string.h>
struct OldConn {
  uint32_t seen[256];  // connections begun since the change (a bit each)
  void clear() { memset(seen, 0, sizeof(seen)); }
  static uint32_t sum(const uint8_t *p, int n, uint32_t s) { for (int i = 0; i + 1 < n; i += 2) s += (uint32_t)p[i] << 8 | p[i + 1]; if (n & 1) s += (uint32_t)p[n - 1] << 8; return s; }
  static uint16_t fold(uint32_t s) { while (s >> 16) s = (s & 0xFFFF) + (s >> 16); return (uint16_t)~s; }
  static void p32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
  static uint32_t g32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
  // f = Ethernet frame from a device. True: out[54] is the answer, the frame itself is done with.
  bool answer(const uint8_t *f, int n, uint32_t net24, uint8_t out[54]) {
    if (n < 54 || f[12] != 8 || f[13] != 0 || f[14] >> 4 != 4 || f[23] != 6) return false;
    const uint8_t *ip = f + 14;
    const int ihl = (ip[0] & 15) * 4, tot = ip[2] << 8 | ip[3];
    if (ihl < 20 || tot < ihl + 20 || 14 + tot > n || ((ip[6] & 0x3F) | ip[7])) return false;  // no fragments
    if ((g32(ip + 16) >> 8) == net24) return false;                                             // for the stick itself
    const uint8_t *t = ip + ihl;
    const int off = (t[12] >> 4) * 4, fl = t[13];
    if (off < 20 || ihl + off > tot) return false;
    uint32_t h = g32(t) * 2654435761u ^ g32(ip + 16) * 2246822519u ^ g32(ip + 12) * 3266489917u;
    h ^= h >> 15;
    uint32_t &w = seen[(h >> 5) & 255];
    const uint32_t b = 1u << (h & 31);
    if (fl & 2) { w |= b; return false; }  // SYN: a new one
    if (fl & 4 || w & b) return false;     // RST: no answer to that
    memcpy(out, f + 6, 6);
    memcpy(out + 6, f, 6);
    out[12] = 8; out[13] = 0;
    uint8_t *q = out + 14, *r = out + 34;
    memset(q, 0, 40);
    q[0] = 0x45; q[3] = 40; q[6] = 0x40; q[8] = 64; q[9] = 6;
    memcpy(q + 12, ip + 16, 4);
    memcpy(q + 16, ip + 12, 4);
    const uint16_t c = fold(sum(q, 20, 0));
    q[10] = c >> 8; q[11] = c;
    r[0] = t[2]; r[1] = t[3]; r[2] = t[0]; r[3] = t[1];
    const uint32_t len = tot - ihl - off + (fl & 1);
    if (fl & 16) { memcpy(r + 4, t + 8, 4); r[13] = 4; }                  // it told what it expects: that number
    else { p32(r + 8, g32(t + 4) + len); r[13] = 20; }
    r[12] = 0x50;
    const uint16_t k = fold(sum(r, 20, sum(q + 12, 8, 6 + 20)));
    r[16] = k >> 8; r[17] = k;
    return true;
  }
};
