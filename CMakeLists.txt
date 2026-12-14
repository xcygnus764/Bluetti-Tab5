# BLUETTI controller — M5Stack Tab5 (ESP32-P4) port.
# Build with ESP-IDF 5.4.x:  idf.py set-target esp32p4  &&  idf.py build
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(bluetti-tab5)

# Auto-generate a single merged binary for EasyLoader Packer / M5Burner on every
# build. Flash the result at offset 0x0 (chip esp32p4). Offsets match this
# project's flash args: bootloader @0x2000, partition table @0x8000, app @0x20000
# (ota_0; the OTA layout moved the app up from 0x10000).
idf_build_get_property(python PYTHON)
add_custom_command(
    OUTPUT "${CMAKE_BINARY_DIR}/bluetti-tab5-merged.bin"
    COMMAND ${python} -m esptool --chip esp32p4 merge_bin
            -o "${CMAKE_BINARY_DIR}/bluetti-tab5-merged.bin"
            --flash_mode qio --flash_freq 80m --flash_size 16MB
            0x2000  "${CMAKE_BINARY_DIR}/bootloader/bootloader.bin"
            0x8000  "${CMAKE_BINARY_DIR}/partition_table/partition-table.bin"
            0x20000 "${CMAKE_BINARY_DIR}/bluetti-tab5.bin"
    DEPENDS gen_project_binary
    VERBATIM
    COMMENT "Merging bootloader + partitions + app -> bluetti-tab5-merged.bin (for EasyLoader Packer)")
add_custom_target(merged_bin ALL DEPENDS "${CMAKE_BINARY_DIR}/bluetti-tab5-merged.bin")
