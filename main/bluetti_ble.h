// BLE client for Tab5 (ESP32-P4) — connects to up to BLUETTI_MAX_UNITS BLUETTI
// stations at once over the C6 (esp-hosted / VHCI), runs the V2 handshake per
// link, and polls live data.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The Tab5's own ESP32-C6 (esp-hosted factory fw) holds 3 BLE connections. A
// CoreS3 sub unit on the USB-A jack adds 5 more; without it registration stops at 3.
#define BLUETTI_MAX_UNITS 13  // 8 on the Tab5 C6 (our C6 build) + 5 on the CoreS3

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
  bool locked;         // has a Bluetooth password that was not entered yet (connected stays false)
  bool acOn, dcOn, ledOn;
  int ledMode;         // built-in light: 0 off, 1 cool, 2 warm, 3 SOS
  int packV;           // battery pack voltage, 0.01 V units (reg 100)
  int packI;           // battery pack current, 0.1 A units, signed (reg 101)
  char model[24];      // e.g. "AORA300"
  // cell voltages (CELL screen). cellCount = per-cell values in cellMv[]
  // (0 = this model gives only max/min); cellMaxMv/cellMinMv 0 = unknown.
  int cellCount;
  int cellMv[16];      // mV, cell 1..cellCount
  int cellMaxMv, cellMinMv;
  int cellMaxNo, cellMinNo;  // 1-based cell number, 0 = unknown
  int cellSeries;      // cells in series (from the values or pack V / cell V), 0 = unknown
  int packCount;       // V1 multi-pack (R91): battery packs incl. internal; 0/1 = single pack
  int packCur;         // V1 (R96): pack the per-cell data reflects now, 1-based; 0 = unknown
  int packSoc;         // V1 (R99): SOC % of the selected pack; -1 = unknown / single pack
  char packName[12];   // V1 (R206+): model of the pack shown now, e.g. "B300K"; "" = unknown
  // V2 (AORA/Elite, encrypted) charge settings. cfgValid 0 = not a V2 unit or
  // not read yet, so the CONFIG screen is offered only when cfgValid is set.
  int cfgValid;
  int chargeMode;      // R2020: 0 standard, 1 silent, 2 turbo, 4 custom
  int socMin;          // R2022: discharge floor %, 0-100
  int socMax;          // R2023: charge limit %, 0-100
  int powerLift;       // R2021: 0/1
  // ECO: auto turn-off when the output stays below a threshold for a time.
  int ecoAcOn, ecoAcW, ecoAcHrs;  // R2017 on, R2019 min W, R2018 hours 1-4
  int ecoDcOn, ecoDcW, ecoDcHrs;  // R2014 on, R2016 min W, R2015 hours 1-4
  int dispTimeout;                // R2067: 2=30s 3=1min 4=5min 5=never
  // ---- BLUETTI Charger 2 (registers 15500-15631, per bluetti-bt-lib charger2.py) ----
  // Signs: + = power flowing into the charger's battery side (charging), - = out.
  bool isCharger;      // this unit is a Charger 2 (no AC/DC/LED, no cells, soc = station's)
  int cgSolarDV, cgSolarCA, cgSolarW;   // 15531 V x0.1, 15532 A x0.01, 15534 W
  int cgOutDV, cgOutCA, cgOutW;         // 15535 V, 15536 A, 15538 W  (to the power station)
  int cgBatDV, cgBatW;                  // 15543 V, 15546 W           (battery port)
  int cgAltDV, cgAltCA, cgAltW;         // 15539 V, 15540 A, 15542 W  (car / starter battery; + = from the car, - = into it)
  int cgSetDV, cgSetW;                  // 15603 charging voltage, 15620 charging power (app settings)
  int cgOn, cgSilent;                   // 15600: 1 / 0, -1 = unknown word
  int cgRev, cgRevMode, cgTopUpW;       // 15626 switch (1/0/-1), mode 1 trickle 2 pulse 4 top-up, 15631 W
  // ---- BLUETTI Charger 1 (same 15500 / 15600 areas; from BLUETTI's firmware notes, not yet
  // confirmed on a unit). Items the sources disagree on are decoded per bluetti_ble_cg1_type();
  // the raw values are kept so the TYPE screen can show both readings side by side.
  int cgKind;          // 0 not a charger, 1 Charger 1, 2 Charger 2
  int cgCarDV;         // 15510 car battery voltage, 0.1 V
  int cgDplus;         // Charger 2: R15514 bit 5 = D+ seen (engine running); -1 unknown
  int cgFlow;          // 15514 bit0 car -> charger, bit1 charger -> station
  int cgBatType;       // 15515 1 = 12 V lead-acid, 2 = 24 V lead-acid
  int cgState;         // 15526 bit0 working, bit1 no fault, bit2 PV online, bits3-6 mode
  int cgFault;         // 15516 charger fault code, 0 = none
  int cgR511, cgR512, cgR513;           // 15511 station V (0.1 V), 15512 A (0.1 A), 15513 W or V (A / B)
  uint16_t cgTot[4];                    // 15527-15530 raw: total in / out power, 32-bit each
  uint16_t cgBlk[21];                   // Charger 1: 15510-15530 as read (TYPE screen, to find the car-side watts)
  int cgPortDV[6], cgPortCA[6], cgPortW[6];  // DC1..DC6 at 15531+4k: V 0.1, current word 1, power
  int cgPortCA2[6];                     // second current word (15533+4k), for the 32-bit reading
  int cgEnIn, cgEnOut;                  // 15553 / 15555 total energy in / out, 0.1 kWh (per type order)
} bluetti_live_t;

// Start the NimBLE host, scan, connect to every BLUETTI found (up to the max),
// handshake and poll. Non-fatal: logs and returns if the host can't start.
void bluetti_ble_start(void);

// Number of slots currently in use (connected or connecting). >=0.
int bluetti_ble_unit_count(void);

// Copy the live snapshot for slot idx (0..BLUETTI_MAX_UNITS-1).
void bluetti_ble_get_live(int idx, bluetti_live_t *out);
// Tell the poll loop which unit is on screen so it refreshes near the station's
// ~1s rate; cells=true means the CELL screen is open (read per-cell every poll).
void bluetti_ble_set_focus(int idx, bool cells);

// True (once) if slot idx changed since the last call.
bool bluetti_ble_dirty_take(int idx);

// Queue an output toggle on slot idx: which = 0 AC, 1 DC, 2 LED (on/off).
void bluetti_ble_set_output(int idx, int which, bool on);

// Queue a built-in-light mode on slot idx: 0 off, 1 cool, 2 warm, 3 SOS.
void bluetti_ble_set_led_mode(int idx, int mode);
// Write one holding register on a V2 unit (charge limit, charging mode, ...).
// Queued like the AC/DC/LED commands and applied on the next poll. No effect on
// V1-layout units (the CONFIG screen is offered for V2 units only).
void bluetti_ble_set_reg(int idx, uint16_t reg, uint16_t val);
// Charger 2: which 0 = system power, 1 = silent charging (both live in register 15600).
void bluetti_ble_charger_set(int idx, int which, bool on);
// Charger 2 settings: which 0 = charging voltage (0.1 V), 1 = charging power (W),
// 2 = reverse charging on/off, 3 = reverse mode (1 trickle, 2 pulse, 4 top-up), 4 = top-up power (W)
#define CG2_V_MIN_DV 120
#define CG2_V_MAX_DV 560  // the BLUETTI app allows 12.0 - 56.0 V
#define CG2_W_MIN 1
#define CG2_W_MAX 1200  // the app allows 1 - 1200 W
#define CG2_TOP_MIN 100  // reverse charging, top-up power: the app allows 100 - 800 W
#define CG2_TOP_MAX 800
void bluetti_ble_charger_setting(int idx, int which, int val);
// Charger 1 readings the sources disagree on: bit0 15513 is the station power (A) or a voltage (B),
// bit1 32-bit values low word first (A) or high word first (B), bit2 car on DC1 / station on DC3 (A)
// or car on DC3 / station on DC2 like Charger 2 (B). 0 = all A.
void bluetti_ble_cg1_type(int mask);
int bluetti_ble_cg1_type_get();
void bluetti_ble_select_pack(int idx, int pack);  // V1 multi-pack: select pack (write R3006 each poll); 0 = default
void bluetti_ble_packscan_start(int idx);   // V1: scan all packs' models (auto expansion capacity)
int bluetti_ble_packscan_state(void);       // -2 idle, -1 scanning, >=0 = number of packs found
const char *bluetti_ble_pack_model(int i);  // model string of found pack i

// Fill buf with slot idx's peer MAC ("AA:BB:..."). False if the slot is free.
bool bluetti_ble_get_mac(int idx, char *buf, int n);

// Drop slot idx's connection; scanning then re-finds and reconnects it.
void bluetti_ble_disconnect(int idx);
void bluetti_ble_prepare_reboot(void);  // drop BLE sessions cleanly before an OTA reboot

// ---- registered slots & nearby devices (CoreS3-style manual registration) ----
// Only registered slots are connected. Nearby holds everything seen while
// scanning; register one into the lowest free slot.
int bluetti_ble_nearby_count(void);
bool bluetti_ble_nearby_get(int i, char *mac, int macn, char *name, int namen, int *rssi, bool *registered,
                            int *inUse);  // *inUse: -1 unknown, 0 free, 1 already connected elsewhere
int bluetti_ble_nearby_slot(int i);   // registered unit index of nearby entry i, -1 if not registered
int bluetti_ble_nearby_age_s(int i);  // seconds since entry i was last heard, -1 unknown
bool bluetti_ble_adv_check(const uint8_t *data, int n, char *name, int nn, int *inUse, uint16_t *devId);  // is this advert a BLUETTI
int bluetti_ble_nearby_via(int i);  // who hears it now: bit0 Tab5, bit1 CoreS3 sub unit
// ---- which radio carries a unit ----
typedef enum { BT_ROUTE_AUTO = 0, BT_ROUTE_TAB5, BT_ROUTE_CORES3 } bt_route_t;
bt_route_t bluetti_ble_slot_route(int slot);
void bluetti_ble_scan_hold(int sec);  // speed test: the Tab5's own radio does not listen for Bluetooth, sec at most (< 0: it does, in any case)
void bluetti_ble_remote_heard(const uint8_t *mac, uint8_t type, int rssi, const uint8_t *d, int n);  // an advert heard by the dongle
bool bluetti_ble_wifi_free(void);  // no Bluetooth link on the Tab5's own radio: all for the Wi-Fi
void bluetti_ble_slot_set_route(int slot, bt_route_t r);  // reconnects if it is on the other side
bool bluetti_ble_prefer_relay(void);           // AUTO units: CoreS3 first instead of Tab5 first
void bluetti_ble_set_prefer_relay(bool on);    // takes effect when a unit next connects
int bluetti_ble_slot_via(int slot);            // 0 no link, 1 Tab5, 2 CoreS3
int bluetti_ble_relay_links(void);             // links carried by the CoreS3 now
int bluetti_ble_register_nearby(int i);  // -> slot index, or -1 if none free
// ---- Bluetooth password (R7-R9, up to 6 characters) ----
// A newly registered unit that has a password stays locked (no values, no
// control) until it is entered once. Units registered earlier are not affected.
// One request at a time, carried out by the poll task. False if not possible now.
typedef enum { BT_PW_STATUS = 0, BT_PW_UNLOCK, BT_PW_CHECK, BT_PW_SET } bt_pw_op_t;
typedef enum {
  BT_PW_IDLE = 0,
  BT_PW_BUSY,
  BT_PW_OK,
  BT_PW_WRONG,    // entered password does not match
  BT_PW_WAIT,     // too many wrong entries, try again in 30 s
  BT_PW_FAILED    // no answer, or the unit did not take the change
} bt_pw_res_t;
bool bluetti_ble_pw_request(int slot, bt_pw_op_t op, const char *cur, const char *next, bool force);  // force: skip the current-password check (hidden mode). SET: next "" = remove
bt_pw_res_t bluetti_ble_pw_result(void);
int bluetti_ble_pw_status(int slot);     // -1 unknown / not supported, 0 no password, 1 password set
bool bluetti_ble_slot_locked(int slot);  // password required and not entered yet
// Connect attempts in a row on the Tab5 radio that failed before a working session
// (refused / no answer / dropped). Many = another device probably holds the unit.
int bluetti_ble_slot_connfail(int slot);
bool bluetti_ble_is_recovery(const char *s);     // true if s is the built-in recovery password
void bluetti_ble_common_set(const char *pw);     // one password for all units ("" / null clears it)
bool bluetti_ble_common_is_set(void);
void bluetti_ble_unregister(int slot);   // forget a registered slot
bool bluetti_ble_slot_valid(int slot);
bool bluetti_ble_slot_name(int slot, char *name, int n);
// per-slot settings, persisted in flash
int bluetti_ble_slot_cap_wh(int slot);            // rated capacity Wh (0 = model default)
int bluetti_ble_slot_exp_wh(int slot);            // expansion-battery capacity Wh (0 = none)
void bluetti_ble_slot_set_exp_wh(int slot, int wh);
// 21000 node-list capacity: -1 = unit didn't answer 21000; >=0 = exact summed
// battery Wh from the networked node list. count = number of battery packs.
int bluetti_ble_exp21000_wh(int slot);
int bluetti_ble_exp21000_count(int slot);

// Per-pack live data for networked battery nodes (Apex-style home storage): the
// pack's own 6100-block read over its Modbus slave address. soc -1 / tempC -100
// = not read yet. voltDV = 0.1 V, currDA = 0.1 A signed.
#define BLUETTI_MAX_PACKS 8
typedef struct {
  int slave;       // Modbus slave address of this node
  int devType;     // dev_type from 21000 (4006 = B300K, ...)
  char model[14];  // "B300K"
  int soc;         // % (reg 6113)
  int voltDV;      // 0.1 V (reg 6111)
  int currDA;      // 0.1 A signed (reg 6112)
  int tempC;       // deg C (reg 6115 - 41)
} bluetti_pack_t;
int bluetti_ble_pack_count(int slot);                      // networked battery nodes, 0 = none
bool bluetti_ble_pack_info(int slot, int i, bluetti_pack_t *out);
int bluetti_ble_conn_log(char *out, int maxn);    // copy the latest BLE connection log (web /connlog)
void bluetti_ble_slot_set_cap_wh(int slot, int wh);
void bluetti_ble_nearby_reset(void);            // RESCAN: forget units not heard lately
int bluetti_ble_slot_sb_ac(int slot);             // AC standby watts
int bluetti_ble_slot_sb_dc(int slot);             // DC standby watts
void bluetti_ble_slot_set_standby(int slot, int ac, int dc);

// ---- register survey (read-only, for collecting an unknown model's map) ----
// Reads holding registers 0-7999 (old V1-layout units: 0-299 and 3000-3099)
// of slot idx and writes the ones that answer
// to /sdcard/REGDUMPn.TXT (n = idx + 1). Takes a few minutes; the other units
// are not polled meanwhile. start() is false if the slot is not connected or
// a survey is already running.
bool bluetti_ble_dump_start(int idx);
bool bluetti_ble_dump_start_wide(int idx);  // V1: survey the wide range (find extra-pack registers)

// ---- temperature sampling log (old V1-layout units such as AC200L) ----
// Appends candidate temperature registers to /sdcard/TEMPLOGn.CSV on every
// poll (~5 s) until stopped (or 4 MB). start() is false if the slot is not a
// connected V1-layout unit. state() = slot being logged, or -1.
bool bluetti_ble_templog_start(int idx);
void bluetti_ble_templog_stop(void);
int bluetti_ble_templog_state(int *lines);
void bluetti_ble_dump_stop(void);
// 0 idle, 1 running, 2 done, 3 cannot write the SD card, 4 stopped / link lost.
int bluetti_ble_dump_state(int *pct);

// Unsolicited-frame logger (beta diagnostic): capture device-pushed FC10
// reports (e.g. the register-21000 sub-device / expansion-pack list) to
// /sdcard/FLOGn.TXT. Only one slot logs at a time.
bool bluetti_ble_framelog_start(int idx);
void bluetti_ble_framelog_stop(void);
// returns 1 while logging, 0 off, 2 SD error; *count = frames captured so far.
int bluetti_ble_framelog_state(int *count);

void bluetti_ble_scan_rest(bool on);  // no listening for new stations for a moment; links stay
void bluetti_ble_quiet(bool on);
bool bluetti_ble_is_quiet(void);
// The scan listens hard (30 ms in 100 ms) only while it is needed: the DEVICE /
// pairing screens are open (the UI says so here), or a registered unit or a
// paired CoreS3 is missing (for its first 5 minutes). Otherwise it listens
// lightly (30 ms in 1.28 s) and the radio sleeps far more.
void bluetti_ble_scan_full(bool on);
bool bluetti_ble_scan_on(void);
bool bluetti_ble_scan_light(void);  // the light scan is on now  // a firmware download has the radio  // firmware download: no scan, keepalives only
int bluetti_ble_free_links(void);    // links still free on the Tab5's own radio

// other brands heard (EcoFlow), for NEARBY.TXT only
int bluetti_ble_other_count(void);
bool bluetti_ble_other_get(int i, char *line, int n);

#ifdef __cplusplus
}
#endif
