// External light on Tab5 Grove Port.A (G53 SIG) via a Seeed Grove-MOSFET.
// 12V/5V LED dimmed with LEDC PWM, level 0-10. Separate from the BLUETTI's
// own built-in LED (which is the dashboard "LED" button, register 2007).
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void bluetti_light_begin(void);   // set up the PWM (call once at boot)
void bluetti_light_set(int level);  // 0 = off .. 10 = full
int bluetti_light_get(void);

#ifdef __cplusplus
}
#endif
