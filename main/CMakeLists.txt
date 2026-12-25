idf_component_register(
    SRCS
        "main.cpp"
        "bluetti_crypto.cpp"
        "bluetti_modbus.cpp"
        "bluetti_ble.cpp"
        "bluetti_obd.cpp"
        "bluetti_remote.cpp"
        "bluetti_weather.cpp"
        "bluetti_logsend.cpp"
        "font_jp14.c" "font_jp20.c" "font_jp28.c" "font_jp48.c"
        "bluetti_relay.cpp"
        "bluetti_subfw.cpp"
        "bluetti_c6.cpp"
        "bluetti_light.cpp"
        "bluetti_stats.cpp"
        "bluetti_trend.cpp"
        "bluetti_wifi.cpp"
        "bluetti_tether.cpp"
        "bluetti_dongle.cpp"
        "bluetti_web.cpp"
        "bluetti_sound.cpp"
        "bluetti_voice.cpp"
        "bluetti_mic.cpp"
        "bluetti_wake.cpp"
        "bluetti_power.cpp"
        "bluetti_speed.cpp"
        "bluetti_backup.cpp"
        "bluetti_ota.cpp"
        "bluetti_pcapp.cpp"
        "bluetti_dpc.cpp"
        "bluetti_crash.cpp"
    EMBED_FILES "donate.bin" "support.bin" "siri_cmd.bin" "siri_cmd8.bin" "siri_off8.bin" "siri_ring8.bin" "wake_test.bin"   # RGB565: opening screen 800x384 + support-chat QR 640x480
    INCLUDE_DIRS "."
    LDFRAGMENTS "linker.lf"
    # mbedtls: AES/MD5/SHA256/ECP/ECDSA/ECDH for the BLUETTI handshake.
    # esp_hw_support: esp_fill_random().
    # espp__m5stack-tab5: the Tab5 BSP (display/touch/power).
    # bt: NimBLE host (controller is the C6 via esp-hosted VHCI).
    # espressif__esp_hosted: P4<->C6 SDIO transport that carries the HCI.
    # esp_driver_ledc: PWM for the external light on Port.A.
    # nvs_flash: persist the energy statistics.
    # esp_wifi_remote + esp_netif + esp_event: Wi-Fi STA on the C6 over esp-hosted.
    # esp_http_server + mdns: web control page + Siri API at http://bluetti.local
    # qrcode: render the shortcut install QR on /shortcuts.
    # app_update + esp_https_ota + esp_http_client: OTA firmware update over Wi-Fi.
    REQUIRES usb espressif__usb_host_cdc_acm esp_pm app_update esp_https_ota esp_http_client mbedtls esp_hw_support espp__m5stack-tab5 bt espressif__esp_hosted esp_driver_ledc nvs_flash esp_timer espressif__esp_wifi_remote esp_netif esp_event esp_http_server espressif__mdns espressif__qrcode espressif__esp-sr spi_flash
)

target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler" "-u __wrap_esp_panic_handler")  # bluetti_crash.cpp

# ---- USB host buffers in PSRAM ----
# The USB driver needs several 512-byte aligned DMA blocks; internal RAM is too
# full and fragmented for them (opening the CoreS3 failed with ESP_ERR_NO_MEM).
# Same as menuconfig "Allocate USB_DWC DMA capable memory in PSRAM", set here so
# that it also applies to an existing sdkconfig.
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT CONFIG_USB_HOST_DWC_DMA_CAP_MEMORY_IN_PSRAM)
    idf_component_get_property(usb_lib usb COMPONENT_LIB)
    target_compile_definitions(${usb_lib} PRIVATE CONFIG_USB_HOST_DWC_DMA_CAP_MEMORY_IN_PSRAM=1)
endif()

# ---- automatic firmware version (date+time of each build) ----
# Generate fw_build_version.h ("YYYY-MM-DD.HHMMSS") on EVERY build so the OTA
# version always advances without a manual bump and never goes stale under
# ccache. bluetti_ota.cpp #includes it; publish latest.txt to match (the value
# is shown on the FIRMWARE screen and the boot log).
set(_fwver_h "${CMAKE_CURRENT_BINARY_DIR}/fw_build_version.h")
execute_process(COMMAND ${CMAKE_COMMAND} "-DOUT=${_fwver_h}"
                        -P "${CMAKE_CURRENT_LIST_DIR}/fw_version.cmake")  # once, for the first compile
add_custom_target(gen_fw_version ALL
    COMMAND ${CMAKE_COMMAND} "-DOUT=${_fwver_h}" -P "${CMAKE_CURRENT_LIST_DIR}/fw_version.cmake"
    BYPRODUCTS "${_fwver_h}"
    COMMENT "Stamping firmware build version"
    VERBATIM)
add_dependencies(${COMPONENT_LIB} gen_fw_version)
set_source_files_properties(bluetti_ota.cpp PROPERTIES OBJECT_DEPENDS "${_fwver_h}")
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
