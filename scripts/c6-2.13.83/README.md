C6 firmware 2.13.83 (test) = 2.13.82 (../c6-2.13.82-tx-wait.patch) plus counters for the speed page.
dp_stat.c/.h and main/c6_stat.h go into slave/main (and into its CMakeLists.txt). Hooks: wifi_tx_with_retry()
counts packets and the time without a free send buffer, send_to_host_queue() the packets up, app_main calls
dp_stat_init(), the esp_wifi_init wrapper dp_stat_cfg(). sdkconfig: ESP_WIFI_ENABLE_WIFI_TX_STATS,
FREERTOS_USE_TRACE_FACILITY, FREERTOS_GENERATE_RUN_TIME_STATS.
