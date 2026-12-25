// The owner's own recorded words from the Tab5's speaker ("Hey Siri, Personal Hotspot
// on"): a sleeping iPhone hotspot goes on the air again. The recording comes in through
// http://bluetti.local/voice and stays on the SD card, in no log and no backup.
#pragma once
#include <stddef.h>
#include <stdint.h>
bool bluetti_voice_have(void);             // the chosen voice is on the SD card
bool bluetti_voice_has(int k);             // 0: the owner's own voice, 1: a machine voice
int bluetti_voice_which(void);
void bluetti_voice_set_which(int k);
bool bluetti_voice_play(const char *why);  // false: nothing recorded, or playing already
bool bluetti_voice_ask(bool off = false);   // or "... off".   the machine voice built in: "Personal Hotspot on", for a Siri that listens already
bool bluetti_voice_busy(void);
void bluetti_voice_mark(void);             // Siri was called another way: the search for the phone's Wi-Fi begins
int64_t bluetti_voice_at(void);            // ms since the start when it was last played, 0 = never
bool bluetti_voice_auto(void);
bool bluetti_voice_home_off(void);         // at home Siri switches the sharing off again
void bluetti_voice_set_home_off(bool on);
bool bluetti_voice_due(void);              // the sharing may be on: kept over a restart
void bluetti_voice_set_due(bool on);
void bluetti_voice_set_auto(bool on);
int bluetti_voice_vol(void);
void bluetti_voice_set_vol(int pct);
void bluetti_voice_hours(int *from, int *to);  // quiet hours for playing by itself
void bluetti_voice_set_hours(int from, int to);
bool bluetti_voice_quiet(void);            // now
bool bluetti_voice_save(int k, const int16_t *pcm, size_t n);  // 48 kHz mono
void bluetti_voice_delete(void);           // the own recording
