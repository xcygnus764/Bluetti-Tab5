// A made-up phone at the other end of ph_mux.h: framing, sequence numbers, big messages in odd portions.
#include "../main/ph_mux.h"
#ifdef CERTS
#include "../main/ph_cert.h"
#include "../main/ph_tls.h"
#endif
#include <cstdlib>
static int bad = 0;
#define CK(x) do { if (!(x)) { bad++; printf("BAD line %d: %s\n", __LINE__, #x); } } while (0)
static uint32_t g(const std::string &s, size_t o, int n) { uint32_t v = 0; while (n--) v = v << 8 | (uint8_t)s[o++]; return v; }
static std::string w(uint32_t v, int n) { std::string o; while (n--) o += (char)(v >> (8 * n)); return o; }
struct Phone {
  PhMux &m; uint16_t tx = 0, rxs = 0xFFFF, exp = 0; uint32_t seq = 0, ack = 0; std::string in; bool open = false; std::string last; int asks = 0;
  Phone(PhMux &x) : m(x) {}
  void give(const std::string &p) { for (size_t o = 0; o < p.size();) { const size_t k = 1 + rand() % 700; const std::string q = p.substr(o, k); m.feed((const uint8_t *)q.data(), (int)q.size()); o += k; } }
  void mux(uint32_t pr, const std::string &b) { give(w(pr, 4) + w(16 + b.size(), 4) + w(0xFEEDFACE, 4) + w(tx++, 2) + w(exp, 2) + b); }
  void tcp(int fl, uint16_t sp, uint16_t dp, const std::string &b) { mux(6, w(sp, 2) + w(dp, 2) + w(seq, 4) + w(ack, 4) + w(0x50, 1) + w(fl, 1) + w(512, 2) + w(0, 4) + b); seq += b.size(); }
  void run() {
    while (m.outN) {
      const std::string p = m.out[0]; for (int i = 1; i < m.outN; i++) m.out[i - 1] = m.out[i]; m.outN--;
      CK(g(p, 4, 4) == p.size());
      const uint32_t pr = g(p, 0, 4);
      if (pr == 0) { CK(p.size() == 20 && g(p, 8, 4) == 2); give(w(0, 4) + w(20, 4) + w(2, 4) + w(0, 4) + w(0, 4)); continue; }
      CK(g(p, 8, 4) == 0xFEEDFACE); CK(g(p, 12, 2) == exp); exp++;
      if (pr == 2) { CK(p.size() == 17 && p[16] == 7 && g(p, 12, 2) == 0 && g(p, 14, 2) == 0xFFFF); continue; }
      const uint16_t sp = g(p, 16, 2), dp = g(p, 18, 2); const int fl = (uint8_t)p[29]; const std::string b = p.substr(36);
      CK(dp == 62078);
      if (fl & 2) { seq = 0; ack = 1; CK(g(p, 20, 4) == 0); tcp(0x12, dp, sp, ""); seq = 1; open = true; in.clear(); continue; }
      if (fl & 4) { open = false; continue; }
      CK(g(p, 20, 4) == ack);
      if (b.empty()) { CK(g(p, 24, 4) == seq || g(p, 24, 4) < seq); continue; }
      ack += b.size(); in += b; lsp = sp; ldp = dp; if (raw) continue;
      if (in.size() >= 4 && in.size() >= 4 + g(in, 0, 4)) { last = in.substr(4, g(in, 0, 4)); in.clear(); asks++; answer(sp, dp); }
    }
  }
  std::string reply;
  bool raw = false; uint16_t lsp = 0, ldp = 0;
  void answer(uint16_t sp, uint16_t dp) { const std::string m2 = w(reply.size(), 4) + reply; for (size_t o = 0; o < m2.size(); o += 3000) tcp(0x10, dp, sp, m2.substr(o, 3000)); }
};
int main() {
  for (int r = 0; r < 200; r++) {
    srand(r); PhMux m; Phone p(m); m.begin(); p.run(); CK(m.st == PhMux::CLOSED && m.ver == 2);
    m.open(62078); p.run(); CK(m.st == PhMux::OPEN);
    for (int k = 0; k < 6; k++) {
      std::string big(rand() % 30000, 'x'); p.reply = PhMux::head() + PhMux::str("Error", "PairingDialogResponsePending") + PhMux::data("Value", big) + "<key>On</key><true/></dict></plist>";
      const std::string q = PhMux::req("Pair", PhMux::data("X", std::string(rand() % 20000, 'y'))); CK(m.send(q)); p.run(); CK(p.last == q); CK(m.got && m.msg == p.reply);
      CK(PhMux::val(m.msg, "Error") == "PairingDialogResponsePending"); CK(PhMux::unb64(PhMux::val(m.msg, "Value")) == big); CK(PhMux::val(m.msg, "On") == "true"); CK(PhMux::val(m.msg, "No") == "");
    }
    p.tcp(4, 62078, 1, ""); CK(m.st == PhMux::CLOSED); m.open(62078); p.run(); CK(m.st == PhMux::OPEN); m.close(); p.run(); CK(!p.open);
  }
#ifdef CERTS
  { PhCert c; FILE *f = fopen("/tmp/ph/dev.pub", "rb"); std::string k(4000, 0); k.resize(fread(&k[0], 1, 4000, f)); fclose(f); CK(c.keys()); CK(c.certs(k)); printf("err %d\n", c.err);
    for (auto &x : {std::make_pair("root", &c.root), std::make_pair("host", &c.host), std::make_pair("dev", &c.dev)}) { f = fopen((std::string("/tmp/ph/") + x.first + ".pem").c_str(), "wb"); fwrite(x.second->data(), 1, x.second->size(), f); fclose(f); } }
#endif
#ifdef CERTS
  { // the encrypted session: a TLS server as the phone, wanting our certificate
    PhCert c; FILE *f = fopen("/tmp/ph/dev.pub", "rb"); std::string k(4000, 0); k.resize(fread(&k[0], 1, 4000, f)); fclose(f); CK(c.keys()); CK(c.certs(k));
    const std::string h1 = c.host; CK(c.certs(k)); CK(c.host == h1);
    PhMux m; static Phone p(m); m.begin(); p.run(); m.open(62078); p.run(); p.reply = PhMux::head() + "</dict></plist>"; m.send(PhMux::req("StartSession")); p.run(); CK(m.got); m.got = false; p.raw = true;
    mbedtls_ssl_context s; mbedtls_ssl_config g2; mbedtls_x509_crt own, ca; mbedtls_pk_context pk; mbedtls_entropy_context e; mbedtls_ctr_drbg_context r;
    mbedtls_ssl_init(&s); mbedtls_ssl_config_init(&g2); mbedtls_x509_crt_init(&own); mbedtls_x509_crt_init(&ca); mbedtls_pk_init(&pk); mbedtls_entropy_init(&e); mbedtls_ctr_drbg_init(&r);
    mbedtls_ctr_drbg_seed(&r, mbedtls_entropy_func, &e, nullptr, 0);
    CK(!mbedtls_x509_crt_parse(&own, (const uint8_t *)c.root.c_str(), c.root.size() + 1)); CK(!mbedtls_pk_parse_key(&pk, (const uint8_t *)c.rootKey.data(), c.rootKey.size(), nullptr, 0, mbedtls_ctr_drbg_random, &r));
    mbedtls_ssl_config_defaults(&g2, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT); mbedtls_ssl_conf_rng(&g2, mbedtls_ctr_drbg_random, &r);
    mbedtls_ssl_conf_own_cert(&g2, &own, &pk); mbedtls_ssl_conf_ca_chain(&g2, &own, nullptr); mbedtls_ssl_conf_authmode(&g2, MBEDTLS_SSL_VERIFY_OPTIONAL); mbedtls_ssl_conf_cert_req_ca_list(&g2, 0); CK(!mbedtls_ssl_setup(&s, &g2));
    mbedtls_ssl_set_bio(&s, &p, [](void *x, const uint8_t *d, size_t n) -> int { Phone *q = (Phone *)x; q->tcp(0x10, q->ldp, q->lsp, std::string((const char *)d, n)); return (int)n; },
      [](void *x, uint8_t *d, size_t n) -> int { Phone *q = (Phone *)x; if (q->in.empty()) return MBEDTLS_ERR_SSL_WANT_READ; if (n > q->in.size()) n = q->in.size(); memcpy(d, q->in.data(), n); q->in.erase(0, n); return (int)n; }, nullptr);
    PhTls t; CK(t.start(&m, c.host, c.hostKey)); printf("start -0x%x\n", -t.err); int a = 0, b = 1;
    for (int i = 0; i < 200 && (a == 0 || b); i++) { if (!a) a = t.step(); p.run(); if (b) b = mbedtls_ssl_handshake(&s); if (b && b != MBEDTLS_ERR_SSL_WANT_READ) break; }
    printf("tls client %d (-0x%x) server -0x%x, peer cert %s\n", a, -t.err, -b, mbedtls_ssl_get_peer_cert(&s) ? "yes" : "no"); CK(a == 1 && b == 0 && mbedtls_ssl_get_peer_cert(&s));
  }
#endif
  puts(bad ? "FAILED" : "phmux all OK");
}
