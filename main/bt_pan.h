// The small part of classic Bluetooth the hotspot needs, written for this
// project from the public specifications: pairing with one iPhone (number
// comparison), L2CAP, a one-record SDP answer, and a BNEP link to the phone's
// network access point ("Bluetooth tethering"). No ESP-IDF here: the USB side
// (bluetti_dongle.cpp) moves the bytes, scripts/test_pan.cpp runs it on a PC.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum PanSt { PAN_IDLE = 0, PAN_CALLING, PAN_SECURING, PAN_OPENING, PAN_UP };

class PanCore {
 public:
  // ---- given by the owner ----
  void (*sendCmd)(uint16_t op, const uint8_t *p, int n) = nullptr;         // only when cmdFree()
  bool (*sendAcl)(const uint8_t *pkt, int n) = nullptr;                    // whole HCI ACL packet; false = busy, try again
  void (*saveKey)(const uint8_t mac[6], const uint8_t key[16]) = nullptr;  // a new pairing
  void (*log)(const char *what, int v) = nullptr;
  void (*onFrame)(const uint8_t *eth14, const uint8_t *d, int n) = nullptr;  // from the iPhone, for the IP stack
  // other services on this link (bt_hfp.h): channels we open besides the network one
  void (*extReady)(uint16_t psm) = nullptr;
  void (*extData)(uint16_t psm, const uint8_t *d, int n) = nullptr;
  void (*extClosed)(uint16_t psm) = nullptr;
  bool probe = false;         // is the phone's sharing on? Its net is asked for although noNet, and let go again
  int ups = 0;                // how often the net came up during that
  static const int CLOSES = 12;  // so many times closed at once: the sharing is off (on: 4 at most in all logs)
  bool noNet = false;         // a hands-free device only: never asks for the phone's net, offers no other service
  bool scoTake = true;        // ... but not before Siri was called (a call's sound is not ours)
  bool scoYes = false;        // take the sound link the iPhone opens
  void (*onSco)(int status, uint16_t handle, uint8_t air) = nullptr;  // status -1: it ended
  // ---- set before start ----
  uint8_t own[6] = {0};   // as in HCI (lowest byte first)
  uint8_t peer[6] = {0}, key[16] = {0};
  bool have = false;
  int aclLen = 1021, aclNum = 4;  // the controller's buffers
  int credits = 4;
  // ---- to read ----
  PanSt st = PAN_IDLE;
  bool pairing = false;       // window open
  bool ask = false;           // a number waits for the person's yes
  uint32_t number = 0;
  int lastErr = 0;            // HCI status, or 0x1000 + L2CAP result, 0x2000 + BNEP result, 0x3000 = no answer in time
  bool keyLost = false;       // the iPhone does not know us any more: pair again
  uint32_t rxFrames = 0, arpAnswers = 0;
  // phones heard while the pairing window is open (their Bluetooth page is open)
  struct Phone { uint8_t mac[6], psrm, asked; uint16_t clk; char name[32]; } ph[4];
  int nph = 0;
  unsigned phSig = 0;
  int64_t upSince = 0;
  int lastUpSec = -1;         // how long the last link was up (-1 = never)
  uint8_t ip[4] = {0, 0, 0, 0}, gw[4] = {0, 0, 0, 0};  // given by the iPhone (DHCP)
  uint32_t pings = 0, pongs = 0;
  // Resting link (sniff): both sides meet only every sniffIv x 0.625 ms, 0 = awake.
  // Asked for while the net goes over the Wi-Fi; the iPhone may refuse.
  int sniffIv = 0, sniffErr = 0;
  // How the link is (the Bluetooth speed test)
  int role = -1, rssi = 127, lq = -1;  // 0 = we lead; rssi 0 = just right, below: weak
  uint16_t ptype = 0xCC18;                         // packets allowed: all sizes, up to 3 Mbps
  void askLink() {
    if (st != PAN_UP) return;
    const uint8_t h[2] = {(uint8_t)handle, (uint8_t)(handle >> 8)};
    cmd(0x0809, h, 2); cmd(0x1405, h, 2); cmd(0x1403, h, 2);
  }
  void setSniff(bool on) { if (on != wantSniff) { wantSniff = on; sniffAt = 0; sniffErr = 0; } }
  // What went over the link, in short, for the log and the screen: "0.4>s2" is
  // 0.4 s after the call, sent, signalling code 2. s signalling, q service
  // question, b BNEP control, d DHCP, a ARP, i ping, e other Ethernet, c closed.
  char trace[320] = "";

  void reset() {
    st = PAN_IDLE; pairing = ask = keyLost = want = false;
    handle = 0xFFFF; enc = false; qh = qt = 0; waitOp = 0; ah = at = 0; asmN = 0;
    lastErr = 0; now = t0 = nextTry = 0; tries = 0;
    inq = picked = false; naming = -1; nph = 0; nextInq = 0;
    memset(ch, 0, sizeof(ch));
  }
  void setPairing(bool on) {
    // The Tab5 starts the pairing, as a computer does. Started from the iPhone's
    // own list it is refused ("not supported"): the iPhone then insists on a
    // headset, a keyboard or the like.
    if (pairing && !on) {
      if (ask) answer(false);
      if (inq) cmd(0x0402, nullptr, 0);
      inq = false;
    }
    pairing = on;
    if (on) { nph = 0; phSig++; nextInq = now; naming = -1; }
  }
  void pick(int k) {  // pair with that one
    if (!pairing || k < 0 || k >= nph || st != PAN_IDLE || handle != 0xFFFF) return;
    if (inq) { cmd(0x0402, nullptr, 0); inq = false; }
    picked = true;
    lastErr = 0;
    call(ph[k].mac, ph[k].psrm, ph[k].clk);
  }
  void setWant(bool on) {
    if (want == on) return;
    want = on;
    tries = 0;
    nextTry = now;
    if (!on && handle != 0xFFFF) hangup();
  }
  bool wanted() const { return want; }
  void answer(bool yes) {
    if (!ask) return;
    ask = false;
    cmd(yes ? 0x042C : 0x042D, askMac, 6);
  }
  // One Ethernet frame (with its 14-byte head) to the iPhone. False: no room now.
  bool sendFrame(const uint8_t *f, int n) {
    if (st != PAN_UP || n < 14 || n > 1514) return true;  // nowhere to send it: gone
    Ch *c = pan();
    if (!c) return true;
    const int total = n + 1, first = aclLen - 4 < 1020 ? aclLen - 4 : 1020;  // BNEP type byte in front
    const int freeQ = (ah - at - 1 + 12) % 12;
    if (freeQ < 1 + (total > first ? 1 : 0) + 2) return false;  // two places stay free for signalling
    Out *o = &aq[at];
    int k = total < first ? total : first;
    head(*o, 0x20, k + 4);
    o->d[4] = (uint8_t)total; o->d[5] = (uint8_t)(total >> 8);
    o->d[6] = (uint8_t)c->far; o->d[7] = (uint8_t)(c->far >> 8);
    o->d[8] = 0;
    memcpy(o->d + 9, f, k - 1);
    o->n = (uint16_t)(k + 8);
    at = (at + 1) % 12;
    int done = k - 1;
    while (done < n) {
      o = &aq[at];
      k = n - done < first ? n - done : first;
      head(*o, 0x10, k);
      memcpy(o->d + 4, f + done, k);
      o->n = (uint16_t)(k + 4);
      at = (at + 1) % 12;
      done += k;
    }
    pumpAcl();
    return true;
  }
  void kick() { pumpAcl(); }
  // A headset's button needs only the link, not the phone's net (its hotspot may be switched
  // off): while held, the link stays without the net, and the net is asked for afterwards.
  void setRush(bool on) {  // call again at once
    if (on && !rush && nextTry > now) nextTry = now;
    rush = on;
  }
  bool rush = false;
  void setHold(bool on) {
    if (on == hold) return;
    hold = on;
    if (on) {
      tries = 0;
      if (nextTry > now) nextTry = now;
      reAt = 0;
    } else if (noNet) {  // done: let go
      nextTry = now + 5000;
      if (st == PAN_OPENING && handle != 0xFFFF) { st = PAN_IDLE; hangup(); }
    } else if (st == PAN_OPENING && handle != 0xFFFF) {
      t0 = now;
      reopens = 0;
      if (!pan()) reAt = now + 300;
    }
  }
  void setProbe(bool on) {
    if (on == probe) return;
    probe = on;
    reopens = 0;
    if (on) { ups = 0; tries = 0; lastErr = 0; nextTry = now; return; }
    nextTry = now + 3000;
    reAt = 0;
    if (handle != 0xFFFF) { st = PAN_IDLE; hangup(); }
  }
  bool sideReady() const { return hold && enc && handle != 0xFFFF && st == PAN_OPENING && now - t0 > 300; }
  bool linked() const { return enc && handle != 0xFFFF && (st == PAN_UP || (hold && st == PAN_OPENING)); }
  // the sound link from our side: 8 kHz, 16 bit to the dongle, CVSD on the air. how: 0 with repeats, 1 any kind
  void scoOpen(int how) {
    if (!linked() || sco != 0xFFFF) return;
    uint8_t q[17] = {(uint8_t)handle, (uint8_t)(handle >> 8), 0x40, 0x1F, 0, 0, 0x40, 0x1F, 0, 0, 0x0A, 0x00, 0x60, 0x00, 0x01, 0x88, 0x03};
    if (how) { q[10] = q[11] = 0xFF; q[14] = 0xFF; q[15] = 0xC7; q[16] = 0x03; }
    cmd(0x0428, q, 17);
  }
  void scoShut() {
    if (sco == 0xFFFF) return;
    const uint8_t p[3] = {(uint8_t)sco, (uint8_t)(sco >> 8), 0x13};
    cmd(0x0406, p, 3);
  }
  uint16_t scoHandle() const { return sco; }
  bool extOpen(uint16_t psm) {
    if (!linked()) return false;
    Ch *c = newCh(psm);
    if (!c) return false;
    c->weAsked = true;
    uint8_t d[4] = {(uint8_t)psm, (uint8_t)(psm >> 8), (uint8_t)c->cid, (uint8_t)(c->cid >> 8)};
    sig(0x02, nid(), d, 4);
    return true;
  }
  void extSend(uint16_t psm, const uint8_t *d, int n) { if (Ch *c = ext(psm)) l2send(c->far, d, n); }
  void extShut(uint16_t psm) {
    Ch *c = ext(psm);
    if (!c) return;
    uint8_t d[4] = {(uint8_t)c->far, (uint8_t)(c->far >> 8), (uint8_t)c->cid, (uint8_t)(c->cid >> 8)};
    if (c->far) sig(0x06, nid(), d, 4);
    c->used = false;
  }
  bool cmdFree() const { return waitOp == 0; }

  // ---- once in a while ----
  void tick(int64_t ms) {
    now = ms;
    if (waitOp && now - cmdAt > 3000) waitOp = 0;  // lost answer: go on
    pumpCmd();
    pumpAcl();
    if (handle == 0xFFFF && st == PAN_IDLE && want && have && !keyLost && !pairing && now >= nextTry) {
      call(peer, 1, 0);
    }
    if (pairing && st == PAN_IDLE && handle == 0xFFFF && !inq && now >= nextInq) {
      // first the names that did not come with the answer, then listen again
      if (naming >= 0 && now - nameAt > 8000) naming = -1;
      if (naming < 0) {
        for (int k = 0; k < nph && naming < 0; k++)
          if (!ph[k].name[0] && ph[k].asked < 2) {
            ph[k].asked++;
            naming = k;
            nameAt = now;
            uint8_t p[10];
            memcpy(p, ph[k].mac, 6);
            p[6] = ph[k].psrm; p[7] = 0; p[8] = (uint8_t)ph[k].clk; p[9] = (uint8_t)(ph[k].clk >> 8 | 0x80);
            cmd(0x0419, p, 10);
          }
        if (naming < 0) {
          static const uint8_t P[5] = {0x33, 0x8B, 0x9E, 4, 0};  // everybody, 5 s
          inq = true;
          inqAt = now;
          cmd(0x0401, P, 5);
        }
      }
    }
    if (inq && now - inqAt > 9000) inq = false;
    if (reAt && now >= reAt) {
      reAt = 0;
      if (st == PAN_OPENING && handle != 0xFFFF && (!noNet || probe)) openPan();
    }
    if (openAt && now >= openAt) {
      openAt = 0;
      if (handle != 0xFFFF && want && st == PAN_IDLE) secureOrOpen();
    }
    if (st != PAN_IDLE && st != PAN_UP && !(hold && st == PAN_OPENING) && now - t0 > (picked && st == PAN_SECURING ? 60000 : 20000)) fail(0x3000);  // comparing numbers takes a while
    sniffStep();
    if (st == PAN_UP) {
      if (dSt != 3 && now >= dAt) dhcpSend();  // ask for an address like any guest does
      else if (dSt == 3 && now >= dRenew) dhcpStart();
      if (now - arpAt > (gwKnown ? 30000 : 15000)) {  // signs of life: the iPhone drops a silent guest
        arpAt = now;
        if (dSt == 3 && gwKnown) ping(); else arp();
      }
    }
  }

  // ---- HCI event: code, length, parameters ----
  void onEvent(const uint8_t *e) {
    const int len = e[1];
    const uint8_t *p = e + 2;
    switch (e[0]) {
      case 0x0E:
        if (len >= 7 && !p[3] && (le16(p + 4) & 0x0FFF) == handle) {  // how the link is
          const uint16_t op = le16(p + 1);
          if (op == 0x0809) role = p[6];
          else if (op == 0x1405) rssi = (int8_t)p[6];
          else if (op == 0x1403) lq = p[6];
        }
        if (len >= 3) cmdDone(le16(p + 1));
        break;
      case 0x12: if (len >= 8 && !p[0] && !memcmp(p + 1, mac, 6)) role = p[7]; break;             // the roles changed
      case 0x1D: if (len >= 5 && !p[0] && (le16(p + 1) & 0x0FFF) == handle) ptype = le16(p + 3); break;  // other packets
      case 0x0F:
        if (len >= 4) {
          const uint16_t op = le16(p + 2);
          cmdDone(op);
          if (p[0] && op == 0x0428 && onSco) onSco(p[0], 0, 0);
          if (p[0] && op == 0x0405) { st = PAN_IDLE; picked = false; later(p[0]); }
          if (p[0] && op == 0x0401) { inq = false; nextInq = now + 2000; }
          if (p[0] && op == 0x0419) naming = -1;
          if (p[0] && op == 0x0803) { sniffErr = p[0]; if (log) log("rest not taken", p[0]); }
        }
        break;
      case 0x13:  // packets sent on
        if (len >= 1 && len >= 1 + p[0] * 4)
          for (int k = 0; k < p[0]; k++) if ((le16(p + 1 + k * 4) & 0x0FFF) == handle) credits += le16(p + 1 + k * 4 + 2);  // not those of the BLE links
        pumpAcl();
        break;
      case 0x01: inq = false; nextInq = now + 300; break;  // listened
      case 0x02:
        if (len >= 1 && len >= 1 + p[0] * 14)
          for (int k = 0, c = p[0]; k < c; k++) heard(p + 1 + k * 6, p[1 + c * 6 + k], p + 1 + c * 9 + k * 3, le16(p + 1 + c * 12 + k * 2), nullptr, 0);
        break;
      case 0x22:
        if (len >= 1 && len >= 1 + p[0] * 14)
          for (int k = 0, c = p[0]; k < c; k++) heard(p + 1 + k * 6, p[1 + c * 6 + k], p + 1 + c * 8 + k * 3, le16(p + 1 + c * 11 + k * 2), nullptr, 0);
        break;
      case 0x2F:
        if (len >= 15) heard(p + 1, p[7], p + 9, le16(p + 12), p + 15, len - 15);
        break;
      case 0x07:  // a name
        naming = -1;
        if (len >= 8 && !p[0])
          for (int k = 0; k < nph; k++)
            if (!memcmp(ph[k].mac, p + 1, 6)) setName(k, p + 7, len - 7);
        break;
      case 0x04:  // somebody calls
        if (len >= 10 && p[9] != 1) {  // the sound link of a headset: 8 kHz, plain
          note("sound link asked for, kind", p[9]);
          if (scoYes && scoTake && !memcmp(p, mac, 6) && handle != 0xFFFF) {
            uint8_t q[21] = {0, 0, 0, 0, 0, 0, 0x40, 0x1F, 0, 0, 0x40, 0x1F, 0, 0, 0xFF, 0xFF, 0x60, 0x00, 0xFF, 0xBF, 0x03};
            memcpy(q, p, 6);
            cmd(0x0429, q, 21);
          } else {
            uint8_t q[7];
            memcpy(q, p, 6);
            q[6] = 0x0D;
            cmd(0x042A, q, 7);
          }
          break;
        }
        if (len >= 10) {
          uint8_t q[7];
          memcpy(q, p, 6);
          const bool ok = p[9] == 1 && handle == 0xFFFF && st == PAN_IDLE && !pairing && have && !memcmp(p, peer, 6);
          q[6] = ok ? 1 : 0x0F;
          cmd(ok ? 0x0409 : 0x040A, q, 7);
        }
        break;
      case 0x03:  // connected
        if (len < 11) break;
        if (p[0]) { if (st == PAN_CALLING) { st = PAN_IDLE; picked = false; later(p[0]); } break; }
        if (p[9] != 1) break;
        handle = le16(p + 1) & 0x0FFF;
        memcpy(mac, p + 3, 6);
        enc = justPaired = false;
        sniffIv = 0; sniffAt = 0;
        role = lq = -1; rssi = 127; ptype = 0xCC18;
        credits = aclNum;  // one link only: all buffers are free again
        note("link", 0);
        if (st == PAN_CALLING && !want && !picked) { st = PAN_IDLE; hangup(); }  // no longer wanted
        else if (st == PAN_CALLING) secureOrOpen();
        else if (want && have && !memcmp(mac, peer, 6)) openAt = now + 2500;
        break;
      case 0x14:  // resting or awake now
        if (len >= 6 && (le16(p + 1) & 0x0FFF) == handle) {
          if (p[0]) sniffErr = p[0];
          else { sniffIv = p[3] == 2 ? le16(p + 4) : 0; sniffErr = 0; }
          if (log) log(p[0] ? "rest refused" : sniffIv ? "resting, slots" : "awake", p[0] ? p[0] : sniffIv);
        }
        break;
      case 0x05:
        if (len >= 4 && (le16(p + 1) & 0x0FFF) == handle) down(p[3]);
        else if (len >= 4 && (le16(p + 1) & 0x0FFF) == sco) { sco = 0xFFFF; if (onSco) onSco(-1, 0, 0); }
        break;
      case 0x2C:  // the sound link
        if (len < 17 || memcmp(p + 3, mac, 6)) break;
        if (!p[0]) sco = le16(p + 1) & 0x0FFF;
        if (onSco) onSco(p[0], le16(p + 1) & 0x0FFF, p[16]);
        break;
      case 0x17: {  // link key wanted
        uint8_t q[22];
        memcpy(q, p, 6);
        if (have && !keyLost && !picked && !memcmp(p, peer, 6)) { memcpy(q + 6, key, 16); cmd(0x040B, q, 22); }
        else cmd(0x040C, q, 6);
        break;
      }
      case 0x16: cmd(0x040E, p, 6); break;  // old PIN pairing: no
      case 0x31: {  // which keys / screen do you have
        uint8_t q[9];
        memcpy(q, p, 6);
        if (pairing) { q[6] = 1; q[7] = 0; q[8] = 5; cmd(0x042B, q, 9); }  // screen and yes/no, bonding, protected
        else { q[6] = 0x18; cmd(0x0434, q, 7); }
        break;
      }
      case 0x33:  // compare the number
        memcpy(askMac, p, 6);
        if (pairing) { number = le16(p + 6) | (uint32_t)le16(p + 8) << 16; ask = true; }
        else cmd(0x042D, askMac, 6);
        break;
      case 0x34: cmd(0x042F, p, 6); break;  // passkey entry: no
      case 0x36:
        ask = false;
        if (p[0]) { lastErr = p[0]; note("pairing refused", p[0]); }
        break;
      case 0x18:  // the new key
        if (len >= 23 && (pairing || (have && !memcmp(p, peer, 6)))) {
          memcpy(peer, p, 6);
          memcpy(key, p + 6, 16);
          have = true;
          keyLost = false;
          if (saveKey) saveKey(peer, key);
          if (pairing) setPairing(false);  // the link goes on by itself: authenticated, encrypted, opened
          note("paired", p[22]);
        }
        break;
      case 0x06:  // authenticated
        if (len < 3 || (le16(p + 1) & 0x0FFF) != handle) break;
        if (p[0]) {
          if (p[0] == 0x05 || p[0] == 0x06) keyLost = true;
          fail(p[0]);
        } else if (!enc) {
          uint8_t q[3] = {(uint8_t)handle, (uint8_t)(handle >> 8), 1};
          cmd(0x0413, q, 3);
        }
        break;
      case 0x08:  // encryption
        if (len < 4 || (le16(p + 1) & 0x0FFF) != handle) break;
        enc = !p[0] && p[3];
        if (st == PAN_SECURING) { if (enc) goNet(); else fail(p[0] ? p[0] : 0x25); }
        break;
    }
  }

  // ---- one HCI ACL packet: header (4) and data ----
  void onAcl(const uint8_t *a, int n) {
    if (n < 4 || (le16(a) & 0x0FFF) != handle) return;
    const int pb = a[1] >> 4 & 3;
    a += 4; n -= 4;
    if (pb != 1) asmN = 0;            // a new L2CAP packet
    else if (asmN == 0) return;       // its start got lost
    if (asmN + n > (int)sizeof(asmB)) { asmN = 0; return; }
    memcpy(asmB + asmN, a, n);
    asmN += n;
    if (asmN < 4) return;
    const int want_ = le16(asmB) + 4;
    if (asmN < want_) return;
    asmN = 0;
    l2(le16(asmB + 2), asmB + 4, want_ - 4);
  }

 private:
  struct Ch { bool used, weAsked, cfgIn, cfgOut; uint16_t cid, far, psm, mtu; };
  Ch ch[6];
  uint16_t sco = 0xFFFF;
  Ch *ext(uint16_t psm) { for (auto &k : ch) if (k.used && k.weAsked && k.psm == psm && psm != 0x000F) return &k; return nullptr; }
  bool want = false, enc = false, justPaired = false, hold = false;
  uint16_t handle = 0xFFFF;
  bool wantSniff = false;
  int64_t sniffAt = 0;
  void sniffStep() {
    if (st != PAN_UP || handle == 0xFFFF || wantSniff == (sniffIv > 0) || now < sniffAt || now - upSince < 3000) return;
    sniffAt = now + 5000;
    const uint8_t h0 = (uint8_t)handle, h1 = (uint8_t)(handle >> 8);
    if (wantSniff) { const uint8_t q[10] = {h0, h1, 0x20, 0x03, 0x90, 0x01, 4, 0, 1, 0}; cmd(0x0803, q, 10); }  // every 250 to 500 ms
    else { const uint8_t q[2] = {h0, h1}; cmd(0x0804, q, 2); }
  }
  uint8_t mac[6], askMac[6];
  int64_t now = 0, t0 = 0, nextTry = 0, cmdAt = 0, openAt = 0, arpAt = 0;
  bool inq = false, picked = false;
  int naming = -1, reopens = 0;
  int64_t reAt = 0;
  int64_t nextInq = 0, inqAt = 0, nameAt = 0;
  int tries = 0;
  struct Cmd { uint16_t op; uint8_t n, p[24]; } q[12];
  int qh = 0, qt = 0;
  uint16_t waitOp = 0;
  struct Out { uint16_t n; uint8_t d[1028]; } aq[12];
  int ah = 0, at = 0;
  uint8_t asmB[1800];
  int asmN = 0;
  uint8_t sigId = 0;

  static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
  static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
  void note(const char *w, int v) { if (log && !probe) log(w, v); }  // a probe tells its outcome in one line
  void go(PanSt s) { st = s; t0 = now; }
  int64_t traceAt = 0;
  uint16_t lastE = 0;
  void tr(char dir, char kind, unsigned v, int v2 = -1) {
    char b[24];
    const unsigned ds = (unsigned)((now - traceAt) / 100);
    int l = snprintf(b, sizeof(b), "%u.%u%c%c%X", ds / 10, ds % 10, dir, kind, v);
    if (v2 >= 0) l += snprintf(b + l, sizeof(b) - l, ":%X", (unsigned)v2);
    b[l++] = ' '; b[l] = 0;
    const size_t t = strlen(trace);
    if (t + l < sizeof(trace)) memcpy(trace + t, b, l + 1);
  }
  void call(const uint8_t *m, uint8_t psrm, uint16_t clk) {
    go(PAN_CALLING);
    uint8_t p[13];
    memcpy(p, m, 6);
    memcpy(calling, m, 6);
    trace[0] = 0;
    traceAt = now;
    p[6] = 0x18; p[7] = 0xCC; p[8] = psrm; p[9] = 0;
    p[10] = (uint8_t)clk; p[11] = clk ? (uint8_t)(clk >> 8 | 0x80) : 0;
    p[12] = 1;
    cmd(0x0405, p, 13);
  }
  uint8_t calling[6] = {0};
  void setName(int k, const uint8_t *d, int n) {
    int i = 0;
    while (i < n && i < 31 && d[i]) { ph[k].name[i] = (char)d[i]; i++; }
    while (i > 0 && i == 31 && (ph[k].name[i - 1] & 0x80)) i--;  // no half character at the end
    ph[k].name[i] = 0;
    phSig++;
  }
  void heard(const uint8_t *m, uint8_t psrm, const uint8_t *cod, uint16_t clk, const uint8_t *x, int xn) {
    if (!pairing || (cod[1] & 0x1F) != 2) return;  // phones only
    int k = 0;
    while (k < nph && memcmp(ph[k].mac, m, 6)) k++;
    if (k == nph) {
      if (nph >= 4) return;
      memset(&ph[k], 0, sizeof(Phone));
      memcpy(ph[k].mac, m, 6);
      nph++;
      phSig++;
    }
    ph[k].psrm = psrm;
    ph[k].clk = clk & 0x7FFF;
    for (int o = 0; !ph[k].name[0] && o + 1 < xn && x[o]; o += 1 + x[o])
      if ((x[o + 1] == 8 || x[o + 1] == 9) && o + 1 + x[o] <= xn) setName(k, x + o + 2, x[o] - 1);
  }
  void cmd(uint16_t op, const uint8_t *p, int n) {
    if ((qt + 1) % 12 == qh) return;
    q[qt].op = op; q[qt].n = (uint8_t)n; memcpy(q[qt].p, p, n);
    qt = (qt + 1) % 12;
    pumpCmd();
  }
  void pumpCmd() {
    if (waitOp || qh == qt) return;
    const int k = qh;
    qh = (qh + 1) % 12;
    waitOp = q[k].op;
    cmdAt = now;
    sendCmd(q[k].op, q[k].p, q[k].n);
  }
  void cmdDone(uint16_t op) { if (op == waitOp) { waitOp = 0; pumpCmd(); } }
  void pumpAcl() {
    while (ah != at && credits > 0) {
      if (!sendAcl(aq[ah].d, aq[ah].n)) return;
      credits--;
      ah = (ah + 1) % 12;
    }
  }
  void later(int err) {
    lastErr = err;
    static const int S[5] = {2, 3, 5, 15, 30};
    nextTry = now + (rush ? 300 : S[tries > 4 ? 4 : tries] * 1000);
    if (tries < 5) tries++;
  }
  void hangup() {
    uint8_t p[3] = {(uint8_t)handle, (uint8_t)(handle >> 8), 0x13};
    cmd(0x0406, p, 3);
  }
  void fail(int err) {
    if (hold && enc && handle != 0xFFFF && err > 0x1000 && err != 0x3000) {
      note("no net now, the link stays", err);
      if (st == PAN_UP) lastUpSec = (int)((now - upSince) / 1000);
      lastErr = err;
      if (Ch *c = pan()) c->used = false;
      dSt = 0; gwKnown = false; lastE = 0;
      memset(ip, 0, 4);
      go(PAN_OPENING);
      return;
    }
    note("no link", err);
    if (st == PAN_UP) lastUpSec = (int)((now - upSince) / 1000);
    lastErr = err;
    if (handle != 0xFFFF) hangup();
    if (st == PAN_CALLING && handle == 0xFFFF) cmd(0x0408, calling, 6);
    st = PAN_IDLE;
    picked = false;
    later(err);
    // if the answer to the hang-up never comes, start clean
    if (err == 0x3000) handle = 0xFFFF;
  }
  void down(int reason) {
    note("link ended", reason);
    const bool wasUp = st == PAN_UP;
    tr('<', 'c', reason);
    if (wasUp) lastUpSec = (int)((now - upSince) / 1000);
    handle = 0xFFFF;
    enc = justPaired = picked = false;
    openAt = reAt = 0;
    reopens = 0;

    ah = at;
    asmN = 0;
    dSt = 0; gwKnown = false; lastE = 0;
    memset(ip, 0, 4);
    sco = 0xFFFF;
    memset(ch, 0, sizeof(ch));
    if (st != PAN_IDLE) {
      st = PAN_IDLE;
      if (wasUp) { tries = 0; }
      later(reason);
    }
  }
  void secureOrOpen() {
    if (enc) { goNet(); return; }
    go(PAN_SECURING);
    uint8_t p[2] = {(uint8_t)handle, (uint8_t)(handle >> 8)};
    cmd(0x0411, p, 2);
  }
  void head(Out &o, uint8_t pb, int len) {
    o.d[0] = (uint8_t)handle; o.d[1] = (uint8_t)(handle >> 8 | pb);
    o.d[2] = (uint8_t)len; o.d[3] = (uint8_t)(len >> 8);
  }
  // ---- L2CAP ----
  void l2send(uint16_t cid, const uint8_t *d, int n) {
    if ((at + 1) % 12 == ah || n + 8 > (int)sizeof(aq[0].d) || n + 4 > aclLen) return;
    Out &o = aq[at];
    o.d[0] = (uint8_t)handle; o.d[1] = (uint8_t)(handle >> 8 | 0x20);  // first part, may be dropped late
    o.d[2] = (uint8_t)(n + 4); o.d[3] = (uint8_t)((n + 4) >> 8);
    o.d[4] = (uint8_t)n; o.d[5] = (uint8_t)(n >> 8);
    o.d[6] = (uint8_t)cid; o.d[7] = (uint8_t)(cid >> 8);
    memcpy(o.d + 8, d, n);
    o.n = (uint16_t)(n + 8);
    at = (at + 1) % 12;
    pumpAcl();
  }
  void sig(uint8_t code, uint8_t id, const uint8_t *d, int n) {
    uint8_t b[64];
    b[0] = code; b[1] = id; b[2] = (uint8_t)n; b[3] = 0;
    memcpy(b + 4, d, n);
    tr('>', 's', code, code == 2 || code == 3 ? n >= 6 && code == 3 ? d[4] : d[0] : -1);
    l2send(1, b, n + 4);
  }
  uint8_t nid() { if (++sigId == 0) sigId = 1; return sigId; }
  Ch *byCid(uint16_t c) { for (auto &k : ch) if (k.used && k.cid == c) return &k; return nullptr; }
  Ch *newCh(uint16_t psm) {
    for (int k = 0; k < 6; k++)
      if (!ch[k].used) {
        memset(&ch[k], 0, sizeof(Ch));
        ch[k].used = true;
        ch[k].psm = psm;
        ch[k].cid = (uint16_t)(0x40 + k);
        ch[k].mtu = 672;
        return &ch[k];
      }
    return nullptr;
  }
  void goNet() { if ((hold || noNet) && !probe) go(PAN_OPENING); else openPan(); }
  void openPan() {
    go(PAN_OPENING);
    Ch *c = newCh(0x000F);
    if (!c) { fail(0x1FFF); return; }
    c->weAsked = true;
    uint8_t d[4] = {0x0F, 0, (uint8_t)c->cid, (uint8_t)(c->cid >> 8)};
    sig(0x02, nid(), d, 4);
  }
  void cfgReq(Ch *c) {
    uint8_t d[8] = {(uint8_t)c->far, (uint8_t)(c->far >> 8), 0, 0, 0x01, 2, 0x9B, 0x06};  // we take 1691 bytes
    sig(0x04, nid(), d, c->psm == 0x000F ? 8 : 4);
  }
  void chReady(Ch *c) {
    if (!c->cfgIn || !c->cfgOut) return;
    if (c->psm == 0x000F && c->weAsked) {
      static const uint8_t S[7] = {0x01, 0x01, 0x02, 0x11, 0x16, 0x11, 0x15};  // to its access point, as a user of it
      l2send(c->far, S, 7);
    } else if (c->weAsked && extReady) extReady(c->psm);
  }
  void l2(uint16_t cid, const uint8_t *d, int n) {
    if (cid == 1) {
      while (n >= 4) {
        const int l = le16(d + 2);
        if (l > n - 4) return;
        signal(d[0], d[1], d + 4, l);
        if (handle == 0xFFFF) return;
        d += 4 + l; n -= 4 + l;
      }
      return;
    }
    Ch *c = byCid(cid);
    if (!c) return;
    if (c->weAsked && c->psm != 0x000F) { if (extData) extData(c->psm, d, n); }
    else if (c->psm == 0x0001) sdp(c, d, n);
    else if (c->psm == 0x000F) bnep(c, d, n);
  }
  void signal(uint8_t code, uint8_t id, const uint8_t *d, int n) {
    tr('<', 's', code, code == 2 && n >= 2 ? d[0] : code == 3 && n >= 6 ? d[4] : code == 5 && n >= 6 ? d[4] : -1);
    switch (code) {
      case 0x02: {  // it opens a channel to us: only the service list
        if (n < 4) break;
        const uint16_t psm = le16(d), far = le16(d + 2);
        Ch *c = psm == 0x0001 ? newCh(psm) : nullptr;
        uint8_t r[8] = {0, 0, d[2], d[3], (uint8_t)(c ? 0 : psm == 1 ? 4 : 2), 0, 0, 0};
        if (c) { c->far = far; r[0] = (uint8_t)c->cid; r[1] = (uint8_t)(c->cid >> 8); }
        sig(0x03, id, r, 8);
        if (c) cfgReq(c);
        break;
      }
      case 0x03: {
        if (n < 8) break;
        Ch *c = byCid(le16(d + 2));
        const int res = le16(d + 4);
        if (!c || res == 1) break;  // 1 = wait
        if (res) {
          c->used = false;
          if (c->psm != 0x000F) { if (extClosed) extClosed(c->psm); }
          else if (st == PAN_OPENING) fail(0x1000 + res);
          break;
        }
        c->far = le16(d);
        cfgReq(c);
        break;
      }
      case 0x04: {
        if (n < 4) break;
        Ch *c = byCid(le16(d));
        if (!c) break;
        for (int k = 4; k + 2 <= n; k += 2 + d[k + 1])
          if ((d[k] & 0x7F) == 1 && d[k + 1] == 2 && k + 4 <= n) c->mtu = le16(d + k + 2);
        const bool more = d[2] & 1;
        uint8_t r[6] = {(uint8_t)c->far, (uint8_t)(c->far >> 8), (uint8_t)(more ? 1 : 0), 0, 0, 0};
        sig(0x05, id, r, 6);
        if (!more && !c->cfgIn) { c->cfgIn = true; chReady(c); }
        break;
      }
      case 0x05: {
        if (n < 6) break;
        Ch *c = byCid(le16(d));
        if (!c) break;
        const int res = le16(d + 4);
        if (res == 4) break;  // pending
        if (res) { if (c->psm == 0x000F) fail(0x1100 + res); break; }
        if (!c->cfgOut) { c->cfgOut = true; chReady(c); }
        break;
      }
      case 0x06: {
        if (n < 4) break;
        Ch *c = byCid(le16(d));
        sig(0x07, id, d, 4);
        if (c) {
          const bool pan = c->psm == 0x000F;
          c->used = false;
          if (!pan && c->weAsked && extClosed) extClosed(c->psm);
          if (pan && st != PAN_IDLE) {
            // An iPhone whose hotspot rested closes the first try within a second,
            // while it starts sharing: ask again on the same link, that takes it.
            if (dSt != 3 && reopens < (probe ? CLOSES : 8) && !hold) {
              reopens++;
              note("asking again", reopens);
              go(PAN_OPENING);
              reAt = now + 800;
              dSt = 0;
            } else {
              fail(0x2FFF);  // it closed the network link
            }
          }
        }
        break;
      }
      case 0x07: break;
      case 0x08: sig(0x09, id, d, n > 40 ? 40 : n); break;
      case 0x0A: {
        if (n < 2) break;
        const uint16_t t = le16(d);
        uint8_t r[12] = {d[0], d[1], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        if (t == 2) { r[4] = 0x80; sig(0x0B, id, r, 8); }       // fixed channels, nothing else
        else if (t == 3) { r[4] = 0x02; sig(0x0B, id, r, 12); }  // signalling only
        else { r[2] = 1; sig(0x0B, id, r, 4); }
        break;
      }
      case 0x01: case 0x09: case 0x0B: case 0x03 | 0x80: break;
      default: { uint8_t r[2] = {0, 0}; sig(0x01, id, r, 2); break; }
    }
  }
  // ---- SDP: one record, "network user" ----
  static bool hasUuid(const uint8_t *d, int n, bool hf = false) {  // does the search pattern hold only what our record has
    static const uint16_t PANU[] = {0x1115, 0x0100, 0x000F, 0x1002, 0x1115}, HF[] = {0x111E, 0x1203, 0x0100, 0x0003, 0x1002};
    const uint16_t *OURS = hf ? HF : PANU;
    if (n < 2) return false;
    int l, o;
    if (d[0] == 0x35) { l = d[1]; o = 2; }
    else if (d[0] == 0x36 && n >= 3) { l = be16(d + 1); o = 3; }
    else return false;
    if (o + l > n || l == 0) return false;
    for (int k = o; k < o + l;) {
      uint16_t u; int z;
      if (d[k] == 0x19) { z = 3; if (k + z > o + l) return false; u = be16(d + k + 1); }
      else if (d[k] == 0x1A) { z = 5; if (k + z > o + l) return false; if (be16(d + k + 1)) return false; u = be16(d + k + 3); }
      else if (d[k] == 0x1C) {
        static const uint8_t B[12] = {0, 0, 0x10, 0, 0x80, 0, 0, 0x80, 0x5F, 0x9B, 0x34, 0xFB};
        z = 17;
        if (k + z > o + l || be16(d + k + 1) || memcmp(d + k + 5, B, 12)) return false;
        u = be16(d + k + 3);
      } else return false;
      bool in = false;
      for (int i = 0; i < 5; i++) in |= OURS[i] == u;
      if (!in) return false;
      k += z;
    }
    return true;
  }
  static int seqLen(const uint8_t *d, int n) {
    if (n >= 2 && d[0] == 0x35) return 2 + d[1];
    if (n >= 3 && d[0] == 0x36) return 3 + be16(d + 1);
    return -1;
  }
  static bool wantsAttr(const uint8_t *d, int n, uint16_t id) {
    int l = seqLen(d, n);
    if (l < 0 || l > n) return false;
    for (int k = d[0] == 0x35 ? 2 : 3; k < l;) {
      if (d[k] == 0x09 && k + 3 <= l) { if (be16(d + k + 1) == id) return true; k += 3; }
      else if (d[k] == 0x0A && k + 5 <= l) { if (be16(d + k + 1) <= id && id <= be16(d + k + 3)) return true; k += 5; }
      else return false;
    }
    return false;
  }
  static int record(uint8_t *o, const uint8_t *ids, int n) {  // the wanted attributes as one sequence
    static const uint8_t A0[] = {0x0A, 0, 1, 0, 0};
    static const uint8_t A1[] = {0x35, 3, 0x19, 0x11, 0x15};
    static const uint8_t A4[] = {0x35, 24, 0x35, 6, 0x19, 0x01, 0x00, 0x09, 0x00, 0x0F, 0x35, 14, 0x19, 0x00, 0x0F, 0x09, 0x01, 0x00,
                                 0x35, 6, 0x09, 0x08, 0x00, 0x09, 0x08, 0x06};
    static const uint8_t A5[] = {0x35, 3, 0x19, 0x10, 0x02};
    static const uint8_t A9[] = {0x35, 8, 0x35, 6, 0x19, 0x11, 0x15, 0x09, 0x01, 0x00};
    static const uint8_t AN[] = {0x25, 12, 'D', 'i', 's', 'p', 'l', 'a', 'y', ' ', 'P', 'l', 'u', 's'};
    static const struct { uint16_t id; const uint8_t *d; uint8_t n; } R[] = {
        {0x0000, A0, sizeof(A0)}, {0x0001, A1, sizeof(A1)}, {0x0004, A4, sizeof(A4)},
        {0x0005, A5, sizeof(A5)}, {0x0009, A9, sizeof(A9)}, {0x0100, AN, sizeof(AN)}};
    int w = 2;
    for (auto &r : R)
      if (wantsAttr(ids, n, r.id)) {
        o[w++] = 0x09; o[w++] = (uint8_t)(r.id >> 8); o[w++] = (uint8_t)r.id;
        memcpy(o + w, r.d, r.n);
        w += r.n;
      }
    o[0] = 0x35; o[1] = (uint8_t)(w - 2);
    return w;
  }
  // While the headset part is in use (scoYes) also "hands-free", for whom asks for just that.
  bool asksHf(const uint8_t *d, int n) const {
    if (noNet) return hasUuid(d, n, true);
    if (!scoYes || n < 5 || d[0] != 0x35) return false;
    if (d[2] == 0x19) return be16(d + 3) == 0x111E;
    return (d[2] == 0x1A || d[2] == 0x1C) && n >= 7 && !be16(d + 3) && be16(d + 5) == 0x111E;
  }
  static int hfRecord(uint8_t *o, const uint8_t *ids, int n) {
    static const uint8_t A0[] = {0x0A, 0, 1, 0, 1}, A1[] = {0x35, 6, 0x19, 0x11, 0x1E, 0x19, 0x12, 0x03};
    static const uint8_t A4[] = {0x35, 12, 0x35, 3, 0x19, 0x01, 0x00, 0x35, 5, 0x19, 0x00, 0x03, 0x08, 1};
    static const uint8_t A9[] = {0x35, 8, 0x35, 6, 0x19, 0x11, 0x1E, 0x09, 0x01, 0x06}, AF[] = {0x09, 0x00, 0x18}, A5[] = {0x35, 3, 0x19, 0x10, 0x02};
    static const struct { uint16_t id; const uint8_t *d; uint8_t n; } R[] = {
        {0x0000, A0, sizeof(A0)}, {0x0001, A1, sizeof(A1)}, {0x0004, A4, sizeof(A4)}, {0x0005, A5, sizeof(A5)}, {0x0009, A9, sizeof(A9)}, {0x0311, AF, sizeof(AF)}};
    int w = 2;
    for (auto &r : R)
      if (wantsAttr(ids, n, r.id)) {
        o[w++] = 0x09; o[w++] = (uint8_t)(r.id >> 8); o[w++] = (uint8_t)r.id;
        memcpy(o + w, r.d, r.n);
        w += r.n;
      }
    o[0] = 0x35; o[1] = (uint8_t)(w - 2);
    return w;
  }
  void sdp(Ch *c, const uint8_t *d, int n) {
    if (n < 5) return;
    uint8_t o[200];
    const uint8_t pdu = d[0];
    tr('<', 'q', pdu);
    o[1] = d[1]; o[2] = d[2];
    const uint8_t *p = d + 5;
    int l = n - 5, w = 5;
    if (pdu == 0x02) {
      const bool hf = asksHf(p, l), hit = hf || (!noNet && hasUuid(p, l));
      o[0] = 0x03;
      o[w++] = 0; o[w++] = hit; o[w++] = 0; o[w++] = hit;
      if (hit) { o[w++] = 0; o[w++] = 1; o[w++] = 0; o[w++] = hf; }
      o[w++] = 0;
    } else if (pdu == 0x04 && l >= 6) {
      if (be16(p) == 1 && be16(p + 2) <= (scoYes || noNet ? 1 : 0)) {
        o[0] = 0x05;
        const int r = be16(p + 2) ? hfRecord(o + w + 2, p + 6, l - 6) : record(o + w + 2, p + 6, l - 6);
        o[w] = 0; o[w + 1] = (uint8_t)r;
        w += 2 + r;
        o[w++] = 0;
      } else { o[0] = 0x01; o[w++] = 0; o[w++] = 2; }
    } else if (pdu == 0x06) {
      const int sl = seqLen(p, l);
      if (sl < 0 || sl + 2 > l) { o[0] = 0x01; o[w++] = 0; o[w++] = 3; }
      else {
        o[0] = 0x07;
        int r = 0;
        if (asksHf(p, l)) r = hfRecord(o + w + 4, p + sl + 2, l - sl - 2);
        else if (!noNet && hasUuid(p, l)) r = record(o + w + 4, p + sl + 2, l - sl - 2);
        o[w] = 0; o[w + 1] = (uint8_t)(r + 2);
        o[w + 2] = 0x35; o[w + 3] = (uint8_t)r;
        w += 4 + r;
        o[w++] = 0;
      }
    } else { o[0] = 0x01; o[w++] = 0; o[w++] = 3; }
    o[3] = 0; o[4] = (uint8_t)(w - 5);
    l2send(c->far, o, w);
  }
  // ---- BNEP: Ethernet over the link ----
  void bnep(Ch *c, const uint8_t *d, int n) {
    if (n < 1) return;
    const uint8_t t = d[0] & 0x7F;
    if (t == 1) {
      if (n < 2) return;
      tr('<', 'b', d[1], n >= 4 ? be16(d + 2) : -1);
      if (d[1] == 0x02 && n >= 4) {  // answer to our request
        const int res = be16(d + 2);
        if (res) { fail(0x2000 + res); return; }
        if (st != PAN_UP) {
          go(PAN_UP);
          picked = false;
          tries = 0;
          lastErr = 0;
          upSince = now;
          ups++;
          arpAt = now;
          dhcpStart();
          note("up", 0);
        }
      } else if (d[1] == 0x03 || d[1] == 0x05) {  // filters: taken
        const uint8_t r[4] = {0x01, (uint8_t)(d[1] + 1), 0, 0};
        l2send(c->far, r, 4);
      } else if (d[1] == 0x01) {
        static const uint8_t r[4] = {0x01, 0x02, 0, 4};  // not the other way round
        l2send(c->far, r, 4);
      } else if (d[1] > 0x06) {
        const uint8_t r[3] = {0x01, 0x00, d[1]};
        l2send(c->far, r, 3);
      }
      return;
    }
    static const uint8_t H[5] = {15, 0, 3, 9, 9};
    if (t > 4) return;
    int h = H[t];
    if (n < h) return;
    rxFrames++;
    const uint16_t proto = be16(d + h - 2);
    if (d[0] & 0x80) for (bool m = true; m && h + 2 <= n;) { m = d[h] & 0x80; h += 2 + d[h + 1]; }
    if (h > n) return;
    if (proto != 0x0806 && proto != 0x0800 && proto != lastE) { lastE = proto; tr('<', 'e', proto); }
    if (proto == 0x0806 && n >= h + 28) arpIn(d + h);
    if (proto == 0x0800) ipIn(d + h, n - h);
    if (onFrame && st == PAN_UP && n > h) {
      uint8_t e[14];
      const uint8_t *src = t == 0 ? d + 7 : t == 3 ? d + 1 : nullptr, *dst = t == 0 || t == 4 ? d + 1 : nullptr;
      for (int k = 0; k < 6; k++) { e[k] = dst ? dst[k] : own[5 - k]; e[6 + k] = src ? src[k] : peer[5 - k]; }
      pb16(e + 12, proto);
      onFrame(e, d + h, n - h);
    }
  }
  // ---- just enough IP to be a normal guest: address (DHCP), ARP, ping ----
  uint8_t dSt = 0;  // 0 nothing, 1 asked, 2 took an offer, 3 have an address
  int dTry = 0;
  int64_t dAt = 0, dRenew = 0;
  uint32_t xid = 0;
  uint8_t offer[4], server[4], gwMac[6];
  bool gwKnown = false;
  static uint16_t sum(const uint8_t *d, int n) {
    uint32_t s = 0;
    for (int k = 0; k + 1 < n; k += 2) s += be16(d + k);
    if (n & 1) s += (uint32_t)d[n - 1] << 8;
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (uint16_t)~s;
  }
  static void pb16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
  Ch *pan() { for (auto &k : ch) if (k.used && k.psm == 0x000F) return &k; return nullptr; }
  void eth(uint8_t *f, int n, const uint8_t *to, uint16_t proto) {  // f: 15 bytes room in front
    Ch *c = pan();
    if (!c) return;
    f[0] = 0;
    if (to) memcpy(f + 1, to, 6); else memset(f + 1, 0xFF, 6);
    for (int k = 0; k < 6; k++) f[7 + k] = own[5 - k];
    pb16(f + 13, proto);
    l2send(c->far, f, 15 + n);
  }
  void ipHead(uint8_t *p, int len, uint8_t proto, const uint8_t *from, const uint8_t *to) {
    memset(p, 0, 20);
    p[0] = 0x45;
    pb16(p + 2, (uint16_t)len);
    pb16(p + 4, ++ipId);
    p[8] = 64; p[9] = proto;
    memcpy(p + 12, from, 4);
    memcpy(p + 16, to, 4);
    pb16(p + 10, sum(p, 20));
  }
  uint16_t ipId = 0;
  void dhcpStart() {
    dSt = 0; dTry = 0; dAt = now;
    gwKnown = false;
    xid = (uint32_t)now * 2654435761u ^ (uint32_t)own[0] << 24 ^ (uint32_t)own[1] << 8;
  }
  void dhcpSend() {
    uint8_t f[15 + 20 + 8 + 290];
    memset(f, 0, sizeof(f));
    if (dSt == 2 && dTry >= 3) { dSt = 0; dTry = 0; }  // the offer led nowhere: from the start
    const bool req = dSt == 2;
    uint8_t *b = f + 43;
    b[0] = 1; b[1] = 1; b[2] = 6;
    b[4] = (uint8_t)(xid >> 24); b[5] = (uint8_t)(xid >> 16); b[6] = (uint8_t)(xid >> 8); b[7] = (uint8_t)xid;
    for (int k = 0; k < 6; k++) b[28 + k] = own[5 - k];
    static const uint8_t M[4] = {0x63, 0x82, 0x53, 0x63};
    memcpy(b + 236, M, 4);
    uint8_t *o = b + 240;
    *o++ = 53; *o++ = 1; *o++ = req ? 3 : 1;
    if (req) {
      *o++ = 50; *o++ = 4; memcpy(o, offer, 4); o += 4;
      *o++ = 54; *o++ = 4; memcpy(o, server, 4); o += 4;
    }
    static const uint8_t T[] = {12, 11, 'D', 'i', 's', 'p', 'l', 'a', 'y', 'P', 'l', 'u', 's', 55, 4, 1, 3, 6, 51, 255};
    memcpy(o, T, sizeof(T));
    o += sizeof(T);
    int bl = (int)(o - b);
    if (bl < 290) bl = 290;  // some want no short ones
    static const uint8_t Z[4] = {0, 0, 0, 0}, A[4] = {255, 255, 255, 255};
    ipHead(f + 15, 28 + bl, 17, Z, A);
    pb16(f + 35, 68); pb16(f + 37, 67); pb16(f + 39, (uint16_t)(8 + bl));  // no UDP checksum: allowed
    eth(f, 28 + bl, nullptr, 0x0800);
    tr('>', 'd', req ? 3 : 1);
    if (!req) dSt = 1;
    dAt = now + (dTry < 20 ? 2000 : 10000);  // the iPhone answers once its own net is up
    dTry++;
  }
  void dhcpIn(const uint8_t *b, int n) {
    if (n < 244 || b[0] != 2 || dSt == 0 || dSt == 3) return;
    const uint32_t x = (uint32_t)be16(b + 4) << 16 | be16(b + 6);
    if (x != xid) return;
    uint8_t type = 0, r[4] = {0}, sv[4] = {0};
    uint32_t lease = 3600;
    for (int k = 240; k < n && b[k] != 255;) {
      if (b[k] == 0) { k++; continue; }
      if (k + 2 > n || k + 2 + b[k + 1] > n) break;
      const uint8_t *v = b + k + 2;
      if (b[k] == 53 && b[k + 1] >= 1) type = v[0];
      if (b[k] == 3 && b[k + 1] >= 4) memcpy(r, v, 4);
      if (b[k] == 54 && b[k + 1] >= 4) memcpy(sv, v, 4);
      if (b[k] == 51 && b[k + 1] >= 4) lease = (uint32_t)be16(v) << 16 | be16(v + 2);
      k += 2 + b[k + 1];
    }
    tr('<', 'd', type);
    if (type == 2 && dSt == 1) {
      memcpy(offer, b + 16, 4);
      memcpy(server, sv, 4);
      dSt = 2; dTry = 0; dAt = now;
    } else if (type == 5 && dSt == 2) {
      memcpy(ip, b + 16, 4);
      memcpy(gw, r[0] ? r : sv, 4);
      dSt = 3;
      reopens = 0;
      if (lease > 86400) lease = 86400;
      if (lease < 120) lease = 120;
      dRenew = now + (int64_t)lease * 500;
      note("address given", ip[3]);
      arp();
    } else if (type == 6) {
      dSt = 0; dTry = 0; dAt = now + 2000;
    }
  }
  void arpOut(int op, const uint8_t *toMac, const uint8_t *toIp) {
    uint8_t f[15 + 28];
    static const uint8_t H[7] = {0, 1, 8, 0, 6, 4, 0};
    memcpy(f + 15, H, 7);
    f[22] = (uint8_t)op;
    for (int k = 0; k < 6; k++) f[23 + k] = own[5 - k];
    memcpy(f + 29, ip, 4);
    if (toMac) memcpy(f + 33, toMac, 6); else memset(f + 33, 0, 6);
    memcpy(f + 39, toIp, 4);
    eth(f, 28, toMac, 0x0806);
  }
  void arp() {
    static const uint8_t G[4] = {172, 20, 10, 1};
    tr('>', 'a', 1);
    arpOut(1, nullptr, dSt == 3 ? gw : G);
  }
  void arpIn(const uint8_t *a) {
    if (a[7] == 2) {
      arpAnswers++;
      if (dSt == 3 && !memcmp(a + 14, gw, 4)) {
        memcpy(gwMac, a + 8, 6);
        if (!gwKnown) { gwKnown = true; tr('<', 'a', 2); arpAt = now - 29000; }
      }
    } else if (a[7] == 1 && dSt == 3 && !onFrame && !memcmp(a + 24, ip, 4)) {
      arpOut(2, a + 8, a + 14);  // "where are you?" - here
    }
  }
  void ping() {
    uint8_t f[15 + 20 + 16];
    memset(f, 0, sizeof(f));
    ipHead(f + 15, 36, 1, ip, gw);
    uint8_t *c = f + 35;
    c[0] = 8; c[4] = 'D'; c[5] = 'P';
    pings++;
    pb16(c + 6, (uint16_t)pings);
    pb16(c + 2, sum(c, 16));
    if (pings < 3) tr('>', 'i', 8);
    eth(f, 36, gwMac, 0x0800);
  }
  void ipIn(const uint8_t *p, int n) {
    if (n < 20 || p[0] >> 4 != 4) return;
    const int h = (p[0] & 15) * 4;
    int l = be16(p + 2);
    if (l > n) l = n;
    if (h < 20 || l < h + 8) return;
    if (p[9] == 17 && be16(p + h + 2) == 68) dhcpIn(p + h + 8, l - h - 8);
    else if (p[9] == 1 && dSt == 3 && !memcmp(p + 16, ip, 4)) {
      if (p[h] == 0 && p[h + 4] == 'D') { if (++pongs == 1) tr('<', 'i', 0); }
      else if (p[h] == 8 && gwKnown && !onFrame && l - h <= 120) {  // it pings us
        uint8_t f[15 + 20 + 120];
        const int il = l - h;
        ipHead(f + 15, 20 + il, 1, ip, p + 12);
        memcpy(f + 35, p + h, il);
        f[35] = 0; f[37] = f[38] = 0;
        pb16(f + 37, sum(f + 35, il));
        eth(f, 20 + il, gwMac, 0x0800);
      }
    }
  }
};
