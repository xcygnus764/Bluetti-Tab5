// Power management: full speed while someone uses the Tab5 or a heavy job runs,
// slower when nobody touches it, slowest (and Wi-Fi in deeper power save) while
// the screen is off. A touch brings full speed back at once.
#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
void bluetti_power_begin(void);           // start-up: full speed until the first idle
void bluetti_power_touch(void);           // UI task: a finger on the screen
void bluetti_power_job(bool on);          // any task: a heavy job starts / ends (counted)
void bluetti_power_tick(unsigned idle_ms, bool screen_off);  // UI loop
void bluetti_power_set_enabled(bool on);  // SETTINGS: power save on / off (saved)
bool bluetti_power_enabled(void);
const char *bluetti_power_mode(void);     // "MAX", "ECO" or "SLEEP"
#ifdef __cplusplus
}
#endif
