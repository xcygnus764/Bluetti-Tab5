// Wire format between the Tab5 (USB host) and the CoreS3 sub unit (USB CDC).
// The SAME file is used by both programs: Bluetti-Tab5 (main/) and
// Display_Plus_Sub_Unit_CoreS3 (src/). Change both together.
//
//   A5 5A | type | ch | len lo | len hi | payload (len bytes) | crc lo | crc hi
//
// crc = Modbus CRC-16 over type..payload. ch = unit slot 0-7 on the Tab5.
// Anything that is not a valid frame (boot messages etc.) is skipped.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace relay {

static const uint8_t PROTO_VER = 1;
static const size_t MAX_PAYLOAD = 320;
static const size_t MAX_FRAME = MAX_PAYLOAD + 8;

enum Type : uint8_t {
  // Tab5 -> CoreS3
  H_HELLO = 0x01,       // ver: start over (all links dropped)
  H_PING = 0x02,        // registered units, shown on the CoreS3 screen: n
  H_CONNECT = 0x10,     // mac[6] (as on air, LSB first), address type
  H_DISCONNECT = 0x11,  // always answered with R_DISCONNECTED
  H_WRITE = 0x12,       // bytes for FF02
  // CoreS3 -> Tab5
  R_HELLO = 0x81,         // ver, max links, firmware number (from v4 on)
  R_PONG = 0x82,          // links in use, free heap / 1024 (u16)
  R_ADV = 0x90,           // mac[6], type, rssi (i8), inUse (i8), devId (u16), name...
  R_CONNECTED = 0x91,     // mac[6], mtu (u16); sent before subscribing
  R_CONNECT_FAIL = 0x92,  // reason
  R_DISCONNECTED = 0x93,  // reason
  R_NOTIFY1 = 0x94,       // FF01 notification
  R_NOTIFY3 = 0x95        // FF03 notification
};

inline uint16_t crc16(const uint8_t *p, size_t n) {
  uint16_t c = 0xFFFF;
  while (n--) {
    c ^= *p++;
    for (int i = 0; i < 8; i++) c = (c & 1) ? (c >> 1) ^ 0xA001 : c >> 1;
  }
  return c;
}

// Build a frame in out (MAX_FRAME bytes). Returns its size, 0 = payload too long.
inline size_t encode(uint8_t *out, uint8_t type, uint8_t ch, const uint8_t *data, size_t len) {
  if (len > MAX_PAYLOAD) return 0;
  out[0] = 0xA5;
  out[1] = 0x5A;
  out[2] = type;
  out[3] = ch;
  out[4] = len & 0xFF;
  out[5] = len >> 8;
  if (len) memcpy(out + 6, data, len);
  uint16_t c = crc16(out + 2, len + 4);
  out[6 + len] = c & 0xFF;
  out[7 + len] = c >> 8;
  return len + 8;
}

// Feed received bytes; cb(type, ch, payload, len) runs for every valid frame.
class Parser {
 public:
  void reset() { n_ = 0; }
  template <typename F>
  void feed(const uint8_t *d, size_t len, F cb) {
    while (len) {
      size_t k = sizeof(b_) - n_;
      if (k > len) k = len;
      memcpy(b_ + n_, d, k);
      n_ += k;
      d += k;
      len -= k;
      size_t at = 0;
      while (n_ - at >= 1) {
        const uint8_t *p = b_ + at;
        size_t have = n_ - at;
        if (p[0] != 0xA5 || (have >= 2 && p[1] != 0x5A)) { at++; continue; }
        if (have < 6) break;
        size_t pl = p[4] | (p[5] << 8);
        if (pl > MAX_PAYLOAD) { at++; continue; }
        if (have < pl + 8) break;
        if (crc16(p + 2, pl + 4) != (p[6 + pl] | (p[7 + pl] << 8))) { at++; continue; }
        cb(p[2], p[3], p + 6, pl);
        at += pl + 8;
      }
      if (at) memmove(b_, b_ + at, n_ - at);
      n_ -= at;
    }
  }

 private:
  uint8_t b_[MAX_FRAME * 2];
  size_t n_ = 0;
};

}  // namespace relay
