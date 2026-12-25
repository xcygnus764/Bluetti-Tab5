// The sound link of a headset as a USB dongle wants it: HCI sound packets of 24 samples
// (8 kHz, 16 bit, 3 ms), 3 + 48 bytes, cut into three USB packets of 17 bytes, one each ms.
// No ESP-IDF here; scripts/test_sco.cpp runs it on a PC.
#pragma once
#include <stdint.h>
#include "voice_logic.h"

struct ScoTalk {
  uint16_t handle = 0;
  // to the iPhone: silence, the voice once, silence
  const uint8_t *v = nullptr;  // mu-law, 8 kHz
  int vn = 0, lead = 0, at = 0;
  uint32_t outN = 0, inN = 0, bad = 0;
  int peak = 0, loud = 0;      // of what the iPhone says: loudest sample, packets that were no silence
  uint8_t pkt[51];
  int o = 51;
  uint8_t rb[64];
  int rn = 0;
  void begin(uint16_t h, const uint8_t *voice, int n, int leadMs) {
    handle = h; v = voice; vn = n; lead = leadMs * 8; at = 0; o = 51; rn = 0;
    outN = inN = bad = 0; peak = loud = 0;
  }
  bool said() const { return at >= lead + vn; }
  void fill(uint8_t *d, int n) {
    while (n-- > 0) {
      if (o == 51) {
        pkt[0] = (uint8_t)handle; pkt[1] = (uint8_t)(handle >> 8 & 0x0F); pkt[2] = 48;
        for (int k = 0; k < 24; k++) {
          const int i = at - lead;
          const int16_t s = i >= 0 && i < vn ? ulaw16(v[i]) : 0;
          if (at < lead + vn) at++;
          pkt[3 + k * 2] = (uint8_t)s; pkt[4 + k * 2] = (uint8_t)(s >> 8);
        }
        o = 0;
        outN++;
      }
      *d++ = pkt[o++];
    }
  }
  // from the iPhone; a lost piece shows in the head, then byte by byte to the next one
  void take(const uint8_t *d, int n) {
    while (n-- > 0) {
      rb[rn++] = *d++;
      while (rn >= 3 && (((rb[0] | rb[1] << 8) & 0x0FFF) != handle || rb[2] > 60 || !rb[2] || (rb[2] & 1))) {
        bad++;
        for (int k = 1; k < rn; k++) rb[k - 1] = rb[k];
        rn--;
      }
      if (rn >= 3 && rn >= 3 + rb[2]) {
        int m = 0;
        for (int k = 3; k + 1 < rn; k += 2) { int s = (int16_t)(rb[k] | rb[k + 1] << 8); if (s < 0) s = -s; if (s > m) m = s; }
        if (m > peak) peak = m;
        if (m > 600) loud++;
        inN++;
        rn = 0;
      }
    }
  }
};
