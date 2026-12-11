// Energy statistics: integrate the station's in/out power over time into
// today / month / year buckets, persisted to NVS.
//
// Note: rollover uses the system clock. Until it's set from a real time source
// (RTC/NTP), "today/month/year" count from boot time rather than the calendar.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  float todayIn, todayOut;   // Wh
  float monthIn, monthOut;   // Wh
  float yearIn, yearOut;     // Wh
} bluetti_stats_t;

void bluetti_stats_begin(void);                 // load from NVS
void bluetti_stats_sample(int inW, int outW);   // call on each live poll
void bluetti_stats_get(bluetti_stats_t *out);
void bluetti_stats_reset(void);

#ifdef __cplusplus
}
#endif
