idf_component_register(
    SRCS
        "main.cpp"
        "bluetti_crypto.cpp"
        "bluetti_modbus.cpp"
        "bluetti_ble.cpp"
        "bluetti_light.cpp"
        "bluetti_stats.cpp"
        "bluetti_trend.cpp"
        "bluetti_wifi.cpp"
    INCLUDE_DIRS "."
    # mbedtls: AES/MD5/SHA256/ECP/ECDSA/ECDH for the BLUETTI handshake.
    # esp_hw_support: esp_fill_random().
    # espp__m5stack-tab5: the Tab5 BSP (display/touch/power).
    # bt: NimBLE host (controller is the C6 via esp-hosted VHCI).
    # espressif__esp_hosted: P4<->C6 SDIO transport that carries the HCI.
    # esp_driver_ledc: PWM for the external light on Port.A.
    # nvs_flash: persist the energy statistics.
    # esp_wifi_remote + esp_netif + esp_event: Wi-Fi STA on the C6 over esp-hosted.
    REQUIRES mbedtls esp_hw_support espp__m5stack-tab5 bt espressif__esp_hosted esp_driver_ledc nvs_flash esp_timer espressif__esp_wifi_remote esp_netif esp_event
)
