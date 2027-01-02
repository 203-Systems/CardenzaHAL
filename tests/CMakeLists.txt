# Host tests of the HAL's own code: no board and no ESP-IDF needed.
#   cmake -S tests -B build-tests && cmake --build build-tests && ctest --test-dir build-tests
# - logic_test, key_count_guard_test: the pure calculations the HAL runs on the device (key debounce and
#   the key-count guard, LED frames, the backlight curve).
# - level_test: audio/level.h, the output level every firmware aims for and its meter; limiter_test: audio/limiter.h, which keeps a mix under full scale.
# - key_legends_test: keyboard/legends.h, the key caps' legends.
# - net_test: the pure parts of net/ (the Launcher's settings format, request checks, connect order).
# - chip_test: the chip's facts (chip/chip.cpp, chip/text.h) over a pretend chip (chip_fakes/); chip_layer_test.py:
#   chip/ includes no other module, and no other module reads the chip's identity itself.
# - now_test: ESP-NOW (net/now.h): its frames, and net/now.cpp over a pretend radio (now_fakes/).
# - link_test: 203 Link (net/link_core.h): devices with clocks of their own over an air that delays, loses, doubles.
# - presence_test: the presence service's decisions (net/presence_logic.h) and the Launcher's restart ticket.
# - system_menu_test: the system menu's pure parts (system/menu/logic.h).
# - usb_logic_test: the USB device's classes and endpoints, its serial port's lines and esptool's reset, and
#   the crash loop's count (usb/usb_logic.h, system/crash_loop_logic.h).
# - hid_keys_test: HID inputs (usb/hid_keys.h): characters as keys, the keys held, the gamepad's hat.
# - drive_test: the USB drive's states and the bounds of its reads and writes (usb/drive_logic.h).
# - camera_test (+ screen_stream_test.mjs with Node): the screen stream's encoder (usb/camera_logic.h) and the
#   reference reader tools/web/screen-stream.js on the streams it records.
# - network_test: the USB network's address plan, MACs and mDNS answers (usb/network_logic.h).
# - app_dir_test: a firmware's folder on the card and moving its old one there (storage/app_dir_logic.h).
# - storage_files_test, storage_settings_test, save_slots_test: the file library (storage/files.h, settings_file.h,
#   save_slots.h) on a folder that stands for the card (storage/card_host.h): power cuts before every step, names a cut
#   rename shares, full, missing, lent and lost cards, settings merged with a file changed elsewhere, damaged copies.
# - screenshot_test: screenshots' decisions (screenshot/logic.h: HOME + space in every order, the menu on release,
#   space for the firmware, names, the upload queue, answers, the effect) and the effect's card (screenshot/card.h);
#   screenshot_png_check.py: the PNG encoder (screenshot/png.h) against Python's zlib.
# - sample_test: the sample library (sample/sample_reader.h): every format and conversion against known samples
#   (tests/sample_fixtures, made by its make_fixtures.py), pools and floors, streams, the transcoder, damaged files;
#   with ASan and UBSan where the compiler has them; once more with the decoders turned off.
# - hal_faults: the HAL's driver sources against fake ESP-IDF drivers (fakes/esp_stub.h) that fail on
#   purpose, so every error path is taken and leaves the hardware in a known state.
cmake_minimum_required(VERSION 3.20)
project(CardenzaHALTests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(hal_root "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
enable_testing()

# MSVC: a failed assert ends the test instead of waiting on a dialog.
set(cardenza_test_guard "")
if(MSVC)
  set(cardenza_test_guard ${CMAKE_CURRENT_SOURCE_DIR}/WindowsTestGuard.cpp)
endif()

add_executable(CardenzaHalLogicTests logic_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaHalLogicTests PRIVATE ${hal_root})
add_test(NAME CardenzaHalLogicTests COMMAND CardenzaHalLogicTests)

add_executable(CardenzaKeyCountGuardTests key_count_guard_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaKeyCountGuardTests PRIVATE ${hal_root})
add_test(NAME CardenzaKeyCountGuardTests COMMAND CardenzaKeyCountGuardTests)

# keyboard/key_settle.h and keyboard/led_light.h: pure helpers above the keyboard driver.
add_executable(CardenzaKeyboardHelperTests keyboard_helpers_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaKeyboardHelperTests PRIVATE ${hal_root})
add_test(NAME CardenzaKeyboardHelperTests COMMAND CardenzaKeyboardHelperTests)

# keyboard/legends.h: what each key cap says (names, characters, the arrows) against the board's caps.
add_executable(CardenzaKeyLegendTests key_legends_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaKeyLegendTests PRIVATE ${hal_root})
add_test(NAME CardenzaKeyLegendTests COMMAND CardenzaKeyLegendTests)

# usb/dev_logic.h and keyboard/internal/inject.h: the development channel's framing, packing, run-length
# code, JSON, card paths, image length, NVS pages, and the key numbers a computer presses (docs/usb-dev.md).
add_executable(CardenzaUsbDevTests usb_dev_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaUsbDevTests PRIVATE ${hal_root})
add_test(NAME CardenzaUsbDevTests COMMAND CardenzaUsbDevTests)

# usb/usb_logic.h: the USB classes within the four IN endpoints, what gives way, endpoint numbers, the serial
# number, the serial port's lines and esptool's reset, adaptive playback; system/crash_loop_logic.h.
add_executable(CardenzaUsbLogicTests usb_logic_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaUsbLogicTests PRIVATE ${hal_root})
add_test(NAME CardenzaUsbLogicTests COMMAND CardenzaUsbLogicTests)

# usb/hid_keys.h: HID inputs' characters as keys (US layout), the keys held, the gamepad's hat.
add_executable(CardenzaHidKeysTests hid_keys_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaHidKeysTests PRIVATE ${hal_root})
add_test(NAME CardenzaHidKeysTests COMMAND CardenzaHidKeysTests)

# usb/drive_logic.h: the USB drive's states (lend, give back, eject, unplug, host away, refusals) and block bounds.
add_executable(CardenzaDriveTests drive_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaDriveTests PRIVATE ${hal_root})
add_test(NAME CardenzaDriveTests COMMAND CardenzaDriveTests)

# usb/camera_logic.h: the screen stream's capture, rectangles, run code and frames, read back byte for byte. It
# writes a recorded stream that tools/web/screen-stream.js is then tested on (with Node, when there is one).
add_executable(CardenzaCameraTests camera_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaCameraTests PRIVATE ${hal_root})
add_test(NAME CardenzaCameraTests COMMAND CardenzaCameraTests ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(CardenzaCameraTests PROPERTIES FIXTURES_SETUP screen_stream)
find_program(CARDENZA_NODE node)
if(CARDENZA_NODE)
  add_test(NAME CardenzaScreenStreamReaderTests COMMAND ${CARDENZA_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/screen_stream_test.mjs ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(CardenzaScreenStreamReaderTests PROPERTIES FIXTURES_REQUIRED screen_stream)
endif()

# usb/network_logic.h: the USB network's addresses, MACs, host name and the mDNS responder's queries and answers.
add_executable(CardenzaNetworkTests network_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaNetworkTests PRIVATE ${hal_root})
add_test(NAME CardenzaNetworkTests COMMAND CardenzaNetworkTests)

# display/changed_regions.h: what PresentChanged sends.
add_executable(CardenzaChangedRegionsTests changed_regions_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaChangedRegionsTests PRIVATE ${hal_root})
add_test(NAME CardenzaChangedRegionsTests COMMAND CardenzaChangedRegionsTests)

# display/scan_order.h (the windows a frame goes out in, left to right) and display/frame_pacing.h (which
# ticks of a loop draw, and when it gives way).
add_executable(CardenzaScanOrderTests scan_order_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaScanOrderTests PRIVATE ${hal_root})
add_test(NAME CardenzaScanOrderTests COMMAND CardenzaScanOrderTests)
add_executable(CardenzaFramePacingTests frame_pacing_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaFramePacingTests PRIVATE ${hal_root})
add_test(NAME CardenzaFramePacingTests COMMAND CardenzaFramePacingTests)

# The presenter's benchmark (display_bench.cpp): what PresentChanged finds and sends for typical screens, the
# time it takes to find it on this computer, and a model of the board's SPI time. Run it yourself:
#   ./CardenzaDisplayBench            (the table)       ./CardenzaDisplayBench --quick   (what ctest runs)
add_executable(CardenzaDisplayBench display_bench.cpp ${cardenza_test_guard})
target_include_directories(CardenzaDisplayBench PRIVATE ${hal_root})
add_test(NAME CardenzaDisplayBench COMMAND CardenzaDisplayBench --quick)

# net/: the Launcher's saved-network storage (CRC-32 keys, base64, AES-128-CBC against vectors made by
# the Launcher's own code), request checks, the order networks are tried in, the NVS page check.
add_executable(CardenzaNetTests net_test.cpp
  ${hal_root}/net/connect_order.cpp ${hal_root}/net/http_request.cpp ${hal_root}/net/launcher_settings.cpp
  ${cardenza_test_guard})
target_include_directories(CardenzaNetTests PRIVATE ${hal_root})
add_test(NAME CardenzaNetTests COMMAND CardenzaNetTests)

# chip/chip.cpp and chip/text.h: who the device is and what it is made of, over a pretend chip; and that chip/ stays
# the lowest layer (chip_layer_test.py).
set(chip_fake_include ${CMAKE_CURRENT_BINARY_DIR}/chip-headers)
foreach(header esp_chip_info.h esp_efuse.h esp_efuse_table.h esp_flash.h esp_mac.h esp_psram.h esp_rom_sys.h esp_sleep.h
    esp_system.h sdkconfig.h spi_flash_chip_driver.h driver/temperature_sensor.h)
  file(WRITE ${chip_fake_include}/${header} "#pragma once\n#include \"chip_stub.h\"\n")
endforeach()
add_executable(CardenzaChipTests chip_test.cpp ${hal_root}/chip/chip.cpp ${cardenza_test_guard})
target_include_directories(CardenzaChipTests PRIVATE ${chip_fake_include} ${CMAKE_CURRENT_SOURCE_DIR}/chip_fakes ${hal_root})
foreach(case board bare unreadable text)
  add_test(NAME CardenzaChip_${case} COMMAND CardenzaChipTests ${case})
endforeach()

# net/now_logic.h and net/now.cpp: ESP-NOW's frames, peers, queue, and giving way to Net, over a pretend radio.
set(now_fake_include ${CMAKE_CURRENT_BINARY_DIR}/now-headers)
foreach(header esp_err.h esp_heap_caps.h esp_log.h esp_now.h esp_sleep.h esp_system.h esp_timer.h esp_wifi.h
    freertos/FreeRTOS.h freertos/queue.h freertos/task.h)
  file(WRITE ${now_fake_include}/${header} "#pragma once\n#include \"now_stub.h\"\n")
endforeach()
find_package(Threads REQUIRED)
add_executable(CardenzaNowTests now_test.cpp ${hal_root}/net/now.cpp ${cardenza_test_guard})
target_include_directories(CardenzaNowTests PRIVATE ${now_fake_include} ${CMAKE_CURRENT_SOURCE_DIR}/now_fakes ${hal_root})
target_link_libraries(CardenzaNowTests PRIVATE Threads::Threads)
add_test(NAME CardenzaNowTests COMMAND CardenzaNowTests)

add_executable(CardenzaLinkTests link_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaLinkTests PRIVATE ${hal_root})
add_test(NAME CardenzaLinkTests COMMAND CardenzaLinkTests)

# net/presence_logic.h (the presence service's decisions: allowed hosts, the inbox answer, the handover
# plan, backoff, giving way to audio and RAM) and system/launcher.h (the Launcher's restart ticket).
add_executable(CardenzaPresenceTests presence_test.cpp
  ${hal_root}/net/presence_logic.cpp ${hal_root}/net/http_request.cpp ${hal_root}/net/launcher_settings.cpp
  ${cardenza_test_guard})
target_include_directories(CardenzaPresenceTests PRIVATE ${hal_root})
add_test(NAME CardenzaPresenceTests COMMAND CardenzaPresenceTests)

# system/menu/logic.h and frame.h: the system menu's press, curtain, keys, list, words, its frames (the
# Launcher's, still and sliding, tests/system_menu_frames.inc) and what a slide's frames send to the panel
# (display/changed_regions.h), NVS reader.
add_executable(CardenzaSystemMenuTests system_menu_test.cpp ${hal_root}/system/menu/logic.cpp
  ${hal_root}/system/menu/frame.cpp ${hal_root}/ui/launcher/glyphs.cpp
  ${hal_root}/ui/launcher/lcd.cpp ${hal_root}/system/settings_logic.cpp ${cardenza_test_guard})
target_include_directories(CardenzaSystemMenuTests PRIVATE ${hal_root})
add_test(NAME CardenzaSystemMenuTests COMMAND CardenzaSystemMenuTests)

# screenshot/logic.h and card.h: HOME + space, names, the upload queue, the effect (the card drawn with ui/, without
# the system menu). screenshot/png.h: the PNG
# encoder, checked by an independent decoder (Python's zlib and the PNG specification's unfiltering); its CRC-32 is
# png_crc_host.cpp's table here (the device build links png_crc_esp.cpp, the chip's ROM).
add_executable(CardenzaScreenshotTests screenshot_test.cpp ${hal_root}/screenshot/logic.cpp ${hal_root}/screenshot/card.cpp
  ${hal_root}/screenshot/png.cpp ${hal_root}/screenshot/png_crc_host.cpp ${hal_root}/ui/launcher/glyphs.cpp
  ${hal_root}/ui/launcher/lcd.cpp ${cardenza_test_guard})
target_include_directories(CardenzaScreenshotTests PRIVATE ${hal_root})
add_test(NAME CardenzaScreenshotTests COMMAND CardenzaScreenshotTests)
add_executable(CardenzaScreenshotPngTool screenshot_png_tool.cpp ${hal_root}/screenshot/png.cpp ${hal_root}/screenshot/png_crc_host.cpp
  ${cardenza_test_guard})
target_include_directories(CardenzaScreenshotPngTool PRIVATE ${hal_root})
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME CardenzaScreenshotPng
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/screenshot_png_check.py $<TARGET_FILE:CardenzaScreenshotPngTool>)
endif()

# system/settings_logic.h: the board's settings (ranges, the volume limit, the volume's curve, the codec's
# level, the values in the flash and when they are written).
add_executable(CardenzaSettingsTests settings_test.cpp ${hal_root}/system/settings_logic.cpp ${cardenza_test_guard})
target_include_directories(CardenzaSettingsTests PRIVATE ${hal_root})
add_test(NAME CardenzaSettingsTests COMMAND CardenzaSettingsTests)

# audio/level.h: how loud a firmware's output should be, and the meter that checks it (docs/LEVELS.md).
add_executable(CardenzaOutputLevelTests level_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaOutputLevelTests PRIVATE ${hal_root})
add_test(NAME CardenzaOutputLevelTests COMMAND CardenzaOutputLevelTests)

# audio/limiter.h: the mix's last step, float to 16 bits under the ceiling (docs/LEVELS.md).
add_executable(CardenzaLimiterTests limiter_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaLimiterTests PRIVATE ${hal_root})
add_test(NAME CardenzaLimiterTests COMMAND CardenzaLimiterTests)

# mic/gain.h: a recording's gain, the firmware's (its factor, and samples times it without wrapping).
add_executable(CardenzaMicGainTests mic_gain_test.cpp ${cardenza_test_guard})
target_include_directories(CardenzaMicGainTests PRIVATE ${hal_root})
add_test(NAME CardenzaMicGainTests COMMAND CardenzaMicGainTests)

# storage/app_dir_logic.h: a firmware's folder name and moving its old folder to /sdcard/Apps/<AppName> on a fake
# FAT card that loses power before each step in turn (docs/SD-CARD.md).
add_executable(CardenzaAppDirTests app_dir_test.cpp ${hal_root}/storage/app_dir_logic.cpp ${cardenza_test_guard})
target_include_directories(CardenzaAppDirTests PRIVATE ${hal_root})
add_test(NAME CardenzaAppDirTests COMMAND CardenzaAppDirTests)

# sample/: the sample library's pure part (no ESP-IDF; sample/sample.cpp is the board's layer). The vendored decoders
# (dr_flac, dr_mp3, stb_vorbis) build as they are, without our warnings.
set(cardenza_sample_sources
  ${hal_root}/sample/internal/core.cpp ${hal_root}/sample/internal/memory.cpp ${hal_root}/sample/internal/convert.cpp
  ${hal_root}/sample/internal/detect.cpp ${hal_root}/sample/internal/comments.cpp ${hal_root}/sample/internal/riff.cpp
  ${hal_root}/sample/internal/flac.cpp ${hal_root}/sample/internal/mp3.cpp ${hal_root}/sample/internal/vorbis.cpp
  ${hal_root}/sample/internal/third_party_flac.c ${hal_root}/sample/internal/third_party_mp3.c
  ${hal_root}/sample/internal/third_party_vorbis.c)
if(NOT MSVC)
  list(APPEND cardenza_sample_sources ${hal_root}/sample/file_source.cpp)
endif()
set_source_files_properties(${hal_root}/sample/internal/third_party_flac.c ${hal_root}/sample/internal/third_party_mp3.c
                            ${hal_root}/sample/internal/third_party_vorbis.c PROPERTIES COMPILE_OPTIONS "$<IF:$<C_COMPILER_ID:MSVC>,/w,-w>")
option(CARDENZA_SAMPLE_SANITIZE "Build the sample library's tests with AddressSanitizer and UBSan (GCC, Clang)" ON)
foreach(variant CardenzaSampleTests CardenzaSampleNoDecoderTests)
  add_executable(${variant} sample_test.cpp ${cardenza_sample_sources} ${cardenza_test_guard})
  target_include_directories(${variant} PRIVATE ${hal_root})
  if(CARDENZA_SAMPLE_SANITIZE AND NOT WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${variant} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    target_link_options(${variant} PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME ${variant} COMMAND ${variant} ${CMAKE_CURRENT_SOURCE_DIR}/sample_fixtures)
endforeach()
target_compile_definitions(CardenzaSampleNoDecoderTests PRIVATE CARDENZA_SAMPLE_TEST_NO_DECODERS CONFIG_CARDENZA_HAL_SAMPLE_FLAC=0
  CONFIG_CARDENZA_HAL_SAMPLE_MP3=0 CONFIG_CARDENZA_HAL_SAMPLE_VORBIS=0)

# storage/files.h, settings_file.h, save_slots.h: plain POSIX over storage/card_host.cpp, the card a folder of the build
# tree (CMAKE_CURRENT_BINARY_DIR), the card's task inline (storage/io_queue_host.cpp). Not on MSVC (no POSIX files).
if(NOT MSVC)
  set(cardenza_storage_sources ${hal_root}/storage/files.cpp ${hal_root}/storage/settings_file.cpp
      ${hal_root}/storage/save_slots.cpp ${hal_root}/storage/card_host.cpp ${hal_root}/storage/io_queue_host.cpp)
  foreach(pair "CardenzaStorageFilesTests;storage_files_test.cpp" "CardenzaStorageSettingsTests;storage_settings_test.cpp"
               "CardenzaSaveSlotsTests;save_slots_test.cpp")
    list(GET pair 0 target)
    list(GET pair 1 source)
    add_executable(${target} ${source} ${cardenza_storage_sources})
    target_include_directories(${target} PRIVATE ${hal_root})
    if(CARDENZA_SAMPLE_SANITIZE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
      target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
      target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
    add_test(NAME ${target} COMMAND ${target} ${CMAKE_CURRENT_BINARY_DIR})
  endforeach()
endif()

add_subdirectory(hal_faults)

# cmake/firmware_info.cmake: version.txt, the generated header, Git's commit and local changes.
add_test(NAME CardenzaBuildInfoTests COMMAND ${CMAKE_COMMAND} -DWORK=${CMAKE_CURRENT_BINARY_DIR}/build-info-test
         -P ${CMAKE_CURRENT_SOURCE_DIR}/build_info_test.cmake)

# tools/cardenza_flash.py: partition tables, the Launcher on a board, build tables that would overwrite it.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME CardenzaChipLayerTests COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/chip_layer_test.py)
  add_test(NAME CardenzaFlashToolTests COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/flash_tool_test.py)
  # tools/cardenza_usb.py (SysEx framing, limits) and tools/check_submodule.py (a scratch git repository).
  add_test(NAME CardenzaHostToolsTests COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/host_tools_test.py)
  # tools/cardenza_web.py (the web target's build tool): sdkconfig, build failures, the HAL, sim.json; with
  # Emscripten installed it also builds examples/psram_heap for the web.
  add_test(NAME CardenzaWebToolTests COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/web_tool_test.py)
  # tools/cardenza.py (the preferred build tool): the project, ESP-IDF, 203cli and the checks a build stops at.
  add_test(NAME CardenzaDevToolTests COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/dev_tool_test.py)
  # cmake/require_203cli.cmake: every firmware's build stops without 203cli and says how to install it.
  add_test(NAME CardenzaRequire203cliTests COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/require_203cli_test.py)
endif()

# The web target's pure parts (web/): the kernel, the allocator, the display model, the audio rings.
add_subdirectory(web)
