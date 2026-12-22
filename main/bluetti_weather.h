// Outside temperature from the weather (Open-Meteo, no account or key) at a
// "home" spot set once on the /weather page, shown in the status bar for
// everyone. In the hidden PRIUS mode it stands in while the car is off (its
// ECUs sleep then). Nothing is requested until a home spot is set.
// Fetched about every 15 min, only while the Tab5 is on the Wi-Fi that was
// in use when home was set (i.e. the car is at home). The spot stays on the
// Tab5 (NVS); it is only sent to Open-Meteo, as part of the request.
#pragma once
#include <stdbool.h>

void bluetti_weather_start(void);
// Home spot in 1/100000 degrees. False if none is set.
bool bluetti_weather_home(int *lat_e5, int *lon_e5, char *ssid, int ssid_n);
// Area name when home was set by postal code ("" otherwise).
const char *bluetti_weather_place(void);
// Set (and save) home; the current Wi-Fi network becomes the "home" network.
void bluetti_weather_set_home(int lat_e5, int lon_e5);
void bluetti_weather_clear(void);
// any = true: the weather is read on every Wi-Fi; false: only on the Wi-Fi joined now
void bluetti_weather_set_any(bool any);
bool bluetti_weather_away(void);  // a home Wi-Fi is set and the Tab5 is on another one (no readings)
// Home from a 7-digit Japanese postal code (no hyphen), looked up with the
// HeartRails Geo API by the weather task. False if the code is not 7 digits.
bool bluetti_weather_lookup(const char *zip7);
// 0 idle, 1 looking up, 2 found (home is then set - call from a task that may
// write NVS, e.g. the web server), 3 not found / no connection. place: the
// area name of the last find (UTF-8), "" if none.
int bluetti_weather_lookup_state(char *place, int n);
// Last outside temperature x10 degC and its age in seconds. False if none yet.
bool bluetti_weather_temp(int *t10, int *age_s);
