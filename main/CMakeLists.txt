idf_component_register(
    SRCS
        "main.cpp"
        "bluetti_crypto.cpp"
        "bluetti_modbus.cpp"
    INCLUDE_DIRS "."
    # mbedtls: AES/MD5/SHA256/ECP/ECDSA/ECDH for the BLUETTI handshake.
    # esp_hw_support: esp_fill_random().
    # espp__m5stack-tab5: the Tab5 BSP (display/touch/power).
    REQUIRES mbedtls esp_hw_support espp__m5stack-tab5
)
