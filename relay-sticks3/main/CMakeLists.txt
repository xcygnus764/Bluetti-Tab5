if(CONFIG_RELAY_CORES3)
  set(MORE "dongle.cpp")
  set(MOREREQ "")
else()
  set(MORE "usbnet.cpp")
  set(MOREREQ tinyusb)
endif()
idf_component_register(SRCS "main.cpp" ${MORE} INCLUDE_DIRS "." "../../main"
  REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_http_server app_update esp_timer lwip esp_http_client esp-tls mbedtls usb ${MOREREQ} esp_driver_usb_serial_jtag m5unified m5gfx)
# as other firmware here: the version is the time of the build
string(TIMESTAMP V "%Y-%m-%d.%H%M%S")
set_source_files_properties(main.cpp PROPERTIES COMPILE_DEFINITIONS "FW_VER=\"${V}\"")
