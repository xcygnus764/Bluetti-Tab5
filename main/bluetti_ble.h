// BLE bring-up for Tab5 (ESP32-P4).
//
// The P4 has no radio: the NimBLE *host* runs here and the HCI is carried to
// the ESP32-C6 controller over SDIO by esp-hosted (VHCI transport).
//
// This first stage only SCANS and logs advertising devices, flagging anything
// that looks like a BLUETTI (service 0xFF00 or an AORA/BLUETTI name), to prove
// the P4<->C6 radio path works before we build the full client.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Initialise the NimBLE host (over esp-hosted VHCI) and start a scan.
// Non-fatal: logs and returns if the host can't start, so the UI keeps running.
void bluetti_ble_start(void);

#ifdef __cplusplus
}
#endif
