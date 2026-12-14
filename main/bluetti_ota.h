// Over-the-air (OTA) firmware update for Tab5.
//
// Two channels live under one public GitHub path:
//   .../ota/release/   general users
//   .../ota/beta/      test builds (initial flash is password-gated on the web)
// The channel is compiled into the firmware (FW_CHANNEL in bluetti_ota.cpp), so
// a release unit only ever pulls release builds and never sees beta.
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

// Mark the running image valid (cancels the rollback watchdog). Call once early
// in app_main, after the core subsystems have started OK.
void bluetti_ota_begin(void);

const char *bluetti_ota_version(void);  // this build's version, e.g. "2026-12-15"
const char *bluetti_ota_channel(void);  // "release" or "beta"

void bluetti_ota_check(void);           // async: fetch latest version, set state
void bluetti_ota_apply(void);           // async: download, write, reboot on success

ota_state_t bluetti_ota_state(void);
int bluetti_ota_progress(void);         // 0-100 while OTA_UPDATING
const char *bluetti_ota_latest(void);   // remote version string (valid when AVAILABLE)
const char *bluetti_ota_error(void);    // short error text (valid when OTA_ERROR)

#ifdef __cplusplus
}
#endif
