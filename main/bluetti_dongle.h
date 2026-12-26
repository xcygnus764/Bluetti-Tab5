// A USB Bluetooth dongle on the Tab5's USB-A jack (trial). The Tab5's own radio
// has no classic Bluetooth; the dongle does. With it the Tab5 pairs with one
// iPhone and links to its "Personal Hotspot over Bluetooth" by itself, again
// and again, without touching the phone. For now the link carries no traffic of
// the Tab5 (only a sign of life every 20 s): it is there to find out whether it
// wakes the phone's Wi-Fi hotspot. The protocol part is bt_pan.h.
// Started when its screen is opened, and at start-up once it is switched on.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  DG_OFF = 0,
  DG_NOUSB,     // the USB port did not start
  DG_WAIT,      // nothing plugged in
  DG_OTHER,     // something is plugged in, but not a Bluetooth dongle
  DG_ASKING,
  DG_READY,
  DG_FAILED,
  DG_PHONE,     // an iPhone instead, for its USB tethering: see phone
} dongle_state_t;
typedef enum { PH_NONE = 0, PH_TALK, PH_KEYS, PH_UNLOCK, PH_TRUST, PH_OK, PH_SHARE, PH_ADDRESS, PH_UP, PH_DENIED, PH_SILENT, PH_NOLINK, PH_FAILED, PH_ODD } phone_say_t;

typedef struct {
  dongle_state_t state;
  uint16_t vid, pid;
  uint8_t hci, lmp;       // Bluetooth version numbers
  uint16_t hciRev, maker, lmpSub;
  uint8_t mac[6];         // as printed
  bool haveInfo;
  bool classic;           // the normal Bluetooth (BR/EDR), not only BLE
  uint16_t aclLen, aclNum;
  int rom;                // Realtek ROM version, -1 = not told
  bool on;                // links by itself (kept over a restart)
  bool paired, pairing, ask, keyLost;
  uint32_t number;        // to compare, while ask
  int nph;                // phones heard while pairing
  char ph[4][32];         // their names ("" = not known yet)
  int pan;                // PanSt: 0 not linked, 1 calling, 2 securing, 3 opening, 4 up
  int panErr;             // why not (0 = nothing wrong yet)
  bool homeOff;           // choice: on the home Wi-Fi never, also with "multihoming"
  bool hfree;  // a hands-free device: links only to call Siri
  bool home;              // resting: the Tab5 is on another Wi-Fi than the hotspot
  int lastUpSec;          // how long the last link was up, -1 = none yet
  uint8_t ip[4];          // given by the iPhone
  char trace[320];        // what went over the last link
  int upSec, answers;     // how long it is up, answers of the iPhone since then
  bool le;                // it can do BLE too
  uint16_t leLen, leNum;  // its buffers for that (0 = shared with the above)
  bool leOn;              // carries BLUETTI units (kept over a restart)
  bool leUp;              // does so now
  int leLinks, leMax, leErr;
  bool leDeaf;            // set up three times and still not one advert
  uint32_t leAdv;         // adverts heard, all makes
  char err[48];
  phone_say_t phone;      // DG_PHONE: how far it is
  unsigned sig;           // changes with any of the above
} dongle_info_t;

bool bluetti_dongle_start_net(void);  // for an update start without Wi-Fi: only the iPhone's net
void bluetti_dongle_start(void);   // once; later calls do nothing
void bluetti_dongle_boot(void);    // at start-up: starts it if it is switched on
bool bluetti_dongle_is_on(void);
void bluetti_dongle_bye(void);     // before a restart: hang up properly, or the iPhone takes no call for 20 s
void bluetti_dongle_set_on(bool on);
void bluetti_dongle_set_home_off(bool on);  // no link to the iPhone while the home Wi-Fi is there
int bluetti_dongle_phone_order(void);  // with the iPhone on the cable: 0 the cable only, 1 its Wi-Fi first (the cable waits), 2 the cable first (its Wi-Fi waits)
void bluetti_dongle_set_phone_order(int k);
struct esp_netif_obj *bluetti_dongle_netif(void);  // of the cable or of Bluetooth; may be null
// Bluetooth faster: ways to run the link while the net goes over it.
// (Other packet types only change what WE send, the iPhone goes on as it likes; and
// it does not let the roles be changed: tried 2026-12-25, so these are out.)
enum { BV_USUAL = 0, BV_QUIET, BV_ALLCH, BV_N };
void bluetti_dongle_var_test(int v);    // for the speed test; -1 = over
void bluetti_dongle_var_keep(int v);    // from now on (saved)
int bluetti_dongle_var(void);
struct bt_link_t { bool up; int role, rssi, lq; uint16_t ptype; int sniff; };
void bluetti_dongle_link(bt_link_t *o);
bool bluetti_dongle_usb(void);      // an iPhone hangs on the jack itself (USB tethering)
void bluetti_dongle_phone_again(void);
bool bluetti_dongle_way(void);      // the iPhone is linked by the dongle, or is being called: the net goes that way
void bluetti_dongle_scan_rest(bool on);  // no listening for stations for a moment
void bluetti_dongle_pause(int sec);     // let the iPhone's Bluetooth link go for so long (0 = take it back now)
void bluetti_dongle_calm(int mode, int sec);  // speed test: 0 usual, 1 the phone's link rests, 2 cut, 3 cut and slower BLE
void bluetti_dongle_calm_text(char *o, int n);
void bluetti_dongle_quiet(int sec);     // for the speed test: no phone link, no listening for so long
bool bluetti_dongle_le_is_on(void);  // BLUETTI over it: switched on
bool bluetti_dongle_present(void);  // it is plugged in and in use
void bluetti_dongle_le_set_on(bool on);  // more BLUETTI links, over the dongle
void bluetti_dongle_pair(void);    // listen for phones for 2 min
void bluetti_dongle_pick(int k);   // pair with that one
void bluetti_dongle_answer(bool yes);
void bluetti_dongle_forget(void);
bool bluetti_dongle_hfree(void);         // the dongle is a hands-free device for the iPhone: links only to call Siri, no net
void bluetti_dongle_set_hfree(bool on);
bool bluetti_dongle_wakes(void);         // ... and wakes the hotspot by itself: the phone's Wi-Fi is looked for whatever the choice (but "home only")
bool bluetti_dongle_hfree_ready(void);   // ... and in use, with a phone paired
void bluetti_dongle_siri(bool byItself = false, bool off = false);  // presses the Siri button of a headset on the iPhone linked over Bluetooth
// Is the iPhone's sharing on (hands-free only)? Asks for its net over Bluetooth for a moment.
bool bluetti_dongle_probe(void);
int bluetti_dongle_probe_result(void);   // 0 running, 1 an address came: on, 2 closed every time, 3 anything else
bool bluetti_dongle_probe_known(void);   // this pairing has got an address before: a "closed" says something
void bluetti_dongle_ring(void);      // Siri is told to set a 15 s timer: a lost iPhone rings, also when locked or silent
int bluetti_dongle_ring_state(void);  // as bluetti_dongle_siri_state, of the last ring; 0 = none
bool bluetti_dongle_siri_busy(void);
void bluetti_dongle_rush(int sec);  // for so long the iPhone is called without a pause
bool bluetti_dongle_siri_elsewhere(void);  // it did not work because the iPhone gave its sound to another device (car audio)
int bluetti_dongle_siri_shown(void);  // the same for the screen: stays "not near" while it looks on and on
int bluetti_dongle_siri_state(void);  // 0 nothing yet, 1 waits for the link, 2 asking, 3 Siri was called, 4 did not work, 5 the iPhone was not reached, 6 it is in a call
void bluetti_dongle_now(void);     // link for 15 min even while on the home Wi-Fi (to try it)
void bluetti_dongle_info(dongle_info_t *out);

#ifdef __cplusplus
}
#endif
