// Per-unit rolling history of SOC and power, kept in RAM for the stats charts.
// Samples are throttled (see .cpp), so BT_TREND_CAP points cover a useful window.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define BT_TREND_UNITS 4
#define BT_TREND_CAP 120

// Record a sample for a unit (ignored if called again too soon for that unit).
void bluetti_trend_sample(int unit, int soc, int inW, int outW);

// Number of stored samples for a unit.
int bluetti_trend_count(int unit);

// Copy stored samples (oldest first) into caller arrays (each >= BT_TREND_CAP,
// or NULL to skip). Returns the number copied.
int bluetti_trend_get(int unit, int *soc, int *inW, int *outW);

// Session peaks for a unit: highest in/out watts and lowest SOC seen.
void bluetti_trend_peaks(int unit, int *peakInW, int *peakOutW, int *minSoc);

#ifdef __cplusplus
}
#endif
