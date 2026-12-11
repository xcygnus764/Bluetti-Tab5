// BLE client for Tab5 (ESP32-P4) — connects to up to BLUETTI_MAX_UNITS BLUETTI
// stations at once over the C6 (esp-hosted / VHCI), runs the V2 handshake per
// link, and polls live data.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLUETTI_MAX_UNITS 4

typedef struct {
  bool present;        // a slot is scanning/connecting/connected here
  bool connected;      // GATT connected + handshake done
  bool handshaking;    // connecting / handshake in progress
  int soc;             // %
  int chgState;        // 0 idle / 1 charging / 2 discharging
  int minFull;         // minutes to full
  int minEmpty;        // minutes to empty
  int tempC;           // battery temperature, -100 = unknown
  int acIn, acOut, dcIn, dcOut;  // watts
  bool acOn, dcOn, ledOn;
  int ledMode;         // built-in light: 0 off, 1 cool, 2 warm, 3 SOS
  char model[24];      // e.g. "AORA300"
} bluetti_live_t;

// Start the NimBLE host, scan, connect to every BLUETTI found (up to the max),
// handshake and poll. Non-fatal: logs and returns if the host can't start.
void bluetti_ble_start(void);

// Number of slots currently in use (connected or connecting). >=0.
int bluetti_ble_unit_count(void);

// Copy the live snapshot for slot idx (0..BLUETTI_MAX_UNITS-1).
void bluetti_ble_get_live(int idx, bluetti_live_t *out);

// True (once) if slot idx changed since the last call.
bool bluetti_ble_dirty_take(int idx);

// Queue an output toggle on slot idx: which = 0 AC, 1 DC, 2 LED (on/off).
void bluetti_ble_set_output(int idx, int which, bool on);

// Queue a built-in-light mode on slot idx: 0 off, 1 cool, 2 warm, 3 SOS.
void bluetti_ble_set_led_mode(int idx, int mode);

// Fill buf with slot idx's peer MAC ("AA:BB:..."). False if the slot is free.
bool bluetti_ble_get_mac(int idx, char *buf, int n);

// Drop slot idx's connection; scanning then re-finds and reconnects it.
void bluetti_ble_disconnect(int idx);

#ifdef __cplusplus
}
#endif
