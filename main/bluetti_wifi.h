// Wi-Fi STA for Tab5 (ESP32-P4): Wi-Fi runs on the ESP32-C6 co-processor and
// is reached through esp_wifi_remote over the same esp-hosted SDIO link that
// already carries BLE. Everything here is additive and non-blocking: if the
// co-processor firmware can't do Wi-Fi, the stack simply reports unavailable
// and BLE keeps working.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  BW_OFF = 0,      // stack not started
  BW_IDLE,         // up, no connection attempt
  BW_CONNECTING,   // associating / getting IP
  BW_CONNECTED,    // has IP
  BW_FAILED        // gave up after retries
} bw_state_t;

void bluetti_wifi_begin(void);          // init stack; auto-connect if creds saved
bool bluetti_wifi_available(void);      // false if the stack couldn't start (C6 fw)
bw_state_t bluetti_wifi_state(void);
const char *bluetti_wifi_ssid(void);    // current / target SSID ("" if none)
const char *bluetti_wifi_ip(void);      // "0.0.0.0" until connected

void bluetti_wifi_scan_start(void);     // async scan of nearby APs
bool bluetti_wifi_scanning(void);
int bluetti_wifi_scan_count(void);
bool bluetti_wifi_scan_get(int idx, char *ssid, int n, int *rssi, bool *locked);

void bluetti_wifi_connect(const char *ssid, const char *pass);  // saves + connects
void bluetti_wifi_forget(void);         // drop saved creds + disconnect

// Two saved networks: slot 0 master, slot 1 slave.
void bluetti_wifi_connect_slot(int slot, const char *ssid, const char *pass);  // save into slot + connect now
void bluetti_wifi_forget_slot(int slot);
const char *bluetti_wifi_saved(int slot);  // saved SSID ("" if none)
const char *bluetti_wifi_saved_pass(int slot);  // its password (only for handing to a paired CoreS3)
int bluetti_wifi_slot(void);               // slot in use / being tried
int bluetti_wifi_mode(void);               // 0 master only, 1 slave only, 2 master first, 3 slave first
void bluetti_wifi_set_mode(int m);
void bluetti_wifi_tick(void);              // call about once a second (UI loop)
// Power test (DIAGNOSTICS): radio's Wi-Fi off until resumed or the next start
void bluetti_wifi_pause(bool off);
bool bluetti_wifi_paused(void);

#ifdef __cplusplus
}
#endif
