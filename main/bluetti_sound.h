// Short UI beeps on the Tab5 speaker (ES8388 codec via the espp BSP), echoing
// the CoreS3 feedback sounds. All no-ops if audio init fails.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void bluetti_sound_begin(void);        // init codec/speaker (call once at boot)
void bluetti_sound_set_volume(int pct);  // 0-100 output volume
void bluetti_sound_tap(void);    // light tap / navigation
void bluetti_sound_ac(void);     // AC toggled
void bluetti_sound_dc(void);     // DC toggled
void bluetti_sound_led(void);    // light mode changed
void bluetti_sound_error(void);  // action refused (e.g. not connected)
bool bluetti_sound_voice(const int16_t *mono48k, size_t n, int vol);  // waits until it is played; no beeps meanwhile

#ifdef __cplusplus
}
#endif
