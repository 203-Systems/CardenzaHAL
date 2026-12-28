# ESP-NOW (net/now.h) between two boards: each tells the others its keys, and lights theirs. Build it like any ESP-IDF project:
#   idf.py -C <HAL>/examples/esp_now build
# Its options are examples/launcher_net's (the reference set for the radio), without the presence service.
cmake_minimum_required(VERSION 3.16)
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/../../board/sdkconfig.defaults;${CMAKE_CURRENT_LIST_DIR}/../launcher_net/sdkconfig.defaults;${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
# The HAL as a firmware takes it: its directory is the component (named after the directory).
get_filename_component(cardenza_hal_dir "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(EXTRA_COMPONENT_DIRS "${cardenza_hal_dir}")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp_now)
