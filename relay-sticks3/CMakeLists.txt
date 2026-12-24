cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
set(COMPONENTS main)
idf_build_set_property(COMPILE_OPTIONS "-I${CMAKE_CURRENT_LIST_DIR}/usbcfg" APPEND)  # tusb_config.h
if(CORES3)
  project(cores3-relay)
else()
  project(stick-relay)
endif()
