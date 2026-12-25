C6 firmware 2.13.83 (test) = 2.13.82 (../c6-2.13.82-tx-wait.patch) plus counters for the speed page.
dp_stat.c/.h and main/c6_stat.h go into slave/main (and into its CMakeLists.txt). Hooks: wifi_tx_with_retry()
counts packets and the time without a free send buffer, send_to_host_queue() the packets up, app_main calls
dp_stat_init(), the esp_wifi_init wrapper dp_stat_cfg(). sdkconfig: ESP_WIFI_ENABLE_WIFI_TX_STATS,
FREERTOS_USE_TRACE_FACILITY, FREERTOS_GENERATE_RUN_TIME_STATS.

C6 firmware 2.13.84 (test) = 2.13.83, and wifi_tx_with_retry() waits up to 300 ms (was 100 tries of 1 ms) for a
send buffer before it takes the interface for stuck (3 ms per packet from then on), measured by the clock:
`const int64_t most_us = stuck[k] ? 3000 : 300000;` and `while (esp_timer_get_time() - t0 < most_us)`.
