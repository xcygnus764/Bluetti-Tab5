// BLE client for Tab5 (ESP32-P4) — connects to up to BLUETTI_MAX_UNITS BLUETTI
// stations at once over the C6 (esp-hosted / VHCI), runs the V2 handshake per
// link, and polls live data.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLUETTI_MAX_UNITS 8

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
  int packV;           // battery pack voltage, 0.01 V units (reg 100)
  int packI;           // battery pack current, 0.1 A units, signed (reg 101)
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

// ---- registered slots & nearby devices (CoreS3-style manual registration) ----
// Only registered slots are connected. Nearby holds everything seen while
// scanning; register one into the lowest free slot.
int bluetti_ble_nearby_count(void);
bool bluetti_ble_nearby_get(int i, char *mac, int macn, char *name, int namen, int *rssi, bool *registered);
int bluetti_ble_register_nearby(int i);  // -> slot index, or -1 if none free
void bluetti_ble_unregister(int slot);   // forget a registered slot
bool bluetti_ble_slot_valid(int slot);
bool bluetti_ble_slot_name(int slot, char *name, int n);
// per-slot settings, persisted in flash
int bluetti_ble_slot_cap_wh(int slot);            // rated capacity Wh (0 = model default)
int bluetti_ble_slot_exp_wh(int slot);            // expansion-battery capacity Wh (0 = none)
void bluetti_ble_slot_set_exp_wh(int slot, int wh);
int bluetti_ble_conn_log(char *out, int maxn);    // copy the latest BLE connection log (web /connlog)
void bluetti_ble_slot_set_cap_wh(int slot, int wh);
int bluetti_ble_slot_sb_ac(int slot);             // AC standby watts
int bluetti_ble_slot_sb_dc(int slot);             // DC standby watts
void bluetti_ble_slot_set_standby(int slot, int ac, int dc);

// ---- register survey (read-only, for collecting an unknown model's map) ----
// Reads holding registers 0-7999 of slot idx and writes the ones that answer
// to /sdcard/REGDUMPn.TXT (n = idx + 1). Takes a few minutes; the other units
// are not polled meanwhile. start() is false if the slot is not connected or
// a survey is already running.
bool bluetti_ble_dump_start(int idx);
void bluetti_ble_dump_stop(void);
// 0 idle, 1 running, 2 done, 3 cannot write the SD card, 4 stopped / link lost.
int bluetti_ble_dump_state(int *pct);

#ifdef __cplusplus
}
#endif
