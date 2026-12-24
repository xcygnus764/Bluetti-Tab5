// The encrypted session an iPhone wants after "StartSession": TLS over the connection of
// ph_mux.h, with the host certificate it trusts (ph_cert.h). Only the handshake.
#pragma once
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ssl.h"
#include "ph_mux.h"
class PhTls {
 public:
  int err = 0;
  ~PhTls() { stop(); }
  bool start(PhMux *m, const std::string &hostPem, const std::string &hostKey) {
    stop();
    on = true;
    mux = m;
    mbedtls_ssl_init(&s); mbedtls_ssl_config_init(&c); mbedtls_x509_crt_init(&crt); mbedtls_pk_init(&key);
    mbedtls_entropy_init(&e); mbedtls_ctr_drbg_init(&r);
    err = mbedtls_ctr_drbg_seed(&r, mbedtls_entropy_func, &e, (const uint8_t *)"phone", 5);
    if (!err) err = mbedtls_x509_crt_parse(&crt, (const uint8_t *)hostPem.c_str(), hostPem.size() + 1);
    if (!err) err = mbedtls_pk_parse_key(&key, (const uint8_t *)hostKey.data(), hostKey.size(), nullptr, 0, mbedtls_ctr_drbg_random, &r);
    if (!err) err = mbedtls_ssl_config_defaults(&c, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (err) return false;
    mbedtls_ssl_conf_authmode(&c, MBEDTLS_SSL_VERIFY_NONE);  // it is the phone on our own cable
    mbedtls_ssl_conf_max_tls_version(&c, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_rng(&c, mbedtls_ctr_drbg_random, &r);
    err = mbedtls_ssl_conf_own_cert(&c, &crt, &key);
    if (!err) err = mbedtls_ssl_setup(&s, &c);
    if (err) return false;
    m->raw = true;
    mbedtls_ssl_set_bio(&s, m, [](void *x, const uint8_t *d, size_t n) -> int {
      PhMux *q = (PhMux *)x;
      if (q->st != PhMux::OPEN) return MBEDTLS_ERR_SSL_CONN_EOF;
      return q->outN > PhMux::OUTS - 8 ? MBEDTLS_ERR_SSL_WANT_WRITE : (q->rawSend(d, n), (int)n);
    }, [](void *x, uint8_t *d, size_t n) -> int {
      PhMux *q = (PhMux *)x;
      const int k = q->rawRead(d, n);
      return k ? k : q->st != PhMux::OPEN ? MBEDTLS_ERR_SSL_CONN_EOF : MBEDTLS_ERR_SSL_WANT_READ;
    }, nullptr);
    return true;
  }
  int step() {  // 0 = not yet, 1 = done, -1 = failed (err)
    err = mbedtls_ssl_handshake(&s);
    return !err ? 1 : err == MBEDTLS_ERR_SSL_WANT_READ || err == MBEDTLS_ERR_SSL_WANT_WRITE ? 0 : -1;
  }
  void stop() {
    if (!on) return;
    on = false;
    mbedtls_ssl_free(&s); mbedtls_ssl_config_free(&c); mbedtls_x509_crt_free(&crt); mbedtls_pk_free(&key);
    mbedtls_ctr_drbg_free(&r); mbedtls_entropy_free(&e);
  }

 private:
  bool on = false;
  PhMux *mux = nullptr;
  mbedtls_ssl_context s;
  mbedtls_ssl_config c;
  mbedtls_x509_crt crt;
  mbedtls_pk_context key;
  mbedtls_entropy_context e;
  mbedtls_ctr_drbg_context r;
};
