// The small part of Bluetooth LE that a BLUETTI link needs, for the USB
// Bluetooth dongle: listen for adverts, connect, find the service FF00 with
// FF01 / FF02 / FF03, subscribe, and pass the bytes both ways. Written for this
// project from the public specifications. The key exchange and the registers
// are not here: bluetti_ble.cpp does them, as for a unit behind the CoreS3 -
// this core speaks the same words (relay_proto.h). No ESP-IDF here:
// scripts/test_le.cpp runs it on a PC.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <initializer_list>
#include "relay_proto.h"

class LeCore {
 public:
  static const int MAXL = 8;
  // ---- given by the owner ----
  void (*sendCmd)(uint16_t op, const uint8_t *p, int n) = nullptr;  // queued by the owner, in order
  bool (*sendAcl)(const uint8_t *pkt, int n) = nullptr;             // false = busy, try again
  void (*emit)(uint8_t type, uint8_t ch, const uint8_t *d, int n) = nullptr;  // R_CONNECTED, R_NOTIFY1 ...
  void (*adv)(const uint8_t *mac, uint8_t type, int rssi, const uint8_t *d, int n) = nullptr;
  void (*log)(const char *what, int ch, int v) = nullptr;
  // ---- set before start ----
  int aclLen = 27, aclNum = 2, credits = 2;
  // ---- to read ----
  uint32_t advs = 0;       // adverts heard
  int scanErr = 0;         // the answer to "listen", if it was refused
  bool scanning = false;
  int deaf = 0;            // times in a row that listening for 10 s brought nothing at all
  int limit = MAXL;        // the dongle takes no more links than this (found out by trying)

  void reset() {
    memset(k, 0, sizeof(k));
    for (auto &l : k) l.handle = NOH;
    on = scanning = false;
    conCh = -1; cancelAt = 0; nextScan = 0;
    ah = at = 0; credits = aclNum; advs = 0; scanErr = 0; limit = MAXL; many = false; for (auto &f : fail) f.n = 0; deaf = 0; quietAt = 0;
  }
  void setOn(bool v) {
    on = v;
    if (!v && scanning) scan(false);
  }
  // Fewer transmissions beside a busy Wi-Fi: a slower rhythm with the stations, and
  // listening without asking the stations for their names.
  void setCalm(bool v) {
    if (slow == v) return;
    slow = passive = v;
    slowAt = 0;
    if (scanning) { scan(false); nextScan = now + 100; }
  }
  int links() const { int n = 0; for (auto &l : k) n += l.st == UP; return n; }
  bool busy() const { for (auto &l : k) if (l.st) return true; return false; }

  // ---- from the Tab5: H_CONNECT, H_DISCONNECT, H_WRITE ----
  void frame(uint8_t type, uint8_t ch, const uint8_t *d, int n) {
    if (ch >= MAXL) return;
    L &l = k[ch];
    if (type == relay::H_CONNECT && n >= 7) {
      if (l.st || conCh >= 0 || !on) { out1(relay::R_CONNECT_FAIL, ch, 0x0C); return; }
      if (scanning) scan(false);
      l.st = CALLING;
      l.t = now;
      memcpy(l.mac, d, 6);
      conCh = ch;
      cancelAt = 0;
      uint8_t p[25] = {0x60, 0, 0x30, 0, 0, (uint8_t)(d[6] & 1)};  // listen 30 of 60 ms
      memcpy(p + 6, d, 6);
      p[12] = 0;                      // from our public address
      // How often the two meet. A new link is dropped (62) when the first six meetings all
      // fail: with 30-50 ms that is a quarter of a second, and stations busy with their own
      // Wi-Fi, or many links here, sleep through it (masapp 2026-12-25: 11 links out of 117
      // calls). So after a failure the next call spreads them wider.
      static const uint8_t T[3][2] = {{24, 40}, {80, 100}, {160, 200}};  // 30-50, 100-125, 200-250 ms
      int w = failsOf(d) % 3;
      if (!w && many) w = 1;
      l.slow = w ? 2 : 0;             // 2 = set to the usual rhythm once it is up
      p[13] = T[w][0]; p[15] = T[w][1];
      p[19] = 0x58; p[20] = 0x02;     // lost after 6 s
      sendCmd(0x200D, p, 25);
    } else if (type == relay::H_DISCONNECT) {
      if (!l.st) out1(relay::R_DISCONNECTED, ch, 0);
      else drop(ch);
    } else if (type == relay::H_WRITE && l.st >= SUB1 && l.st <= UP && n > 0 && n <= 244) {
      uint8_t b[3 + 244];
      b[0] = 0x52; b[1] = (uint8_t)l.wr; b[2] = (uint8_t)(l.wr >> 8);
      memcpy(b + 3, d, n);
      l2(l, 4, b, n + 3);
    }
  }
  void tick(int64_t ms) {
    now = ms;
    pump();
    if (conCh >= 0) {
      L &l = k[conCh];
      if (!cancelAt && now - l.t > 8000) { cancelAt = now; sendCmd(0x200E, nullptr, 0); }
      else if (cancelAt && now - cancelAt > 3000) {  // not even an answer to that
        const int c = conCh;
        conCh = -1;
        gone(c, 0xFE);
      }
    }
    for (int c = 0; c < MAXL; c++) {
      L &l = k[c];
      if (l.st >= MTU && l.st < UP && now - l.t > 6000) { note("no answer", c, l.st); drop(c); }
      if (l.st == LEAVING && now - l.t > 5000) gone(c, 0xFD);
    }
    // three links and more meet less often: eight at 30-50 ms fill the whole air, and then
    // links got lost and no new ones came about
    const int up = links();
    if (up >= 3) many = true; else if (up < 2) many = false;
    if (limit < MAXL && now - limitAt > 120000) limit = MAXL;  // a link that hung in the dongle is gone by now
    const uint8_t want = slow || many;
    if (now >= slowAt)
      for (auto &l : k)
        if (l.st == UP && l.slow != want) {  // one at a time
          l.slow = want;
          slowAt = now + 300;
          uint8_t p[14] = {(uint8_t)l.handle, (uint8_t)(l.handle >> 8)};
          p[2] = want ? 80 : 24; p[4] = want ? 160 : 40;  // x 1.25 ms
          p[8] = 0x58; p[9] = 0x02;  // lost after 6 s
          sendCmd(0x2013, p, 14);
          break;
        }
    if (scanning && now - quietAt > 10000) {  // not one advert: stop and start listening again
      deaf++;
      scan(false);
      nextScan = now + 300;
    }
    if (on && !scanning && conCh < 0 && now >= nextScan) scan(true);
  }
  void onEvent(const uint8_t *e) {
    const int len = e[1];
    const uint8_t *p = e + 2;
    if (e[0] == 0x13 && len >= 1 && len >= 1 + p[0] * 4) {  // packets sent on
      for (int i = 0; i < p[0]; i++)
        if (L *l = byHandle(le16(p + 1 + i * 4) & 0xFFF)) {
          int v = le16(p + 3 + i * 4);
          if (v > l->fly) v = l->fly;
          l->fly = (uint16_t)(l->fly - v);
          credits += v;
        }
      pump();
    } else if (e[0] == 0x05 && len >= 4) {
      const uint16_t h = le16(p + 1) & 0xFFF;
      for (int c = 0; c < MAXL; c++)
        if (k[c].st && k[c].handle == h) gone(c, p[3]);
    } else if (e[0] == 0x0E && len >= 4 && le16(p + 1) == 0x200C) {
      if (p[3] && p[3] != scanErr) note("listening refused", 0, p[3]);
      if (p[3]) scanErr = p[3];
      if (p[3] && scanning && p[3] != 0x0C) { scanning = false; nextScan = now + 5000; }
    } else if (e[0] == 0x0F && len >= 4 && le16(p + 2) == 0x200D && p[0]) {
      if (conCh >= 0) { const int c = conCh; conCh = -1; gone(c, p[0]); }
    } else if (e[0] == 0x3E && len >= 1) {
      if (p[0] == 0x01 && len >= 19) connected(p + 1);
      else if (p[0] == 0x02 && len >= 2) {
        int o = 2;
        for (int i = 0; i < p[1] && o + 9 <= len; i++) {
          const int n = p[o + 8];
          if (o + 10 + n > len) break;
          advs++;
          scanErr = deaf = 0;
          quietAt = now;
          if (adv) adv(p + o + 2, p[o + 1], (int8_t)p[o + 9 + n], p + o + 9, n);
          o += 10 + n;
        }
      } else if (p[0] == 0x05 && len >= 3) sendCmd(0x201B, p + 1, 2);  // a stored key: we have none
    }
  }
  void onAcl(const uint8_t *a, int n) {
    if (n < 4) return;
    L *l = byHandle(le16(a) & 0x0FFF);
    if (!l) return;
    const int pb = a[1] >> 4 & 3;
    a += 4; n -= 4;
    if (pb != 1) l->rn = 0;
    else if (l->rn == 0) return;
    if (l->rn + n > (int)sizeof(l->rb)) { l->rn = 0; return; }
    memcpy(l->rb + l->rn, a, n);
    l->rn = (uint16_t)(l->rn + n);
    if (l->rn < 4 || l->rn < le16(l->rb) + 4) return;
    const int m = le16(l->rb);
    const uint16_t cid = le16(l->rb + 2);
    l->rn = 0;
    if (cid == 4) att((int)(l - k), l->rb + 4, m);
    else if (cid == 5) sig(*l, l->rb + 4, m);
    else if (cid == 6 && m >= 1 && l->rb[4] != 0x05) { const uint8_t r[2] = {0x05, 0x05}; l2(*l, 6, r, 2); }  // no pairing
  }

 private:
  static const uint16_t NOH = 0xFFFF;
  enum St : uint8_t { FREE = 0, CALLING, MTU, SVC, CHR, DSC, SUB1, SUB3, UP, LEAVING };
  struct L {
    uint8_t st;
    bool told;  // the Tab5 heard R_CONNECTED
    uint8_t slow;  // 1 = meets the station every 100-200 ms instead of 30-50, 2 = something else
    uint16_t handle, mtu, s, e, nt, wr, nt3, cc, cc3, from, rn, fly;  // fly: packets in the dongle, not sent yet
    uint8_t mac[6];
    int64_t t;
    uint8_t rb[300];
  } k[MAXL];
  bool on = false, slow = false, passive = false, many = false;
  int64_t limitAt = 0;
  struct F { uint8_t mac[6]; uint8_t n; } fail[16] = {};  // calls in a row that came to nothing, per station
  int failAt = 0;
  F *failOf(const uint8_t *m) { for (auto &f : fail) if (f.n && !memcmp(f.mac, m, 6)) return &f; return nullptr; }
  int failsOf(const uint8_t *m) { F *f = failOf(m); return f ? f->n : 0; }
  void failed(const uint8_t *m) {
    F *f = failOf(m);
    if (!f) { f = &fail[failAt++ % 16]; memcpy(f->mac, m, 6); f->n = 0; }
    if (f->n < 249) f->n++; else f->n = 1;
  }
  int64_t slowAt = 0;
  int conCh = -1;
  int64_t now = 0, cancelAt = 0, nextScan = 0, quietAt = 0;
  struct Out { uint16_t h, n; uint8_t d[256]; } q[32];
  int ah = 0, at = 0;

  static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
  void note(const char *w, int c, int v) { if (log) log(w, c, v); }
  void out1(uint8_t type, int ch, uint8_t v) { if (emit) emit(type, (uint8_t)ch, &v, 1); }
  L *byHandle(uint16_t h) { for (auto &l : k) if (l.st > CALLING && l.handle == h) return &l; return nullptr; }
  void scan(bool v) {
    if (v) {
      const uint8_t P[7] = {(uint8_t)(passive ? 0 : 1), 0xE0, 0x01, 0x30, 0x00, 0, 0};  // ask for names; 30 of 300 ms
      sendCmd(0x200B, P, 7);
    }
    const uint8_t e[2] = {v, 0};
    sendCmd(0x200C, e, 2);
    scanning = v;
    quietAt = now;
  }
  void drop(int c) {
    L &l = k[c];
    if (l.st == LEAVING) return;
    if (l.st == CALLING) {
      if (!cancelAt) { cancelAt = now; sendCmd(0x200E, nullptr, 0); }
      return;
    }
    const uint8_t p[3] = {(uint8_t)l.handle, (uint8_t)(l.handle >> 8), 0x13};
    sendCmd(0x0406, p, 3);
    l.st = LEAVING;
    l.t = now;
  }
  void gone(int c, int reason) {
    if (k[c].st == CALLING && (reason == 0x07 || reason == 0x09 || reason == 0x0D)) {  // no room for one more
      int n = 0;
      for (auto &l : k) n += l.st > CALLING;
      if (n > 0 && n < limit) { limit = n; limitAt = now; note("no more links than", c, n); }
    }
    const uint16_t h = k[c].handle;
    const bool was = k[c].told;
    if (!was && reason == 0x3E) failed(k[c].mac);
    for (int i = ah; i != at; i = (i + 1) % 32) if (q[i].h == h) q[i].n = 0;  // nothing more for it
    credits += k[c].fly;  // the dongle throws those away without a word
    memset(&k[c], 0, sizeof(L));
    k[c].handle = NOH;
    note(was ? "ended" : "not linked", c, reason);
    out1(was ? relay::R_DISCONNECTED : relay::R_CONNECT_FAIL, c, (uint8_t)reason);
  }
  void connected(const uint8_t *p) {  // status, handle, role, type, address ...
    const uint16_t h = le16(p + 1) & 0xFFF;
    const int c = conCh;
    conCh = -1;
    if (p[0]) { if (c >= 0) gone(c, p[0]); return; }
    if (c < 0) {  // came after we gave up
      const uint8_t d[3] = {(uint8_t)h, (uint8_t)(h >> 8), 0x13};
      sendCmd(0x0406, d, 3);
      return;
    }
    L &l = k[c];
    l.handle = h;
    l.mtu = 23;
    if (cancelAt) { l.st = MTU; drop(c); return; }
    const uint8_t r[3] = {0x02, 0x00, 0x01};  // 256 bytes
    step(l, MTU, r, 3);
  }
  void step(L &l, St st, const uint8_t *d, int n) { l.st = st; l.t = now; l2(l, 4, d, n); }
  void l2(L &l, uint16_t cid, const uint8_t *d, int n) {
    const int first = aclLen < 252 ? aclLen : 252, need = 1 + (n + 4 > first ? (n + 3) / first : 0);
    if ((ah - at - 1 + 32) % 32 < need) { note("queue full", (int)(&l - k), n); return; }
    uint8_t b[4 + 260];
    if (n > 260) return;
    b[0] = (uint8_t)n; b[1] = (uint8_t)(n >> 8); b[2] = (uint8_t)cid; b[3] = (uint8_t)(cid >> 8);
    memcpy(b + 4, d, n);
    for (int o = 0; o < n + 4;) {
      const int m = n + 4 - o < first ? n + 4 - o : first;
      Out &x = q[at];
      x.h = l.handle;
      x.d[0] = (uint8_t)l.handle; x.d[1] = (uint8_t)(l.handle >> 8 | (o ? 0x10 : 0));
      x.d[2] = (uint8_t)m; x.d[3] = (uint8_t)(m >> 8);
      memcpy(x.d + 4, b + o, m);
      x.n = (uint16_t)(m + 4);
      at = (at + 1) % 32;
      o += m;
    }
    pump();
  }
  void pump() {
    while (ah != at) {
      if (q[ah].n) {
        if (credits <= 0 || !sendAcl(q[ah].d, q[ah].n)) return;
        credits--;
        if (L *l = byHandle(q[ah].h)) l->fly++; else credits++;
      }
      ah = (ah + 1) % 32;
    }
  }
  void sig(L &l, const uint8_t *d, int n) {
    if (n < 4) return;
    if (d[0] == 0x12 && n >= 12 && (slow || many)) {  // it asks for another rhythm: not now
      const uint8_t r[6] = {0x13, d[1], 2, 0, 1, 0};
      l2(l, 5, r, 6);
    } else if (d[0] == 0x12 && n >= 12) {  // it asks for another rhythm: yes
      const uint8_t r[6] = {0x13, d[1], 2, 0, 0, 0};
      l2(l, 5, r, 6);
      uint8_t p[14] = {(uint8_t)l.handle, (uint8_t)(l.handle >> 8)};
      memcpy(p + 2, d + 4, 8);
      sendCmd(0x2013, p, 14);
    } else if (d[0] != 0x01 && d[0] != 0x13) {
      const uint8_t r[6] = {0x01, d[1], 2, 0, 0, 0};
      l2(l, 5, r, 6);
    }
  }
  void askChr(L &l) {
    const uint8_t r[7] = {0x08, (uint8_t)l.from, (uint8_t)(l.from >> 8), (uint8_t)l.e, (uint8_t)(l.e >> 8), 0x03, 0x28};
    step(l, CHR, r, 7);
  }
  void askDsc(L &l) {
    const uint8_t r[5] = {0x04, (uint8_t)l.from, (uint8_t)(l.from >> 8), (uint8_t)l.e, (uint8_t)(l.e >> 8)};
    step(l, DSC, r, 5);
  }
  void subscribe(L &l, St st, uint16_t h) {
    const uint8_t r[5] = {0x12, (uint8_t)h, (uint8_t)(h >> 8), 1, 0};
    step(l, st, r, 5);
  }
  void chrDone(int c, L &l) {
    if (!l.nt || !l.wr) { note("no FF01/FF02", c, 0); drop(c); return; }
    l.from = l.s;
    askDsc(l);
  }
  void dscDone(int c, L &l) {
    if (!l.cc) { note("cannot subscribe", c, 0); drop(c); return; }
    uint8_t r[8];
    memcpy(r, l.mac, 6);
    r[6] = (uint8_t)l.mtu; r[7] = (uint8_t)(l.mtu >> 8);
    l.told = true;
    emit(relay::R_CONNECTED, (uint8_t)c, r, 8);
    subscribe(l, SUB1, l.cc);
  }
  void att(int c, const uint8_t *d, int n) {
    L &l = k[c];
    if (n < 1) return;
    const uint8_t op = d[0];
    if (op == 0x1B || op == 0x1D) {  // a message of the station
      if (op == 0x1D) { const uint8_t r = 0x1E; l2(l, 4, &r, 1); }
      if (n < 3 || l.st < SUB1 || l.st > UP) return;
      const uint16_t h = le16(d + 1);
      if (h == l.nt) emit(relay::R_NOTIFY1, (uint8_t)c, d + 3, n - 3);
      else if (l.nt3 && h == l.nt3) emit(relay::R_NOTIFY3, (uint8_t)c, d + 3, n - 3);
      return;
    }
    if (op == 0x02) { const uint8_t r[3] = {0x03, 0x00, 0x01}; l2(l, 4, r, 3); return; }
    if (!(op & 1) && !(op & 0x40)) {  // its other questions: there is nothing here
      const uint8_t r[5] = {0x01, op, n >= 3 ? d[1] : (uint8_t)0, n >= 3 ? d[2] : (uint8_t)0, 0x0A};
      if (op != 0x1E) l2(l, 4, r, 5);
      return;
    }
    const bool err = op == 0x01;
    const uint8_t of = err && n >= 5 ? d[1] : 0;  // which question it refuses
    switch (l.st) {
      case MTU:
        if (op != 0x03 && of != 0x02) return;
        if (op == 0x03 && n >= 3) { const int m = le16(d + 1); l.mtu = (uint16_t)(m > 256 ? 256 : m < 23 ? 23 : m); }
        { const uint8_t r[9] = {0x06, 1, 0, 0xFF, 0xFF, 0x00, 0x28, 0x00, 0xFF}; step(l, SVC, r, 9); }
        return;
      case SVC:
        if (op == 0x07 && n >= 5) {
          l.s = le16(d + 1); l.e = le16(d + 3);
          l.from = l.s;
          askChr(l);
        } else if (of == 0x06) { note("no service FF00", c, d[4]); drop(c); }
        return;
      case CHR:
        if (op == 0x09 && n >= 2 && d[1] >= 7) {
          uint16_t last = 0;
          for (int o = 2; o + d[1] <= n; o += d[1]) {
            last = le16(d + o);
            const uint16_t v = le16(d + o + 3), u = le16(d + o + 5);
            if (d[1] != 7) continue;  // long identifiers: not ours
            if (u == 0xFF01) l.nt = v;
            else if (u == 0xFF02) l.wr = v;
            else if (u == 0xFF03) l.nt3 = v;
          }
          if (last < l.from || last >= l.e) { chrDone(c, l); return; }
          l.from = (uint16_t)(last + 1);
          askChr(l);
        } else if (of == 0x08) chrDone(c, l);
        return;
      case DSC:
        if (op == 0x05 && n >= 2) {
          const int z = d[1] == 1 ? 4 : 18;
          uint16_t last = 0;
          for (int o = 2; o + z <= n; o += z) {
            last = le16(d + o);
            if (z != 4 || le16(d + o + 2) != 0x2902) continue;
            // it belongs to the last value in front of it
            uint16_t v = 0;
            for (uint16_t x : {l.nt, l.wr, l.nt3}) if (x < last && x > v) v = x;
            if (v == l.nt && !l.cc) l.cc = last;
            else if (l.nt3 && v == l.nt3 && !l.cc3) l.cc3 = last;
          }
          if (last < l.from || last >= l.e) { dscDone(c, l); return; }
          l.from = (uint16_t)(last + 1);
          askDsc(l);
        } else if (of == 0x04) dscDone(c, l);
        return;
      case SUB1:
        if (op != 0x13 && of != 0x12) return;
        if (err) { note("subscribing refused", c, d[4]); drop(c); return; }
        note("linked", c, l.mtu);
        if (F *f = failOf(l.mac)) { note("calls before that came to nothing", c, f->n); f->n = 0; }
        if (l.cc3) subscribe(l, SUB3, l.cc3); else l.st = UP;
        return;
      case SUB3:
        if (op == 0x13 || of == 0x12) l.st = UP;
        return;
      default: return;
    }
  }
};
