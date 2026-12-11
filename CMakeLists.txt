cmake_minimum_required(VERSION 3.20)

# As an ESP-IDF component: a firmware puts this directory in EXTRA_COMPONENT_DIRS and REQUIRES it
# (its directory name, `cardenza` in both firmwares). The HAL then brings its own dependencies,
# TinyUSB among them (idf_component.yml), and configures TinyUSB itself (usb/config/tusb_config.h).
if(COMMAND idf_component_register)
    # Every firmware on the HAL needs 203cli: its build stops here without it (cmake/require_203cli.cmake).
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/require_203cli.cmake)
    cardenza_hal_require_203cli()
    idf_component_register(
        SRCS
            cardenzaHAL.cpp
            audio/audio.cpp
            audio/codec/es8156.cpp
            display/display.cpp
            ir/ir.cpp
            keyboard/keyboard.cpp
            keyboard/internal/keyboard_hardware.cpp
            keyboard/internal/keyboard_key_scan.cpp
            keyboard/internal/keyboard_led_scan.cpp
            mic/mic.cpp
            net/connect_order.cpp
            net/http_request.cpp
            net/launcher_settings.cpp
            net/net.cpp
            net/presence.cpp
            net/presence_logic.cpp
            screenshot/card.cpp
            screenshot/logic.cpp
            screenshot/png.cpp
            # The PNG's CRC-32 from the chip's ROM (host builds link png_crc_host.cpp instead).
            screenshot/png_crc_esp.cpp
            screenshot/screenshot.cpp
            storage/app_dir.cpp
            storage/app_dir_logic.cpp
            # The file library (storage/files.h, settings_file.h, save_slots.h) and the card's task (io_queue.h);
            # a computer's builds link card_host.cpp and io_queue_host.cpp instead of card_esp.cpp and io_queue.cpp.
            storage/card_esp.cpp
            storage/files.cpp
            storage/free_space.cpp
            storage/io_queue.cpp
            storage/save_slots.cpp
            storage/settings_file.cpp
            storage/storage.cpp
            system/launcher.cpp
            system/menu.cpp
            system/menu/frame.cpp
            system/menu/launcher/glyphs.cpp
            system/menu/launcher/lcd.cpp
            system/menu/logic.cpp
            system/crash_loop.cpp
            system/settings.cpp
            system/settings_logic.cpp
            system/system.cpp
            # Samples (sample/sample.h): the reader, its containers and codecs, the vendored decoders.
            sample/file_source.cpp
            sample/sample.cpp
            sample/internal/comments.cpp
            sample/internal/convert.cpp
            sample/internal/core.cpp
            sample/internal/detect.cpp
            sample/internal/flac.cpp
            sample/internal/memory.cpp
            sample/internal/mp3.cpp
            sample/internal/riff.cpp
            sample/internal/third_party_flac.c
            sample/internal/third_party_mp3.c
            sample/internal/third_party_vorbis.c
            sample/internal/vorbis.cpp
            usb/camera.cpp
            usb/dev.cpp
            usb/drive.cpp
            usb/hid.cpp
            usb/network.cpp
            usb/usb.cpp
        INCLUDE_DIRS
            .
        REQUIRES
            driver
            esp_lcd
            esp_timer
            fatfs
            freertos
            sdmmc
            vfs
            espressif__tinyusb
        PRIV_REQUIRES
            esp_app_format
            esp_hw_support
            esp_rom
            log
            usb
            # Net (net/net.h): linked only into a firmware that calls it, or that has the presence service
            # (CONFIG_CARDENZA_HAL_PRESENCE, Kconfig) started by Init.
            app_update
            esp-tls
            esp_event
            esp_http_client
            esp_netif
            lwip
            esp_partition
            esp_wifi
            mbedtls
            nvs_flash
            # The development channel (usb/dev.cpp): memory-mapped flash, the core dump's summary, PSRAM's size.
            espcoredump
            esp_psram
            spi_flash
    )
    # What the development channel's INFO says of the build (usb/dev.cpp): the HAL's commit, and the firmware's
    # community code from the 203.json nearest above the project.
    if(NOT CMAKE_BUILD_EARLY_EXPANSION)
        include(${CMAKE_CURRENT_LIST_DIR}/cmake/build_info.cmake)
        cardenza_hal_build_info(cardenza_hal_dev_definitions)
        set_source_files_properties(usb/dev.cpp system/menu.cpp PROPERTIES COMPILE_DEFINITIONS "${cardenza_hal_dev_definitions}")
    endif()
    target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
    # dr_flac, dr_mp3 and stb_vorbis build as their authors keep them (sample/third_party), without our warnings;
    # stb_vorbis without the optimisation that makes ESP-IDF 5.3's GCC fail at -O2 (third_party_vorbis.c).
    set_source_files_properties(sample/internal/third_party_flac.c sample/internal/third_party_mp3.c PROPERTIES COMPILE_OPTIONS "-w")
    set_source_files_properties(sample/internal/third_party_vorbis.c PROPERTIES COMPILE_OPTIONS "-w;-fno-expensive-optimizations")
    # Two TinyUSB calls are wrapped for the audio feedback endpoint (usb/usb.cpp): its TX FIFO size and the
    # format of its value on full speed.
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=usbd_edpt_iso_alloc" "-Wl,--wrap=usbd_edpt_xfer")
    idf_build_get_property(build_components BUILD_COMPONENTS)
    if(tinyusb IN_LIST build_components)
        set(cardenza_tinyusb tinyusb)
    else()
        set(cardenza_tinyusb espressif__tinyusb)
    endif()
    idf_component_get_property(cardenza_tinyusb_lib ${cardenza_tinyusb} COMPONENT_LIB)
    target_include_directories(${cardenza_tinyusb_lib} PUBLIC "${CMAKE_CURRENT_LIST_DIR}/usb/config")
    return()
endif()

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(CardenzaHAL LANGUAGES C CXX)
endif()

set(cardenza_hal_sources
    ${CMAKE_CURRENT_LIST_DIR}/cardenzaHAL.cpp
    ${CMAKE_CURRENT_LIST_DIR}/audio/audio.cpp
    ${CMAKE_CURRENT_LIST_DIR}/audio/codec/es8156.cpp
    ${CMAKE_CURRENT_LIST_DIR}/display/display.cpp
    ${CMAKE_CURRENT_LIST_DIR}/ir/ir.cpp
    ${CMAKE_CURRENT_LIST_DIR}/mic/mic.cpp
    ${CMAKE_CURRENT_LIST_DIR}/net/connect_order.cpp
    ${CMAKE_CURRENT_LIST_DIR}/net/http_request.cpp
    ${CMAKE_CURRENT_LIST_DIR}/net/launcher_settings.cpp
    ${CMAKE_CURRENT_LIST_DIR}/net/net.cpp
    ${CMAKE_CURRENT_LIST_DIR}/net/presence.cpp
    ${CMAKE_CURRENT_LIST_DIR}/net/presence_logic.cpp
    ${CMAKE_CURRENT_LIST_DIR}/system/launcher.cpp
    ${CMAKE_CURRENT_LIST_DIR}/system/menu.cpp
    ${CMAKE_CURRENT_LIST_DIR}/system/menu/frame.cpp
    ${CMAKE_CURRENT_LIST_DIR}/system/menu/launcher/glyphs.cpp
    ${CMAKE_CURRENT_LIST_DIR}/system/menu/launcher/lcd.cpp
    ${CMAKE_CURRENT_LIST_DIR}/system/menu/logic.cpp
    ${CMAKE_CURRENT_LIST_DIR}/system/crash_loop.cpp
    ${CMAKE_CURRENT_LIST_DIR}/system/settings.cpp
    ${CMAKE_CURRENT_LIST_DIR}/system/settings_logic.cpp
    ${CMAKE_CURRENT_LIST_DIR}/system/system.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/file_source.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/sample.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/comments.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/convert.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/core.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/detect.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/flac.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/memory.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/mp3.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/riff.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/third_party_flac.c
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/third_party_mp3.c
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/third_party_vorbis.c
    ${CMAKE_CURRENT_LIST_DIR}/sample/internal/vorbis.cpp
    ${CMAKE_CURRENT_LIST_DIR}/usb/camera.cpp
    ${CMAKE_CURRENT_LIST_DIR}/usb/drive.cpp
    ${CMAKE_CURRENT_LIST_DIR}/usb/hid.cpp
    ${CMAKE_CURRENT_LIST_DIR}/usb/network.cpp
    ${CMAKE_CURRENT_LIST_DIR}/usb/usb.cpp
)

set(cardenza_hal_embedded_default OFF)
if(DEFINED IDF_TARGET OR DEFINED COMPONENT_DIR)
    set(cardenza_hal_embedded_default ON)
endif()

option(CARDENZA_HAL_ENABLE_EMBEDDED_DRIVERS "Build Cardenza HAL sources that require ESP-IDF drivers" ${cardenza_hal_embedded_default})

if(NOT CARDENZA_HAL_ENABLE_EMBEDDED_DRIVERS)
    message(FATAL_ERROR "CardenzaHAL is ESP-IDF only. Use DEVICE=CardenzaSim for desktop host builds.")
endif()

list(APPEND cardenza_hal_sources
    ${CMAKE_CURRENT_LIST_DIR}/keyboard/keyboard.cpp
    ${CMAKE_CURRENT_LIST_DIR}/keyboard/internal/keyboard_hardware.cpp
    ${CMAKE_CURRENT_LIST_DIR}/keyboard/internal/keyboard_key_scan.cpp
    ${CMAKE_CURRENT_LIST_DIR}/keyboard/internal/keyboard_led_scan.cpp
    ${CMAKE_CURRENT_LIST_DIR}/storage/app_dir.cpp
    ${CMAKE_CURRENT_LIST_DIR}/storage/app_dir_logic.cpp
    ${CMAKE_CURRENT_LIST_DIR}/storage/card_esp.cpp
    ${CMAKE_CURRENT_LIST_DIR}/storage/files.cpp
    ${CMAKE_CURRENT_LIST_DIR}/storage/free_space.cpp
    ${CMAKE_CURRENT_LIST_DIR}/storage/io_queue.cpp
    ${CMAKE_CURRENT_LIST_DIR}/storage/save_slots.cpp
    ${CMAKE_CURRENT_LIST_DIR}/storage/settings_file.cpp
    ${CMAKE_CURRENT_LIST_DIR}/storage/storage.cpp
)

add_library(CardenzaHAL)

target_sources(CardenzaHAL PRIVATE
    ${cardenza_hal_sources}
)

target_include_directories(CardenzaHAL PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}
)

target_compile_features(CardenzaHAL PUBLIC cxx_std_17)
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/sample/internal/third_party_flac.c ${CMAKE_CURRENT_LIST_DIR}/sample/internal/third_party_mp3.c
                            ${CMAKE_CURRENT_LIST_DIR}/sample/internal/third_party_vorbis.c PROPERTIES COMPILE_OPTIONS "-w")
