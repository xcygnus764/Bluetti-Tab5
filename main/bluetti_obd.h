// OBD-II over a Bluetooth LE ELM327 adapter (NEXAS NexLink and similar),
// for the Toyota Prius (ZVW30) hybrid battery: live block voltages, resistances, temperatures, SOC.
//
// Rules (see bluetti_obd.cpp):
//  - BLUETTI comes first: the adapter only takes a link when the Tab5's own
//    radio has a free one, and it never delays the BLUETTI polling.
//  - Read only: only a fixed list of AT commands and OBD reads (mode 01,
//    and Toyota mode 21 "read data by local id") can be sent. Nothing that
//    clears codes or writes to the car. The one exception: door lock /
//    unlock (two fixed commands to the body ECU), only when asked for on the
//    Tab5 screen - not from the web page.
//  - The car is not woken while parked: ATRV (the adapter's own voltage
//    reading, no CAN traffic) decides; ECU reads only while the 12 V system is
//    being charged (READY, about 13.2 V and up).
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct ble_gap_disc_desc;

// Called for every advert the Tab5 hears. True if it was an OBD adapter
// (it is then not a BLUETTI).
bool bluetti_obd_on_adv(const struct ble_gap_disc_desc *d);
// 1 while the adapter holds (or is opening) a link on the Tab5's own radio.
int bluetti_obd_links(void);
void bluetti_obd_start(void);
// Hidden mode: everything OBD (adapter search, PRIUS screen data, /obd page,
// doors, pocket remote) is off until the PRIUS screen is opened once by
// holding DEVICE. Kept in NVS. Off: no scanning for adapters at all.
bool bluetti_obd_enabled(void);
void bluetti_obd_enable(bool on);

// For the /obd web page.
struct bluetti_obd_status_t {
  int state;          // 0 searching, 1 connecting, 2 ready (ELM answered), 3 resting (car off)
  char name[32];      // advertised name of the adapter
  int volt100;        // ATRV x100, -1 unknown
  bool ready;         // the car looks READY (12 V system charging)
  int sweeps;         // probe sweeps done since boot
  bool sweeping;      // a probe sweep is running
};
void bluetti_obd_status(bluetti_obd_status_t *out);
int bluetti_obd_log(char *out, int maxn);  // recent lines (newest last)
bool bluetti_obd_probe_request(void);       // run a probe sweep now (only when READY)

// Prius (ZVW30) live values, read every few seconds while READY.
// Hybrid ECU 7E2, mode 21: 81 block voltages, 95 block resistances,
// 87 battery temperatures; mode 01: 5B SOC, 42 12 V, 05 coolant, 46 outside.
// A/C amplifier 7C4 (answers on 7CC), mode 21: 21 room temperature.
#define BLUETTI_PRIUS_BLOCKS 14
struct bluetti_prius_t {
  bool valid;          // block voltages read at least once since READY
  int age_s;           // seconds since the last block reading
  int nblocks;         // 14
  int block_mv[BLUETTI_PRIUS_BLOCKS];
  int min_mv, max_mv, min_i, max_i;  // min / max block (index from 0)
  bool res_valid;
  int res_mohm[BLUETTI_PRIUS_BLOCKS];  // internal resistance, milliohm
  bool temp_valid;
  int t10[4];          // x10 degC: intake, TB1, TB2, TB3
  int soc10;           // SOC x10 %, -1 unknown
  int aux_mv;          // 12 V as the ECU sees it, -1 unknown
  int coolant, ambient;  // degC, -100 unknown
  int cabin10;         // room (cabin) temperature x10 degC from the A/C ECU (7C4 2121), -1000 unknown
  int temp_age_s;      // seconds since outside / cabin was last read (kept after the car is off), -1 never
  // Lowest / highest seen in this drive (READY to off); reset when the car is
  // next made READY. lo > hi = nothing seen yet.
  int soc_lo, soc_hi;    // SOC x10 %
  int dl_lo, dl_hi;      // block spread, mV
  int pk_lo, pk_hi;      // pack (sum of blocks), mV
  int bt_lo, bt_hi;      // battery temperature x10 C (average of TB1-3)
  int aux_lo, aux_hi;    // 12 V, mV
};
void bluetti_obd_prius(bluetti_prius_t *out);

// Door lock / unlock, from the Tab5 screen only. False if the adapter is not
// ready or a command is still running.
bool bluetti_obd_door(bool lock);
// 0 nothing yet, 1 sending, 2 ECU said OK, 3 ECU refused, 4 no answer.
// *what: 1 lock, 2 unlock (the last command).
int bluetti_obd_door_state(int *what);
// The car's reason code when it refused (negative response 7F 30 xx), 0 none.
int bluetti_obd_door_nrc(void);

// Let go of the adapter and leave it alone for a while: the pocket remote
// (StickS3) connects to it itself to lock / unlock the doors.
void bluetti_obd_release(int seconds);
// "My car": connect only to the registered adapter, and refuse door commands
// when the VIN (read with the car on) is another car's.
struct bluetti_obd_car_t {
  bool registered, has_vin;
  char reg_tail[5];   // last 4 of the registered VIN ("" without)
  int state;          // 0 not checked, 1 match, 2 another car, 3 no VIN answer
  bool linked;        // adapter connected now (registering is possible)
  bool cur_has_vin;   // VIN read on this link
  char cur_tail[5];
};
void bluetti_obd_car(bluetti_obd_car_t *out);
bool bluetti_obd_car_register(void);  // this adapter (+ this car's VIN when it answered)
void bluetti_obd_car_forget(void);
// A line in the OBD log (for the pocket remote).
void bluetti_obd_note(const char *fmt, ...);
