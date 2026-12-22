// Black box: what each part of the firmware was doing, kept in memory that
// survives a watchdog restart, so the next boot can say where it froze.
#pragma once
#include <stdint.h>
#include "esp_timer.h"

enum { BB_MAIN = 0, BB_BLE0, BB_BLE1, BB_CAM, BB_NET, BB_SD, BB_SLOTS };
struct bb_slot_t { uint32_t ms; uint16_t code; uint16_t arg; };
struct bb_t { uint32_t magic; uint32_t now; bb_slot_t s[BB_SLOTS]; };
extern bb_t g_bb;
static inline void bb_mark(int slot, uint16_t code, uint16_t arg = 0) {
  uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000);
  g_bb.s[slot].ms = ms;
  g_bb.s[slot].code = code;
  g_bb.s[slot].arg = arg;
  if ((int32_t)(ms - g_bb.now) > 0) g_bb.now = ms;
}
// codes
// BB_MAIN: 1 ui draw, 2 sd log, 3 backup, 4 events, 5 wifi, 6 pc app, 7 rest of loop, 8 idle
// BB_BLE*: 1 send (arg reg), 2 wait reply (arg reg), 3 reply ok, 4 no reply, 5 connect, 6 between polls
// BB_CAM:  1 starting, 2 frame, 3 stopping, 4 idle
// BB_NET:  1 http request, 2 ota, 3 c6 update, 4 pc app download, 5 done
// BB_SD:   1 write, 2 done
