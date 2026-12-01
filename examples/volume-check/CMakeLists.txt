# volume-check: the codec's volume in 0.5 dB steps with sawtooth music playing, to mark on headphones the quietest
# level heard and the most comfortable one: they set the board's 128-level volume table (system/settings_logic.h
# kVolumeRegisters, docs/SETTINGS.md). A test firmware: not published.
#   idf.py -C <HAL>/examples/volume-check build                  # build/volume-check.bin, version.txt's version
#   cmake -S <HAL>/examples/volume-check/test -B <dir>            # its pure code on the computer (test/)
# Its own defaults after the board's: the presence service off, the HAL's partition table (ota_0 at 0x170000).
cmake_minimum_required(VERSION 3.16)
get_filename_component(hal_dir "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(EXTRA_COMPONENT_DIRS "${hal_dir}")
set(SDKCONFIG_DEFAULTS "${hal_dir}/board/sdkconfig.defaults;${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(volume-check)
