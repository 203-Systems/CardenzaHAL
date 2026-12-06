# Audio samples from the SD card through the HAL (sample/sample.h): every file in the firmware's Samples folder probed,
# loaded into PSRAM, streamed and timed, the first compressed one transcoded to a WAV; a WAV in memory first, which
# needs no card. The same source builds for the device and for the browser:
#   idf.py -C <HAL>/examples/sample_check build
#   python3 <HAL>/tools/cardenza_web.py build <HAL>/examples/sample_check
cmake_minimum_required(VERSION 3.16)
get_filename_component(hal_dir "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(EXTRA_COMPONENT_DIRS "${hal_dir}")
set(SDKCONFIG_DEFAULTS "${hal_dir}/board/sdkconfig.defaults;${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sample_check)
