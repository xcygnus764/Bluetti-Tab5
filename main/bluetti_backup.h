// Mirror the device's settings (registered units, per-slot caps/standby,
// brightness, sleep, Wi-Fi creds, energy totals) to the SD card, and restore
// them automatically after a firmware reflash wipes NVS — like the CoreS3
// build. No-op when no SD card is present.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Call right after the SD card is mounted and BEFORE anything loads from NVS.
// If NVS has no registered units but a backup exists on SD, copies the backup
// into NVS so the normal load paths pick it up. Returns true if it restored.
bool bluetti_backup_restore_if_needed(void);

// Force-restore: overwrite ALL settings from the SD backup (manual button).
// Returns the number of keys written, or -1 if no valid backup. A reboot is
// needed afterwards for running modules (BLE units, Wi-Fi) to pick up the change.
int bluetti_backup_restore_all(void);

void bluetti_backup_save(void);  // write current NVS settings to SD now
void bluetti_backup_tick(void);  // periodic auto-save (call from the main loop)

#ifdef __cplusplus
}
#endif
