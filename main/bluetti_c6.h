// The ESP32-C6 radio chip (Wi-Fi + Bluetooth for the ESP32-P4, over SDIO).
// Reads its firmware version, tells how many BLE links it can hold, and writes
// a newer firmware from GitHub through the SDIO link (esp-hosted slave OTA).
#pragma once
#include <stdbool.h>

typedef enum {
  C6FW_IDLE = 0,
  C6FW_CHECKING,
  C6FW_READY,     // checked: bluetti_c6_latest() is valid
  C6FW_DOWNLOAD,  // from here to RESTART: busy
  C6FW_WRITE,
  C6FW_RESTART,   // written; the Tab5 restarts in a moment
  C6FW_ERROR
} c6fw_state_t;

void bluetti_c6_bt_on(void);         // switch on the C6 Bluetooth controller (esp-hosted >= 2.5.2 starts it off)
bool bluetti_c6_bt_off(void);         // for the speed test: off until the Tab5 restarts
void bluetti_c6_probe(void);          // read the C6 version (call once the BLE host is synced)
const char *bluetti_c6_version(void); // "2.13.80", "old" (factory, no version), "" = not read yet
int bluetti_c6_links(void);           // BLE links the C6 holds: 3 (factory / standard), 5 or 8 (our builds)

void bluetti_c6_check(void);          // async: read ota/c6/latest.txt
void bluetti_c6_install(void);        // async: download, write, restart
void bluetti_c6_install_std(void);    // the same, with the standard build (factory Bluetooth settings, 3 links)
void bluetti_c6_install_mid(void);    // the 5-link build (factory buffers: Wi-Fi keeps its speed)
void bluetti_c6_install_test8(void);  // beta test: 8 links with the factory Wi-Fi buffers (test8.txt)
c6fw_state_t bluetti_c6_state(void);
bool bluetti_c6_busy(void);
int bluetti_c6_progress(void);        // 0-100 in DOWNLOAD and WRITE
const char *bluetti_c6_latest(void);  // "" = not known
const char *bluetti_c6_error(void);
// The C6's own RAM (its Wi-Fi and Bluetooth live there; it has no PSRAM), read
// every 30 s over the link (esp-hosted memory monitor). False if the C6 program
// cannot tell (built without it) or nothing was read yet.
void bluetti_c6_mem_start(void);
bool bluetti_c6_mem(int *freeKB, int *largestKB, int *minFreeKB);

// What the C6 is busy with (c6_stat.h; C6 2.13.83 and later): start counting, then ask.
#include "c6_stat.h"
bool bluetti_c6_stat_ok(void);
bool bluetti_c6_stat_start(void);
bool bluetti_c6_stat_get(c6stat_t *o);  // waits up to 1.5 s

// The bus to the C6: 20 MHz, or 40 as a trial (goes back by itself if it fails).
void bluetti_c6_bus_begin(void);      // at start-up, after the NVS
int bluetti_c6_bus(void);             // 20 or 40, as chosen
int bluetti_c6_bus_real(void);        // kHz in use, 0 = not started
void bluetti_c6_bus_set(int mhz);     // restarts the Tab5
