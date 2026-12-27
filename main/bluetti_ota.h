// Over-the-air (OTA) firmware update for Tab5.
//
// Two channels live under one public GitHub path:
//   .../ota/release/   general users
//   .../ota/beta/      test builds (initial flash is password-gated on the web)
// The build's channel (FW_CHANNEL in bluetti_ota.cpp) is the default; the user
// can switch on the FIRMWARE screen (to beta only with the beta word, the same
// one the beta web flasher asks for).
//
// Brick-safety: the new image is written to the INACTIVE OTA partition; the
// running firmware is untouched until the image is fully downloaded and
// verified. A failed/interrupted update simply reboots into the current
// firmware. Bootloader rollback (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE) reverts
// automatically if a new image fails to boot. The USB web-flasher is always
// the ultimate recovery.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  OTA_IDLE = 0,   // nothing happening
  OTA_CHECKING,   // fetching the version file
  OTA_UPTODATE,   // checked: already newest
  OTA_AVAILABLE,  // checked: a different version is published
  OTA_UPDATING,   // downloading + writing the image
  OTA_DONE,       // written OK; about to reboot
  OTA_ERROR       // check or update failed (see bluetti_ota_error)
} ota_state_t;

// Detect an update that the bootloader rolled back. Call once after NVS init.
void bluetti_ota_boot_check(void);
bool bluetti_ota_rolled_back(void);     // true for this boot if the last update was reverted
const char *bluetti_ota_slot(void);     // running partition, "ota_0" / "ota_1"
bool bluetti_ota_old_layout(void);     // true on the pre-grow 6 MB app slot (needs USB/web migration)

// Mark the running image valid (cancels the rollback watchdog). Call once in
// app_main after display, SD and settings are up, BEFORE the C6 radio starts: a
// one-off radio start failure must not revert a good update.
void bluetti_ota_begin(void);
// An update asked for before the last restart: true = this start is for it (skip
// the camera, the children and the stations), then bluetti_ota_boot_update_go().
bool bluetti_ota_boot_update(void);
void bluetti_ota_boot_update_go(void);  // waits for Wi-Fi, then downloads and installs

const char *bluetti_ota_version(void);  // this build's version, e.g. "2026-12-15"
const char *bluetti_ota_channel(void);  // "release" or "beta"
const char *bluetti_ota_build_channel(void);  // channel this firmware was built for
// Switch the channel (FIRMWARE screen). False while an update is running.
bool bluetti_ota_set_channel(const char *ch);

void bluetti_ota_check(void);           // async: fetch latest version, set state
void bluetti_ota_apply(void);           // async: download the latest, write, reboot on success
void bluetti_ota_apply_version(const char *ver);  // async: install a specific recent build (beta downgrade)

// Recent-version list for the beta downgrade picker (ota/<channel>/versions.txt).
void bluetti_ota_list_fetch(void);      // async: fetch the recent version list
int bluetti_ota_list_state(void);       // -1 loading, -2 error, >=0 = number of versions
const char *bluetti_ota_list_item(int i);  // version string for row i (0..count-1)

ota_state_t bluetti_ota_state(void);
int bluetti_ota_progress(void);
void bluetti_ota_bars(int *dl, int *wr);  // while updating: download % and flash write %
const char *bluetti_ota_latest(void);   // remote version string (valid when AVAILABLE)
const char *bluetti_ota_error(void);    // short error text (valid when OTA_ERROR)
// Background download of the version found: 0 none, 1 downloading (*pct), 2 ready, 3 failed.
int bluetti_ota_prefetch(int *pct);

#ifdef __cplusplus
}
#endif

// Internal RAM in pieces: total free, the three largest free blocks and how many
// free blocks there are (KB). Walks the heap: for occasional use only.
#ifdef __cplusplus
extern "C" {
#endif
void bluetti_heap_blocks(int *freeKB, int *b1, int *b2, int *b3, int *nfree);
void bluetti_heap_text(char *out, int n);  // "free 104K, largest 44K 31K 12K, 57 pieces"
#ifdef __cplusplus
}
#endif
