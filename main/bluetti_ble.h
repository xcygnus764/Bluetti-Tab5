// BLE client for Tab5 (ESP32-P4) — connects to a BLUETTI over the C6
// (esp-hosted / VHCI), runs the V2 encryption handshake, and polls live data.
//
// The P4 has no radio: the NimBLE host runs here, HCI goes to the ESP32-C6.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Live snapshot of one BLUETTI station (filled by the poll loop).
typedef struct {
  bool connected;      // GATT connected + handshake done
  bool handshaking;    // connected, handshake in progress
  int soc;             // %
  int chgState;        // 0 idle / 1 charging / 2 discharging
  int minFull;         // minutes to full
  int minEmpty;        // minutes to empty
  int tempC;           // battery temperature, -100 = unknown
  int acIn, acOut, dcIn, dcOut;  // watts
  bool acOn, dcOn, ledOn;
  char model[24];      // e.g. "AORA300"
} bluetti_live_t;

// Start the NimBLE host, scan for a BLUETTI, connect, handshake and poll.
// Non-fatal: logs and returns if the host can't start.
void bluetti_ble_start(void);

// Copy the current live snapshot (thread-safe).
void bluetti_ble_get_live(bluetti_live_t *out);

// Returns true (once) if the live data changed since the last call.
bool bluetti_ble_dirty_take(void);

// Queue an output toggle: which = 0 AC, 1 DC, 2 LED; on = desired state.
void bluetti_ble_set_output(int which, bool on);

#ifdef __cplusplus
}
#endif
