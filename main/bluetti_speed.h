// How fast is the net? 1) internet -> Tab5 (here), 2) Tab5 -> a joined device,
// 3) internet -> device through the Tab5 (both on the page /speed, by the device).
#pragma once
#include <stdint.h>
enum { SPD_IDLE = 0, SPD_RUN, SPD_DONE, SPD_FAIL };
struct speed_info_t {
  int state;
  int kbps;      // average, the first 2 s left out
  int peak;      // best second
  int left;      // seconds to go
  char way[96];  // what carried it
};
void bluetti_speed_start(void);
// Bluetooth: the ways to run the link, one after the other; the fastest is kept.
struct bt_test_t { int step, steps; bool run; int best; int kbps[8]; int rssi[8], role[8], ptype[8]; };  // kbps -1 = not yet, 0 = nothing came, -2 = link lost
int bluetti_bt_test_start(void);  // 1 = the net does not go over Bluetooth now, 2 = busy
void bluetti_bt_test_info(bt_test_t *o);
extern const uint8_t BT_STEPS[8];
void bluetti_speed_info(speed_info_t *o);
void bluetti_speed_way(char *b, int n);  // "Wi-Fi ch 6 -45 dBm, BT too, 1 device joined"
unsigned bluetti_speed_waits(bool in);  // how often the Wi-Fi path was full since the start
