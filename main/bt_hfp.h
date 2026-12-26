// "Hands-free" as far as pressing a headset's Siri button needs it, on the Bluetooth link
// bt_pan.h holds: ask the iPhone where its audio gateway is (SDP), RFCOMM, the greeting,
// AT+BVRA=1, and off again. Written from the public specifications. No ESP-IDF here;
// scripts/test_hfp.cpp runs it on a PC against a pretend iPhone.
// Only linked while it is used: a headset that stays would get the phone's calls.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

class HfpCore {
 public:
  enum St { IDLE = 0, ASK, RF_OPEN, RF_MUX, RF_PN, RF_CHAN, GREET, SIRI, LEAVE, SHUT };
  // ---- given by the owner ----
  bool (*open)(uint16_t psm) = nullptr;                       // a channel to the iPhone
  void (*send)(uint16_t psm, const uint8_t *d, int n) = nullptr;
  void (*shut)(uint16_t psm) = nullptr;
  void (*log)(const char *what, int v) = nullptr;
  // ---- to read ----
  St st = IDLE;
  int result = 0;       // 0 none yet, 1 Siri was called, 2 only said hello, -12 a call is going on, below 0: where it ended
  bool audio = false;   // the iPhone opened the sound link
  int siriSec = 20;     // how long Siri is kept
  int waitMs = 1500;    // linked for so long before Siri is called
  char trace[330] = "";  // the iPhone's frames: kind.line.length

  bool busy() const { return st != IDLE; }
  // press false: only the greeting, so that the iPhone knows the headset after pairing
  void start(int64_t ms, bool press_ = true) {
    if (st != IDLE) return;
    press = press_; callAt = setupAt = -1; inCall = false;
    now = t0 = ms;
    result = 0; audio = false; chan = 0; lineN = 0; txCr = 0; owe = 0; step = 0; bvra = false; said = false; asmN = 0;
    mscIn = mscOut = false; pend[0] = 0; again = 0; trace[0] = 0;
    go(ASK);
    if (!open(1)) end(-1);
  }
  void stop() { if (st == SIRI || st == GREET) leave(); else if (st != IDLE && st != LEAVE && st != SHUT) end(-9); }
  void tick(int64_t ms) {
    now = ms;
    if (st == IDLE) return;
    flush();
    if (st == GREET && step == 0 && !heardAny && again < 2 && now - t0 > 1500 * (again + 1)) { again++; at("AT+BRSF=24"); }  // not heard?
    if (st == GREET && step >= 4 && now - t0 > 1200) { if (log) log("greeting done without all answers, step", step); go(SIRI); }  // Apple's own words: no need
    if (st == SIRI && !press) { if (now - t0 > 4000) { result = 2; go(LEAVE); } return; }
    // a new headset takes the iPhone a moment: asked at once, Siri came but listened with its own microphone
    if (st == SIRI && !said && now - t0 > waitMs) { said = true; at("AT+BVRA=1"); }
    if (st == SIRI && now - t0 > siriSec * 1000 + waitMs) { leave(); return; }
    if (st == LEAVE && now - t0 > 600) { frame(chan << 1, 0x53, nullptr, 0, true); frame(0, 0x53, nullptr, 0, true); go(SHUT); return; }
    if (st == SHUT && now - t0 > 400) { shut(3); go(IDLE); return; }
    if (st < SIRI && now - t0 > 6000) end(-(int)st - 20);  // no answer
  }
  // the L2CAP side
  void ready(uint16_t psm) {
    if (psm == 1 && st == ASK) {
      static const uint8_t Q[] = {0x06, 0, 1, 0, 15, 0x35, 3, 0x19, 0x11, 0x1F, 0x02, 0x00, 0x35, 5, 0x0A, 0x00, 0x04, 0x00, 0x04, 0};
      send(1, Q, sizeof(Q));
    } else if (psm == 3 && st == RF_OPEN) {
      go(RF_MUX);
      frame(0, 0x3F, nullptr, 0, true);
    }
  }
  void closed(uint16_t psm) {
    if (st == IDLE) return;
    if (psm == 3) { if (st == SHUT || st == LEAVE) go(IDLE); else { if (log) log("the iPhone closed it, step", (int)st); if (!result) result = -(int)st - 40; go(IDLE); } }
    else if (psm == 1 && st == ASK) { result = -2; go(IDLE); }
  }
  void lost() { if (st != IDLE && !result) result = -3; go(IDLE); }
  void data(uint16_t psm, const uint8_t *d, int n) {
    if (psm == 1) {
      if (st != ASK) return;
      for (int k = 0; k + 5 <= n && !chan; k++)  // ... RFCOMM (0003), channel
        if (d[k] == 0x19 && d[k + 1] == 0 && d[k + 2] == 3 && d[k + 3] == 0x08) chan = d[k + 4];
      shut(1);
      if (chan < 1 || chan > 30) { if (log) log("no headset service in the answer", d[0]); chan = 0; end(-4); return; }
      if (log) log("headset service on channel", chan);
      go(RF_OPEN);
      if (!open(3)) end(-5);
      return;
    }
    if (n < 4) return;
    tr(d[1], d[0] >> 2, d[2] >> 1);
    const int dl = d[0] >> 2;
    const uint8_t c = d[1];
    int l = d[2] >> 1, o = 3;
    if (!(d[2] & 1)) { l |= d[3] << 7; o = 4; }
    const bool uih = (c & 0xEF) == 0xEF;
    if (uih && (c & 0x10) && dl) { txCr += d[o]; o++; flush(); }
    if (o + l + 1 > n) return;
    d += o;
    switch (c & 0xEF) {
      case 0x63:  // yes
        if (st == RF_MUX && dl == 0) {
          go(RF_PN);
          const uint8_t p[10] = {0x83, 0x11, (uint8_t)(chan << 1), 0xF0, 7, 0, 127, 0, 0, 7};
          frame(0, 0xEF, p, 10, true);
        } else if (st == RF_CHAN && dl == chan << 1) {
          const uint8_t m[4] = {0xE3, 0x05, (uint8_t)(chan << 3 | 3), 0x8D};
          frame(0, 0xEF, m, 4, true);
          go(GREET);
          step = 0;
          heardAny = false;
          at("AT+BRSF=24");  // voice recognition, volume
        }
        break;
      case 0x0F: case 0x1F: if (log) log("refused, step", (int)st); end(-6); break;
      case 0x43: frame(dl, 0x73, nullptr, 0, false); if (st < LEAVE) { if (!result) result = -7; } go(SHUT); break;
      case 0xEF: if (dl == 0) mux(d, l); else if (dl == chan << 1) text(d, l); break;
      default: break;
    }
  }

 private:
  int64_t now = 0, t0 = 0;
  int chan = 0, txCr = 0, owe = 0, step = 0, lineN = 0, asmN = 0;
  bool bvra = false, said = false, mscIn = false, mscOut = false, heardAny = false;
  int again = 0, callAt = -1, setupAt = -1;
  bool press = true, inCall = false;
  char pend[48] = "";
  void tr(int c, int dl, int l) {
    char b[16];
    snprintf(b, sizeof(b), "%02X.%d.%d ", c & 0xFF, dl, l);
    if (strlen(trace) + strlen(b) < sizeof(trace)) strcat(trace, b);
  }
  char line[160];
  void go(St s) { st = s; t0 = now; }
  void end(int r) {
    if (!result) result = r;
    if (log) log("ended", r);
    const bool sdp = st == ASK, rf = st >= RF_OPEN;
    go(IDLE);
    if (sdp) shut(1);
    if (rf) shut(3);
  }
  void leave() { go(LEAVE); at("AT+BVRA=0"); }
  static uint8_t fcs(const uint8_t *p, int n) {
    uint8_t f = 0xFF;
    while (n--) { f ^= *p++; for (int k = 0; k < 8; k++) f = f & 1 ? f >> 1 ^ 0xE0 : f >> 1; }
    return 0xFF - f;
  }
  // ctrl with its P/F bit; cmd = we ask (we began the session)
  void frame(int dl, uint8_t ctrl, const uint8_t *d, int n, bool cmd, int credit = 0) {
    uint8_t b[140];
    int w = 0;
    const bool uih = (ctrl & 0xEF) == 0xEF;
    b[w++] = (uint8_t)(dl << 2 | (cmd ? 2 : 0) | 1);
    b[w++] = credit ? ctrl | 0x10 : ctrl;
    b[w++] = (uint8_t)(n << 1 | 1);
    const uint8_t f = fcs(b, uih ? 2 : 3);
    if (credit) b[w++] = (uint8_t)credit;
    if (n) memcpy(b + w, d, n);
    w += n;
    b[w++] = f;
    send(3, b, w);
  }
  // Commands wait until both sides have told their line signals and the iPhone has room:
  // what came before that was not heard (nonchan 2026-12-25, no answer to the greeting).
  void at(const char *s) { snprintf(pend, sizeof(pend), "%s", s); flush(); }
  void flush() {
    if (!pend[0]) return;
    const bool ready = (mscIn && mscOut && txCr > 0) || (st == GREET && now - t0 > 1200) || st == LEAVE;
    if (!ready) return;
    char b[50];
    const int n = snprintf(b, sizeof(b), "%s\r", pend);
    pend[0] = 0;
    if (txCr > 0) txCr--;
    frame(chan << 1, 0xEF, (const uint8_t *)b, n, true);
  }
  void mux(const uint8_t *d, int n) {
    if (n < 2) return;
    const uint8_t t = d[0] & 0xFD;
    const bool cmd = d[0] & 2;
    if (t == 0x81 && !cmd && n >= 10 && st == RF_PN) {
      txCr = d[9];
      go(RF_CHAN);
      frame(chan << 1, 0x3F, nullptr, 0, true);
    } else if (cmd && n <= 64) {  // its line signals and questions: the same back as the answer
      uint8_t r[64];
      memcpy(r, d, n);
      r[0] = t;
      frame(0, 0xEF, r, n, true);
      if (t == 0xE1) { mscIn = true; flush(); }
    } else if (t == 0xE1) {
      mscOut = true;
      flush();
    }
  }
  void text(const uint8_t *d, int n) {
    if (n) heardAny = true;
    if (n && ++owe >= 3) { frame(chan << 1, 0xEF, nullptr, 0, true, owe); owe = 0; }
    for (int k = 0; k < n; k++) {
      if (d[k] == '\r' || d[k] == '\n') { line[lineN] = 0; if (lineN) said_(line); lineN = 0; if (st == IDLE) return; }
      else if (lineN < (int)sizeof(line) - 1) line[lineN++] = (char)d[k];
    }
  }
  // "+CIND: ("service",(0,1)),("call",(0,1)),..." names the places, "+CIND: 1,0,0,..." fills them
  void cind(const char *s) {
    if (strchr(s, '"')) {
      int k = 0;
      for (const char *q = strchr(s, '"'); q; k++) {
        const char *e = strchr(q + 1, '"');
        if (!e) break;
        if (e - q == 5 && !strncmp(q, "\"call\"", 6)) callAt = k;
        if (e - q == 10 && !strncmp(q, "\"callsetup\"", 11)) setupAt = k;
        q = strchr(e + 1, '"');
      }
    } else if (callAt >= 0) {
      int k = 0;
      for (const char *q = strchr(s, ':'); q; q = strchr(q + 1, ','), k++)
        if (k == callAt || k == setupAt) { const char *v = q + 1; while (*v == ' ') v++; if (*v > '0' && *v <= '9') inCall = true; }
    }
  }
  void said_(const char *s) {
    if (st == GREET && !strncmp(s, "+CIND:", 6)) cind(s);
    if (st == GREET && log && (!strncmp(s, "+BRSF", 5) || !strcmp(s, "OK") || !strcmp(s, "ERROR") || !strncmp(s, "+APLSIRI", 8))) { char m[40]; snprintf(m, sizeof(m), "heard %.20s, step", s); log(m, step); t0 = now; }
    const bool ok = !strcmp(s, "OK"), no = !strcmp(s, "ERROR") || !strncmp(s, "+CME", 4);
    if ((st == SIRI || st == LEAVE) && log) { char m[32]; snprintf(m, sizeof(m), "it says %.12s, ms", s); log(m, (int)(now - t0)); }
    if (!strncmp(s, "+BVRA:", 6) && st == SIRI) {
      const bool on = strchr(s, '1') != nullptr;
      if (log) log(on ? "Siri is there" : "Siri is through", 0);
      if (on) { bvra = true; result = 1; } else if (said) go(LEAVE);
      return;
    }
    if (st == GREET && (ok || no)) {
      if (no && step < 3) { if (log) log("greeting refused, step", step); end(-8); return; }
      static const char *const NEXT[5] = {"AT+CIND=?", "AT+CIND?", "AT+CMER=3,0,0,1", "AT+XAPL=0000-0000-0100,0", "AT+APLSIRI?"};
      if (step < 5) at(NEXT[step++]);
      else if (press && inCall) { if (log) log("a call is going on: not now", 0); result = -12; go(LEAVE); }
      else { if (log) log("greeting done", 0); go(SIRI); }
      return;
    }
    if (st == SIRI && said && !bvra && (ok || no)) {
      bvra = true;
      if (log) log(ok ? "Siri button taken" : "Siri button refused", 0);
      result = ok ? 1 : -10;
      if (no) leave();
    }
  }
};
