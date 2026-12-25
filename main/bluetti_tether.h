// iPhone hotspot helper. Away from the home Wi-Fi the Tab5 calls the paired
// iPhone over Bluetooth; the iPhone's own Shortcuts automation ("when Display
// Plus connects: Personal Hotspot on") does the rest, and the Tab5 joins it.
//
// The iPhone only links by itself, and only offers a device to Shortcuts, when
// it is paired in Settings > Bluetooth, and it only lists accessories there:
// so the Tab5 shows itself as a media remote with one key that it never
// presses. Nothing is typed or sent to the phone.
//
// Off (the default) nothing of this is started: no services, no adverts, no
// stored keys.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  TET_OFF = 0,
  TET_RESTART,   // switched on: the Bluetooth part starts with the next start
  TET_UNPAIRED,
  TET_PAIRING,
  TET_NO_HS,     // which saved network is the hotspot is not known yet
  TET_ONLINE,
  TET_LOOKING,
  TET_CALLING,
  TET_NO_LINK,   // no Bluetooth link free to call with
  TET_LINKED,    // the iPhone answered: waiting for its hotspot
  TET_NO_SIGNAL, // the Wi-Fi signal network did not start
} tether_state_t;

void bluetti_tether_setup(void);    // before the Bluetooth host starts
void bluetti_tether_synced(void);   // the radio is ready
bool bluetti_tether_enabled(void);
bool bluetti_tether_started(void);  // its Bluetooth part runs (it advertises to the iPhone)
void bluetti_tether_set_enabled(bool on);
void bluetti_tether_pair_start(void);  // show up in the iPhone's Bluetooth list for 2 min
int bluetti_tether_pair_left(void);    // seconds
bool bluetti_tether_paired(void);
void bluetti_tether_forget(void);
void bluetti_tether_pause(bool on);    // the Wi-Fi screen is open
bool bluetti_tether_on_hotspot(void);  // on the iPhone's hotspot, and another network is saved
void bluetti_tether_share_off(void);  // Siri is asked to stop the sharing; at home it is then checked, repeated up to 3 times and logged
void bluetti_tether_go_home(void);     // leave it for the other saved network now
// How the iPhone is called: 0 Bluetooth, 1 a small Wi-Fi network of the Tab5's own.
int bluetti_tether_method(void);
void bluetti_tether_set_method(int m);
// Bluetooth: what kind of device the Tab5 says it is (the iPhone lists some kinds only).
int bluetti_tether_look(void);
int bluetti_tether_look_count(void);
const char *bluetti_tether_look_name(int i);
void bluetti_tether_set_look(int i);   // forgets the paired iPhone: it must be paired again
// Wi-Fi signal: its name, and the text for a QR the iPhone's camera joins it with.
const char *bluetti_tether_signal_name(void);
void bluetti_tether_signal_qr(char *out, int n);
tether_state_t bluetti_tether_state(void);
int bluetti_tether_calls(void);        // times the iPhone answered since the start
int bluetti_tether_links(void);        // Bluetooth links in use (0 or 1)

#ifdef __cplusplus
}
#endif
