#pragma once
#include <stdint.h>
#include "esp_wifi.h"
extern volatile uint32_t dp_ap_pk, dp_sta_pk, dp_up_pk, dp_bytes, dp_wait_us, dp_waited, dp_dropped;
void dp_stat_init(void);
void dp_stat_cfg(const wifi_init_config_t *c);  /* the Wi-Fi's settings as they were really used */
