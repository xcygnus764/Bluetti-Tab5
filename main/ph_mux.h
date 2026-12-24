// The way to an iPhone's "lockdown" service over USB, as far as "Trust this computer"
// needs it: the usbmux framing (version 2), one TCP-like connection inside it, and the
// length + XML messages. Written for this project from the public descriptions of the
// protocol. No ESP-IDF here: scripts/test_phmux.cpp runs it on a PC against a made-up phone.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>

class PhMux {
 public:
  enum St { DOWN, HELLO, OPENING, OPEN, CLOSED };  // CLOSED: the phone hung up, open() again
  St st = DOWN;
  int ver = 0;
  std::string msg;                                       // the last whole answer
  bool got = false;                                      // there is one
  bool raw = false;                                      // plain bytes from now on (TLS)
  void (*log)(const char *what, int v) = nullptr;
  static const int OUTS = 48;
  std::string out[OUTS];                                    // packets for the USB, oldest first
  int outN = 0;

  void begin() {
    st = HELLO; ver = 0; outN = 0; rx.clear(); in.clear(); msg.clear(); got = false;
    txq = 0; rxq = 0xFFFF; port = 0;
    std::string p;
    p32(p, 0); p32(p, 20); p32(p, 2); p32(p, 0); p32(p, 0);  // "version 2.0", in the old short form
    push(p);
  }
  void open(uint16_t to) {
    port = (uint16_t)(port >= 60000 ? 1 : port + 1);
    dst = to; seq = ack = 0; in.clear(); got = raw = false;
    tcp(2, "");
    st = OPENING;
  }
  bool send(const std::string &xml) {
    if (st != OPEN) return false;
    got = false;
    std::string m;
    p32(m, (uint32_t)xml.size());
    m += xml;
    for (size_t o = 0; o < m.size(); o += 8192) {
      const std::string part = m.substr(o, 8192);
      tcp(0x10, part);
      seq += (uint32_t)part.size();
    }
    return true;
  }
  void rawSend(const uint8_t *d, size_t n) {
    for (size_t o = 0; o < n; o += 8192) {
      const std::string part((const char *)d + o, n - o > 8192 ? 8192 : n - o);
      tcp(0x10, part);
      seq += (uint32_t)part.size();
    }
  }
  int rawRead(uint8_t *d, size_t n) {
    if (n > in.size()) n = in.size();
    memcpy(d, in.data(), n);
    in.erase(0, n);
    return (int)n;
  }
  void trim() {  // give the memory back: the messages are over
    for (int k = outN; k < OUTS; k++) std::string().swap(out[k]);
    if (rx.empty()) std::string().swap(rx);
    if (in.empty()) std::string().swap(in);
    std::string().swap(msg);
  }
  void close() { if (st == OPEN || st == OPENING) { tcp(4, ""); st = CLOSED; } }
  // bytes from the USB, in any portions
  void feed(const uint8_t *d, int n) {
    take(d, n);
    if (owe && st == OPEN) tcp(0x10, "");
    owe = false;
  }
  // ---- the XML messages ----
  static std::string head() { return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n<dict>\n"; }
  static std::string str(const char *k, const std::string &v) { return std::string("<key>") + k + "</key><string>" + v + "</string>\n"; }
  static std::string data(const char *k, const std::string &raw) { return std::string("<key>") + k + "</key><data>" + b64(raw) + "</data>\n"; }
  static std::string req(const char *name, const std::string &more = "") {
    return head() + str("Label", "CoreS3Relay") + str("ProtocolVersion", "2") + str("Request", name) + more + "</dict>\n</plist>\n";
  }
  // the value behind a key (string, data or true/false), "" = not there
  static std::string val(const std::string &x, const char *key) {
    const std::string k = std::string("<key>") + key + "</key>";
    size_t a = x.find(k);
    if (a == std::string::npos) return "";
    a = x.find('<', a + k.size());
    if (a == std::string::npos) return "";
    const size_t b = x.find('>', a);
    if (b == std::string::npos) return "";
    if (x[b - 1] == '/') return x.substr(a + 1, b - a - 2);
    const size_t e = x.find('<', b);
    return e == std::string::npos ? "" : x.substr(b + 1, e - b - 1);
  }
  static std::string b64(const std::string &s) {
    static const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    for (size_t i = 0; i < s.size(); i += 3) {
      const int m = (int)s.size() - (int)i;
      const uint32_t v = (uint32_t)(uint8_t)s[i] << 16 | (m > 1 ? (uint32_t)(uint8_t)s[i + 1] << 8 : 0) | (m > 2 ? (uint8_t)s[i + 2] : 0);
      o += T[v >> 18]; o += T[v >> 12 & 63]; o += m > 1 ? T[v >> 6 & 63] : '='; o += m > 2 ? T[v & 63] : '=';
    }
    return o;
  }
  static std::string unb64(const std::string &s) {
    std::string o;
    uint32_t v = 0;
    int n = 0;
    for (char c : s) {
      const int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
      if (d < 0) continue;
      v = v << 6 | (uint32_t)d;
      if (++n == 4) { o += (char)(v >> 16); o += (char)(v >> 8); o += (char)v; n = 0; v = 0; }
    }
    if (n == 3) { o += (char)(v >> 10); o += (char)(v >> 2); }
    if (n == 2) o += (char)(v >> 4);
    return o;
  }

 private:
  bool owe = false;  // an "arrived" is to be sent
  void take(const uint8_t *d, int n) {
    rx.append((const char *)d, n);
    while (rx.size() >= 8) {
      const uint32_t l = g32(rx, 4);
      if (l < 8 || l > 200000) { note("out of step", (int)l); rx.clear(); return; }
      if (rx.size() < l) return;
      const std::string p = rx.substr(0, l);
      rx.erase(0, l);
      packet(p);
    }
  }
  std::string rx, in;
  uint16_t txq = 0, rxq = 0xFFFF, port = 0, dst = 0;
  uint32_t seq = 0, ack = 0;
  void note(const char *w, int v) { if (log) log(w, v); }
  static void p32(std::string &o, uint32_t v) { o += (char)(v >> 24); o += (char)(v >> 16); o += (char)(v >> 8); o += (char)v; }
  static void p16(std::string &o, uint16_t v) { o += (char)(v >> 8); o += (char)v; }
  static uint32_t g32(const std::string &s, size_t o) { return (uint32_t)(uint8_t)s[o] << 24 | (uint32_t)(uint8_t)s[o + 1] << 16 | (uint32_t)(uint8_t)s[o + 2] << 8 | (uint8_t)s[o + 3]; }
  static uint16_t g16(const std::string &s, size_t o) { return (uint16_t)((uint8_t)s[o] << 8 | (uint8_t)s[o + 1]); }
  void push(const std::string &p) { if (outN < OUTS) out[outN++] = p; else note("too much to send", outN); }
  void mux(uint32_t proto, const std::string &body) {
    std::string p;
    p32(p, proto);
    p32(p, (uint32_t)((ver >= 2 ? 16 : 8) + body.size()));
    if (ver >= 2) {
      if (proto == 2) { txq = 0; rxq = 0xFFFF; }
      p32(p, 0xFEEDFACE); p16(p, txq); p16(p, rxq);
      txq++;
    }
    push(p + body);
  }
  void tcp(uint8_t flags, const std::string &body) {
    std::string h;
    p16(h, port); p16(h, dst); p32(h, seq); p32(h, ack);
    h += (char)0x50; h += (char)flags;
    p16(h, 512); p16(h, 0); p16(h, 0);  // window 128 KB (in units of 256)
    mux(6, h + body);
  }
  void packet(const std::string &p) {
    const uint32_t proto = g32(p, 0);
    if (proto == 0) {
      if (p.size() < 16 || st != HELLO) return;
      ver = (int)g32(p, 8);
      note("usbmux version", ver);
      if (ver >= 2) mux(2, "\x07");
      st = CLOSED;  // ready for open()
      return;
    }
    const size_t h = ver >= 2 ? 16 : 8;
    if (p.size() < h) return;
    if (ver >= 2) rxq = g16(p, 14);
    if (proto == 1) { if (p.size() > h) note("the phone says, kind", (uint8_t)p[h]); return; }
    if (proto != 6 || p.size() < h + 20) return;
    if (g16(p, h + 2) != port || g16(p, h) != dst) return;
    const uint8_t fl = (uint8_t)p[h + 13];
    const std::string body = p.substr(h + ((uint8_t)p[h + 12] >> 4) * 4);
    if (fl & 5) { if (st == OPENING || st == OPEN) { note(st == OPENING ? "lockdown refused" : "lockdown hung up", fl); st = CLOSED; } return; }
    if (st == OPENING) {
      if ((fl & 0x12) != 0x12) return;
      seq++; ack++;
      tcp(0x10, "");
      st = OPEN;
      return;
    }
    if (st != OPEN || body.empty()) return;
    ack += (uint32_t)body.size();
    owe = true;
    in += body;
    if (!raw && in.size() >= 4) {
      const uint32_t l = g32(in, 0);
      if (l > 200000) { note("odd answer", (int)l); close(); return; }
      if (in.size() >= 4 + (size_t)l) { msg = in.substr(4, l); in.erase(0, 4 + l); got = true; }
    }
  }
};
