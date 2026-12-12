// Web + Siri remote control for Tab5, mirroring the CoreS3 build: an HTTP
// server on port 80 reachable at http://bluetti.local (mDNS), a small phone
// browser control page, and /api/* endpoints an iPhone "電源" shortcut calls
// so Siri can switch AC/DC, read status, switch the shown unit, and dim the
// external light. Started once Wi-Fi has an IP.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void bluetti_web_begin(void);  // start httpd + mDNS (idempotent)

// implemented in main.cpp — UI state the web handlers need
int ui_active_unit(void);
void ui_set_active_unit(int i);
int ui_next_unit(void);
float ui_remwh(int i);             // integrated remaining Wh, -1 if unknown
void ui_set_clock_epoch(long epoch);  // set RTC from the phone's clock
// operation history (EVENTS.TXT on the SD card); safe to call from any task
void ui_event(int unit, const char *text, const char *src);
// which: 0 AC, 1 DC, 2 built-in light (value = on/off, or light mode 0-3)
void ui_event_output(int unit, int which, int value, const char *src);

#ifdef __cplusplus
}
#endif
