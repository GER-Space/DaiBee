# DaiBee - Zigbee bridge for Daikin S21 aircons
cmake_minimum_required(VERSION 3.16)

# Optional: use a local copy of esp-zigbee-lib instead of the ESP Component Registry
# (set DAIBEE_ZIGBEE_LIB to the esp-zigbee-sdk/components directory).
if(DEFINED ENV{DAIBEE_ZIGBEE_LIB})
    list(APPEND EXTRA_COMPONENT_DIRS "$ENV{DAIBEE_ZIGBEE_LIB}")
endif()

set(PROJECT_VER "0.1.0")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(daibee)
