idf_component_register(SRCS "main.cpp" INCLUDE_DIRS "."
  REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_http_server app_update esp_timer lwip esp_http_client esp-tls mbedtls m5unified m5gfx)
# as other firmware here: the version is the time of the build
string(TIMESTAMP V "%Y-%m-%d.%H%M%S")
set_source_files_properties(main.cpp PROPERTIES COMPILE_DEFINITIONS "FW_VER=\"${V}\"")
