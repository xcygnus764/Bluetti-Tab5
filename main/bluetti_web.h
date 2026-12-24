// Web + Siri remote control for Tab5, mirroring the CoreS3 build: an HTTP
// server on port 80 reachable at http://bluetti.local (mDNS), a small phone
// browser control page, and /api/* endpoints an iPhone "電源" shortcut calls
// so Siri can switch AC/DC, read status, switch the shown unit, and dim the
// external light. Started once Wi-Fi has an IP.
#pragma once
void bluetti_web_tick(void);  // about once a second

#ifdef __cplusplus
extern "C" {
#endif

void bluetti_web_name_tick(void);  // about once a second: keeps bluetti.local
void bluetti_web_begin(void);  // start httpd + mDNS (idempotent)
const char *bluetti_web_host(void);  // the mDNS name it answers to ("bluetti", or "bluetti-2" when taken), "" before Wi-Fi

// implemented in main.cpp — UI state the web handlers need
int ui_active_unit(void);
void ui_set_active_unit(int i);
int ui_next_unit(void);          // Tab5 unit index, or 1000 + (k * 100 + st) for a CoreS3 child's unit
int ui_active_remote(void);      // the child's unit on screen (k * 100 + st), -1 = a Tab5 unit
void ui_set_active_remote(int code);
float ui_remwh(int i);             // integrated remaining Wh, -1 if unknown
void ui_set_clock_epoch(long epoch);  // set RTC from the phone's clock
// operation history (EVENTS.TXT on the SD card); safe to call from any task
void ui_event(int unit, const char *text, const char *src);
// which: 0 AC, 1 DC, 2 built-in light (value = on/off, or light mode 0-3)
void ui_event_output(int unit, int which, int value, const char *src);

#ifdef __cplusplus
}
#endif
