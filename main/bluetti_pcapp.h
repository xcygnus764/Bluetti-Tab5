// Download the Windows app (DisplayPlusCollector.exe) to the SD card.
#pragma once

#define PCAPP_FILE "/sdcard/PC/DPCOLL.EXE"

enum { PCAPP_IDLE = 0, PCAPP_BUSY, PCAPP_DONE, PCAPP_ERROR };

void bluetti_pcapp_start(void);   // now (the SD screen button)
void bluetti_pcapp_tick(bool sdOk);  // from the screen loop: keeps the card up to date
int bluetti_pcapp_state(void);
int bluetti_pcapp_pct(void);         // 0..100 while busy
const char *bluetti_pcapp_error(void);
