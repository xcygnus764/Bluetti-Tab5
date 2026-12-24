// Firmware for the CoreS3 sub unit: look up the newest version on GitHub,
// download it and write it over the USB-A cable (bluetti_relay_flash).
// Works with any CoreS3, also one that runs another program.
#pragma once
#include <stdbool.h>

typedef enum {
  SUBFW_IDLE = 0,
  SUBFW_CHECKING,
  SUBFW_READY,     // checked: bluetti_subfw_latest() is valid
  SUBFW_DOWNLOAD,  // from here to VERIFY: busy writing
  SUBFW_CONNECT,
  SUBFW_ERASE,
  SUBFW_WRITE,
  SUBFW_VERIFY,
  SUBFW_DONE,
  SUBFW_ERROR
} subfw_state_t;

void bluetti_subfw_check(void);      // async
void bluetti_subfw_install(void);    // async; needs READY, DONE, or an ERROR after a check
subfw_state_t bluetti_subfw_state(void);
bool bluetti_subfw_busy(void);       // downloading or writing
int bluetti_subfw_progress(void);    // 0-100 in DOWNLOAD and WRITE
int bluetti_subfw_latest(void);      // published number, 0 = not known
const char *bluetti_subfw_error(void);
// Which program: 0 = sub unit (default), 1 = standalone CoreS3 (bluetti-cores3, the
// Tab5's channel), 2 = StickS3 Wi-Fi relay (relay-sticks3/). 1 and 2: the version is text (bluetti_subfw_version_text).
void bluetti_subfw_set_kind(int kind);
int bluetti_subfw_kind(void);
const char *bluetti_subfw_version_text(void);
