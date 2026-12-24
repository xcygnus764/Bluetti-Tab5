// How fast is the net? 1) internet -> Tab5 (here), 2) Tab5 -> a joined device,
// 3) internet -> device through the Tab5 (both on the page /speed, by the device).
#pragma once
enum { SPD_IDLE = 0, SPD_RUN, SPD_DONE, SPD_FAIL };
struct speed_info_t {
  int state;
  int kbps;      // average, the first 2 s left out
  int peak;      // best second
  int left;      // seconds to go
  char way[96];  // what carried it
};
void bluetti_speed_start(void);
void bluetti_speed_info(speed_info_t *o);
void bluetti_speed_way(char *b, int n);  // "Wi-Fi ch 6 -45 dBm, BT too, 1 device joined"
unsigned bluetti_speed_waits(bool in);  // how often the Wi-Fi path was full since the start
