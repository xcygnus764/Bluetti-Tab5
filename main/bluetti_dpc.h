// Standalone CoreS3s ("DPCoreS3-xxxxxx") looked after by the Tab5.
//
// Pairing (once): the CoreS3's Wi-Fi page > TAB5 advertises it for 2 minutes.
// Tapping it here connects and writes a child number (the CoreS3 then calls
// itself bluetti<N>.local) and a key shared by the two; the CoreS3 takes them
// after OK on its screen. Its own Wi-Fi settings are not touched.
//
// Link (Bluetooth first): the Tab5 keeps a Bluetooth link to each registered
// CoreS3 it hears and sends it the same requests as its web API (signed with
// the key). Without that link, a CoreS3 on the same Wi-Fi is reached over HTTP
// (mDNS _dpcores3._tcp). The CoreS3 keeps its own units and logs; it uses none
// of the Tab5's unit slots (one Bluetooth link per CoreS3).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct ble_gap_disc_desc;

#define DPC_MAX 4        // registered CoreS3s
#define DPC_UNITS 9      // units shown per CoreS3

// ---- nearby (from the Bluetooth scan) ----
bool bluetti_dpc_on_adv(const struct ble_gap_disc_desc *d);  // true if it was a CoreS3's
int bluetti_dpc_near_count(void);
bool bluetti_dpc_near_get(int i, char *id, int idn, int *rssi, bool *registered);
int bluetti_dpc_links(void);  // Bluetooth links held to CoreS3s now

// ---- pairing ----
typedef enum {
  DPC_PAIR_IDLE = 0,
  DPC_PAIR_CONNECTING,  // waiting for its advert / connecting / writing
  DPC_PAIR_ASKING,      // written: waiting for OK on the CoreS3
  DPC_PAIR_DONE,
  DPC_PAIR_REFUSED,
  DPC_PAIR_FAILED,      // no Bluetooth link, or no answer
  DPC_PAIR_FULL,        // DPC_MAX CoreS3s registered already
} dpc_pair_t;
bool bluetti_dpc_pair(int nearIdx);
dpc_pair_t bluetti_dpc_pair_state(void);
const char *bluetti_dpc_pair_id(void);
int bluetti_dpc_pair_num(void);  // child number given
void bluetti_dpc_pair_clear(void);

// ---- registered CoreS3s ----
typedef struct {
  int st;  // its unit number on the CoreS3 (1..)
  char model[24];
  bool connected;
  int soc, ac, dc, acIn, acOut, dcIn, dcOut;
} dpc_unit_t;
typedef enum { DPC_NET_LOOKING = 0, DPC_NET_BLE, DPC_NET_WIFI, DPC_NET_UNSEEN, DPC_NET_REPAIR, DPC_NET_USB } dpc_net_t;
// the signed link (Bluetooth, or the USB cable on the USB-A jack): settings may go over it
static inline bool dpc_net_linked(dpc_net_t n) { return n == DPC_NET_BLE || n == DPC_NET_USB; }
// ---- a standalone CoreS3 on the Tab5's USB-A jack (called by the USB relay task) ----
void bluetti_dpc_usb_id(const char *id);                  // "@DPID <id> ..." seen
void bluetti_dpc_usb_data(const uint8_t *d, size_t n);    // a decoded "@DP <base64>" line
void bluetti_dpc_usb_gone(void);                          // the cable was pulled / the port closed
int bluetti_dpc_usb_links(void);                          // 1 while a child is linked over USB

void bluetti_dpc_begin(void);  // loads the list, starts the task
void bluetti_dpc_tick(void);   // call from the UI loop (writes the list when the task asks)
int bluetti_dpc_count(void);
const char *bluetti_dpc_id(int k);
int bluetti_dpc_num(int k);  // child number (bluetti<N>.local), 0 = from before numbers (pair again)
void bluetti_dpc_forget(int k);
dpc_net_t bluetti_dpc_net(int k);
const char *bluetti_dpc_ip(int k);
const char *bluetti_dpc_version(int k);
int bluetti_dpc_units(int k, dpc_unit_t *out, int max);  // copy of the last answer
bool bluetti_dpc_switch(int k, int st, bool ac, bool on);  // queued; false if busy
const char *bluetti_dpc_switch_msg(void);  // last answer of a switch ("" none yet)
// cells of one CoreS3 unit (code = k * 100 + st), read while its CELL screen is open
typedef struct {
  int n;
  int mv[16];
  int packV, packI, temp, chg;  // 0.01 V, 0.1 A, C (-100 unknown), 0 idle / 1 charging / 2 discharging
  bool valid;
} dpc_cells_t;
void bluetti_dpc_cells_focus(int code);  // -1 = none
bool bluetti_dpc_cells(int code, dpc_cells_t *out);
// everything the single-unit screen shows, for the unit on it (/api/unit)
typedef struct {
  bool valid, connected;
  char model[24];
  int soc, temp, acIn, acOut, dcIn, dcOut, ac, dc, hasLed, led;
  int remWh, calcPct10, hourIn, hourOut, totIn, totOut, packV, packI, chg, capWh;
  bool tlOk, tlSt, tlChg, tlIdle;
  int tlMin;
} dpc_detail_t;
void bluetti_dpc_detail_focus(int code);  // -1 = none
bool bluetti_dpc_detail(int code, dpc_detail_t *out);
bool bluetti_dpc_detail_old(void);  // the CoreS3 answered that it does not know the request (update it)
bool bluetti_dpc_led(int k, int st, int mode);
// STATS graphs of a child's unit: period 0 day by hour, 1 month by day, 2 year by month
typedef struct {
  bool valid, loading;
  int code, period, y, m, d, n;
  float in[31], out[31], soc[31], inW[31], outW[31];
  int pkIn, pkOut, minSoc;
} dpc_stats_t;
void bluetti_dpc_stats_request(int code, int period, int y, int m, int d);  // answer comes later (bump)
bool bluetti_dpc_stats(dpc_stats_t *out);  // the last answer (or the request under way: loading)  // built-in light 0 off, 1 cool, 2 warm, 3 SOS
// ---- the child's own settings, changed from the Tab5's screen (Bluetooth link only) ----
typedef struct {
  int st, cap, sbac, sbdc;
  char name[24];
} dpc_cfg_unit_t;
typedef struct {
  bool valid, loading;
  int lang, look, touch, bright, vol, limit, max, autoSend, wx, pref;  // vol -1: CoreS3 too old
  char nick[24], ssid1[33], ssid2[33];
  int nu;
  dpc_cfg_unit_t u[8];
} dpc_cfg_t;
void bluetti_dpc_cfg_request(int k);
bool bluetti_dpc_cfg(int k, dpc_cfg_t *out);
bool bluetti_dpc_cmd(int k, const char *path);  // a settings request (Bluetooth only); answer in switch_msg
typedef struct {
  bool valid, full;
  int n;
  char name[8][24], addr[8][20];
  int rssi[8];
} dpc_near_t;
void bluetti_dpc_near_request(int k);  // ask again every few seconds while the list is shown
bool bluetti_dpc_near_list(int k, dpc_near_t *out);
unsigned bluetti_dpc_sig(void);  // changes whenever anything shown above changes
