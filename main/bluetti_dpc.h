// Standalone CoreS3s ("DPCoreS3-xxxxxx") looked after by the Tab5.
//
// Pairing (once, over Bluetooth): the CoreS3's Wi-Fi page > TAB5 advertises it
// for 2 minutes. Tapping it here connects, writes this Tab5's Wi-Fi settings,
// and waits for OK on the CoreS3's screen. Then its id is saved here.
//
// After that (over Wi-Fi): registered CoreS3s on the same network are found by
// mDNS (_dpcores3._tcp, TXT id=...), their units are read from /api/units and
// switched with /api/ac and /api/dc. The CoreS3 keeps its own units and logs;
// it uses none of the Tab5's unit slots or Bluetooth links.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct ble_gap_disc_desc;

#define DPC_MAX 4        // registered CoreS3s
#define DPC_UNITS 9      // units shown per CoreS3

// ---- nearby (from the Bluetooth scan) ----
bool bluetti_dpc_on_adv(const struct ble_gap_disc_desc *d);  // true if it was a CoreS3's
int bluetti_dpc_near_count(void);
bool bluetti_dpc_near_get(int i, char *id, int idn, int *rssi, bool *registered);

// ---- pairing ----
typedef enum {
  DPC_PAIR_IDLE = 0,
  DPC_PAIR_CONNECTING,  // waiting for its advert / connecting / writing
  DPC_PAIR_ASKING,      // written: waiting for OK on the CoreS3
  DPC_PAIR_DONE,
  DPC_PAIR_REFUSED,
  DPC_PAIR_FAILED,      // no Bluetooth link, or no answer
  DPC_PAIR_NOWIFI,      // this Tab5 has no Wi-Fi saved to hand over
} dpc_pair_t;
bool bluetti_dpc_pair(int nearIdx);
dpc_pair_t bluetti_dpc_pair_state(void);
const char *bluetti_dpc_pair_id(void);
void bluetti_dpc_pair_clear(void);

// ---- registered CoreS3s, over Wi-Fi ----
typedef struct {
  int st;  // its unit number on the CoreS3 (1..)
  char model[24];
  bool connected;
  int soc, ac, dc, acIn, acOut, dcIn, dcOut;
} dpc_unit_t;
typedef enum { DPC_NET_LOOKING = 0, DPC_NET_ONLINE, DPC_NET_UNSEEN } dpc_net_t;
void bluetti_dpc_begin(void);  // loads the list, starts the Wi-Fi task
int bluetti_dpc_count(void);
const char *bluetti_dpc_id(int k);
void bluetti_dpc_forget(int k);
dpc_net_t bluetti_dpc_net(int k);
const char *bluetti_dpc_ip(int k);
const char *bluetti_dpc_version(int k);
int bluetti_dpc_units(int k, dpc_unit_t *out, int max);  // copy of the last answer
bool bluetti_dpc_switch(int k, int st, bool ac, bool on);  // queued; false if busy
const char *bluetti_dpc_switch_msg(void);  // last answer of a switch ("" none yet)
unsigned bluetti_dpc_sig(void);  // changes whenever anything shown above changes
