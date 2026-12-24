// A USB Bluetooth dongle on the USB-C socket of the CoreS3, through a USB-C to USB-A
// adapter. Only in the CoreS3 build (CONFIG_RELAY_CORES3): the StickS3 cannot feed its socket.
#pragma once
#include <stdint.h>

#include "esp_netif.h"

enum dongle_state_t {
  DG_START = 0,
  DG_COMPUTER,  // a computer or the Tab5 is on the socket
  DG_FED,       // something else feeds the socket: we do not
  DG_NOUSB,
  DG_LOOKING,
  DG_NONE,
  DG_OTHER,     // something, but no Bluetooth dongle
  DG_ASKING,
  DG_READY,
  DG_FAILED,
  DG_PHONE,     // an iPhone (USB tethering, trial): see phone
};
struct dongle_info_t {
  dongle_state_t state;
  uint16_t vid, pid;
  uint8_t hci, lmp;
  uint16_t hciRev, maker, lmpSub;
  uint8_t mac[6];
  bool haveInfo, classic, le;
  uint16_t aclLen, aclNum, leLen, leNum;
  int rom;
  char err[48];
  char phone[64];        // DG_PHONE: how far it is
  // the iPhone's Bluetooth tethering
  int pan;               // PanSt: 0 not linked, 1 calling, 2 securing, 3 opening, 4 up
  int panErr;
  bool paired, keyLost, pairing, ask, net;
  uint32_t number;       // to compare, while ask
  int restMs;            // the link rests: they meet this often, 0 = awake
  int nph;               // phones heard while pairing
  char ph[4][32];
  unsigned sig;
};
void dongle_begin(void (*say)(const char *));  // say = one line for the log
void dongle_look(void);                        // feed the socket for 8 s and look again
void dongle_info(dongle_info_t *o);
void dongle_rest(bool on);        // the Wi-Fi has the net: the link to the phone may rest
void dongle_pair(bool on);        // listen for phones for 2 min / stop
uint32_t dongle_up(void);         // bytes sent over it
void dongle_pick(int k);
void dongle_answer(bool yes);
void dongle_forget(void);
void dongle_bye(void);            // before a restart: hang up properly
esp_netif_t *dongle_netif(void);  // the net over it, nullptr = not there
void dongle_counts(uint32_t *all, uint32_t *none);  // answers on the iPhone's network interface, and those with nothing in them
bool dongle_usb(void);             // the way out is the iPhone's USB tethering, not Bluetooth
bool dongle_bus_out(void);         // the 5 V on DC socket and Grove are ours (from the battery)
