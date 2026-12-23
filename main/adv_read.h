// The parts of a BLE advert that tell a BLUETTI. Own reading instead of
// NimBLE's ble_hs_adv_parse_fields(): that one frees and allocates a shared
// buffer on every call, so two tasks (the Tab5's own radio and the USB dongle)
// must never be in it at the same time - that crashed the Tab5 (2026-12-24).
#pragma once
#include <stdint.h>
#include <string.h>

struct AdvRead {
  char name[32];
  bool ff00;            // offers the service FF00
  const uint8_t *mfg;   // maker data, points into the advert
  int mfgLen;
};
static inline bool adv_read(const uint8_t *d, int n, AdvRead *o) {  // false: not well formed
  memset(o, 0, sizeof(*o));
  for (int k = 0; k < n && d[k];) {
    const int l = d[k];
    if (k + 1 + l > n) return false;
    const uint8_t *v = d + k + 2;
    const int vn = l - 1;
    switch (d[k + 1]) {
      case 0x02: case 0x03:
        for (int i = 0; i + 1 < vn; i += 2) if (v[i] == 0x00 && v[i + 1] == 0xFF) o->ff00 = true;
        break;
      case 0x08: case 0x09: {
        const int c = vn < 31 ? vn : 31;
        memset(o->name, 0, sizeof(o->name));
        memcpy(o->name, v, c);
        break;
      }
      case 0xFF: o->mfg = v; o->mfgLen = vn; break;
    }
    k += 1 + l;
  }
  return true;
}
