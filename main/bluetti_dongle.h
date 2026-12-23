// A USB Bluetooth dongle on the Tab5's USB-A jack: first step, look at it.
// Finds the dongle (USB class E0/01/01), asks its radio who it is and lets it
// search for classic Bluetooth devices once. Nothing is paired or stored.
// Started only when its screen is opened (SETTINGS > DIAGNOSTICS).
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
  DG_SEARCHING,
  DG_FAILED,
} dongle_state_t;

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
  int found, phones;      // last search: devices, of them phones (-1 = none yet)
  char err[48];
  unsigned sig;           // changes with any of the above
} dongle_info_t;

void bluetti_dongle_start(void);   // once; later calls do nothing
void bluetti_dongle_search(void);  // about 6 s
void bluetti_dongle_info(dongle_info_t *out);

#ifdef __cplusplus
}
#endif
