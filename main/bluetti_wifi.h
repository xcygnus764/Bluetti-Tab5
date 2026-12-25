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
bw_state_t bluetti_wifi_state(void);     // BW_CONNECTED also while only the Bluetooth hotspot link is up
bool bluetti_wifi_real(void);            // the Wi-Fi itself is connected
void bluetti_wifi_dns(const char *btGw);  // both nets up: the Wi-Fi's name servers again, the iPhone as the second
const char *bluetti_bt_net_ip(void);     // the address there
bool bluetti_bt_net_up(void);            // the iPhone over Bluetooth is there, used or not
// Two Tab5s in one place: each its own number (1-4), so that names and addresses do
// not clash. 1 = as ever: bluetti.local, "Display Plus", 192.168.4.1. 2 = bluetti-2.local,
// "Display Plus 2", 192.168.14.1 ... Valid from the next restart.
int bluetti_tab_no(void);
int bluetti_tab_no_saved(void);
void bluetti_tab_no_set(int n);
const char *bluetti_tab_host(void);  // without .local
const char *bluetti_tab_name(void);  // for Bluetooth
const char *bluetti_share_ip(void);  // the Tab5 on its own Wi-Fi
const char *bluetti_wifi_sta_ip(void);   // the Wi-Fi's own address
bool bluetti_net_usb_main(void);         // the phone is there over the cable and over its Wi-Fi, the cable is used
void bluetti_wifi_way_tick(void);        // about once a second: the way out, and the devices' connections after a change
bool bluetti_net_is_bt(void);            // the net is the iPhone over Bluetooth
void bluetti_wifi_bt_net(const char *ip);  // from the dongle: up with this address, nullptr = down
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
// 0 home only, 1 phone only, 2 home first, 3 phone first, 4 hotspot mode (no longer offered, read as 5): home
// whenever it is in range, else the phone's hotspot, looked for all the time
// (bluetti_tether.cpp moves between the two)
// 5 hybrid: Wi-Fi as in 4, and the iPhone stays linked over Bluetooth (USB dongle)
// all the time, ready to carry the net the moment the Wi-Fi is lost
int bluetti_wifi_width(void);         // our own net: 0 = Wi-Fi 6, 20 MHz; 2 = Wi-Fi 4, 20 MHz; 1 = Wi-Fi 4, 40 MHz (next start)
void bluetti_wifi_width_set(int w);
int bluetti_wifi_mode(void);
int bluetti_wifi_mode_child(void);         // the same for a CoreS3
void bluetti_wifi_set_mode(int m);
void bluetti_wifi_tick(void);              // call about once a second (UI loop)

// For the hotspot helper (bluetti_tether.cpp).
int bluetti_wifi_hotspot_slot(void);       // the saved network that is an iPhone hotspot, -1 = not known yet
void bluetti_wifi_near_home(bool on);      // the home network was heard: do not go straight back to the hotspot
void bluetti_wifi_auto_pref(int slot);     // the helper alone moves between the networks, this one first (-1 = usual rules)
void bluetti_wifi_hold(bool on);           // the helper drives: the usual retries rest
void bluetti_wifi_rest(void);              // join nothing until the next look or join
void bluetti_wifi_look(int slot);          // is that saved network in range? (while held, or while connected)
bool bluetti_wifi_seen(int slot, int sec);  // any search heard that saved network in the last sec seconds
int bluetti_wifi_look_result(void);        // -1 still looking, 0 no, 1 yes
bool bluetti_wifi_joining(void);           // the helper's join is under way
int bluetti_wifi_look_rssi(void);          // its signal, when it was there
void bluetti_wifi_join(int slot);          // join it and keep trying (takes the hold)
bool bluetti_wifi_signal(bool on, const char *ssid, const char *pass);  // the Tab5's own small network, as a signal to the iPhone
// Share the net: the Tab5's own Wi-Fi for other devices. What they send goes out
// over whatever net the Tab5 has at that moment (home, phone, Bluetooth).
void bluetti_share_set(bool on);           // kept over a restart
bool bluetti_share_on(void);
bool bluetti_share_running(void);
int bluetti_share_clients(void);
void bluetti_wifi_free_note(bool f);  // every ~2 s: the radio is free of Bluetooth links; remembered for the next start
int bluetti_wifi_channel(void);             // the channel in use: joined, or sharing; 0 = none
bool bluetti_share_big(void);  // the Wi-Fi was started with the bigger buffers (sharing was on at the start)
void bluetti_share_note(bool fast);  // one log line: full speed for the sharing on / off
const char *bluetti_share_ssid(void);      // made on this Tab5, never logged
const char *bluetti_share_pass(void);
const char *bluetti_share_error(void);
int bluetti_share_ch_find(void);  // look for the quietest channel now: 0 begun, 1 not possible (joined to a Wi-Fi), 2 busy, 3 not sharing
bool bluetti_share_ch_busy(void);
int bluetti_share_channel(void);
bool bluetti_share_ch_loads(int out[3]);  // how much was around 1, 6 and 11 at the last look
int bluetti_wifi_signal_stations(void);    // phones on it now

#ifdef __cplusplus
}
#endif
