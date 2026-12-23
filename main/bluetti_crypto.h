// Bluetti V2 BLE encryption handshake (ESP-IDF port).
//
// Identical protocol to the CoreS3 firmware; only the platform glue changed
// (no <Arduino.h>, ESP-IDF logging, mbedTLS 3.x function names).
//
// Protocol:
//  1. Device sends plaintext "**" challenge with a 4-byte seed.
//     iv = md5(reverse(seed)), unsecure_key = iv ^ LOCAL_AES_KEY (AES-128).
//     We reply "**" 02 04 iv[8..12] + checksum.
//  2. Device sends (AES-128-CBC, fixed iv) its P-256 public key, signed with K2.
//     We reply with our ephemeral public key, signed with L1.
//  3. Device confirms; secure key = ECDH shared secret x (AES-256).
//     From then on every frame is len(2) + ivSeed(4) + AES-256-CBC(md5(ivSeed)).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

using Bytes = std::vector<uint8_t>;

class BluettiCrypto {
 public:
  enum class Result { None, Reply, Ready, Data, Error };

  BluettiCrypto();
  ~BluettiCrypto();

  void reset();
  bool ready() const { return haveSecureKey_; }
  int repeats() const { return repeats_; }  // key exchange messages the unit sent again this session
  size_t buffered() const { return buf_.size(); }
  // Drop any partial frame so a stray fragment can't misalign later frames.
  void clearBuffer() { buf_.clear(); }

  // Feed one raw notification. May produce a reply to write back (Reply),
  // signal the handshake finished (Ready), or produce decrypted app data (Data).
  Result feed(const uint8_t *data, size_t len, Bytes &out);

  // Encrypt an application frame (Modbus request) with the secure key.
  Bytes encrypt(const Bytes &plain);

  // Decrypt one complete self-report frame (FF03) with the secure key, without
  // touching the FF01 stream buffer. Each frame carries its own ivSeed, so it
  // decrypts standalone. Data on success, None if not ready/short, Error on fail.
  Result decryptWhole(const uint8_t *data, size_t len, Bytes &out);

 private:
  bool verifyPeer();
  Result handleKex(const uint8_t *msg, size_t len, Bytes &out);
  Bytes aesEncrypt(const Bytes &plain, const uint8_t *key, size_t keyBits, const uint8_t *fixedIv);
  bool aesDecrypt(const uint8_t *frame, size_t len, Bytes &out);

  Bytes buf_;
  bool haveUnsecureKey_ = false;
  bool haveSecureKey_ = false;
  uint8_t unsecureIv_[16];
  uint8_t unsecureKey_[16];
  uint8_t secureKey_[32];
  uint8_t peerPub_[64];
  uint8_t peerSig_[64];
  Bytes myReply_;           // our signed public key, made once per session
  bool havePair_ = false;   // key pair made ahead (reset)
  int repeats_ = 0;
  struct Ecc;
  Ecc *ecc_;
};
