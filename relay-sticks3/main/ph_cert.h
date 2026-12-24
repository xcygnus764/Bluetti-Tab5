// The certificates an iPhone is shown when it is asked to trust this device: a root and a
// host key made here once, and one certificate for the phone's own key, signed by the root.
#pragma once
#include <string.h>

#include <string>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/rsa.h"
#include "mbedtls/x509_crt.h"

struct PhCert {
  std::string rootKey, hostKey;           // DER, stay here
  std::string root, host, dev;            // PEM, go to the phone
  int err = 0;
  // the two keys: takes long (tens of seconds)
  bool keys() { return key(rootKey) && key(hostKey); }
  // the phone's public key as it told it (PEM)
  bool certs(const std::string &devPub) {
    mbedtls_pk_context r, h, d;
    mbedtls_pk_init(&r); mbedtls_pk_init(&h); mbedtls_pk_init(&d);
    Rnd g;
    err = mbedtls_pk_parse_key(&r, (const uint8_t *)rootKey.data(), rootKey.size(), nullptr, 0, mbedtls_ctr_drbg_random, &g.c);
    if (!err) err = mbedtls_pk_parse_key(&h, (const uint8_t *)hostKey.data(), hostKey.size(), nullptr, 0, mbedtls_ctr_drbg_random, &g.c);
    if (!err) err = mbedtls_pk_parse_public_key(&d, (const uint8_t *)devPub.c_str(), devPub.size() + 1);
    const bool ok = !err && cert(root, &r, &r, true, g) && cert(host, &h, &r, false, g) && cert(dev, &d, &r, false, g);
    mbedtls_pk_free(&r); mbedtls_pk_free(&h); mbedtls_pk_free(&d);
    return ok;
  }

 private:
  struct Rnd {
    mbedtls_entropy_context e;
    mbedtls_ctr_drbg_context c;
    Rnd() { mbedtls_entropy_init(&e); mbedtls_ctr_drbg_init(&c); mbedtls_ctr_drbg_seed(&c, mbedtls_entropy_func, &e, (const uint8_t *)"cores3", 6); }
    ~Rnd() { mbedtls_ctr_drbg_free(&c); mbedtls_entropy_free(&e); }
  };
  bool key(std::string &o) {
    mbedtls_pk_context k;
    mbedtls_pk_init(&k);
    Rnd g;
    err = mbedtls_pk_setup(&k, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA));
    if (!err) err = mbedtls_rsa_gen_key(mbedtls_pk_rsa(k), mbedtls_ctr_drbg_random, &g.c, 2048, 65537);
    std::string b(2048, 0);
    const int n = err ? err : mbedtls_pk_write_key_der(&k, (uint8_t *)&b[0], b.size());
    mbedtls_pk_free(&k);
    if (n <= 0) { err = n; return false; }
    o = b.substr(b.size() - n);
    return true;
  }
  bool cert(std::string &o, mbedtls_pk_context *subject, mbedtls_pk_context *issuer, bool ca, Rnd &g) {
    mbedtls_x509write_cert c;
    mbedtls_x509write_crt_init(&c);
    mbedtls_x509write_crt_set_version(&c, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&c, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&c, subject);
    mbedtls_x509write_crt_set_issuer_key(&c, issuer);
    uint8_t sn[1] = {1};
    err = mbedtls_x509write_crt_set_serial_raw(&c, sn, 1);
    if (!err) err = mbedtls_x509write_crt_set_validity(&c, "20240101000000", "20491231235959");
    if (!err) err = mbedtls_x509write_crt_set_basic_constraints(&c, ca, -1);
    if (!err && !ca) err = mbedtls_x509write_crt_set_subject_key_identifier(&c);
    if (!err && !ca) err = mbedtls_x509write_crt_set_key_usage(&c, MBEDTLS_X509_KU_DIGITAL_SIGNATURE | MBEDTLS_X509_KU_KEY_ENCIPHERMENT);
    std::string b(4096, 0);
    if (!err) err = mbedtls_x509write_crt_pem(&c, (uint8_t *)&b[0], b.size(), mbedtls_ctr_drbg_random, &g.c);
    mbedtls_x509write_crt_free(&c);
    if (err) return false;
    o = b.c_str();
    return true;
  }
};
