# waveod-desktop (platform/desktop/): waveod on a PC, x86-64 Linux or Windows: the application's sources as the pedal and the
# simulator build them, without the screens, over a platform layer of its own. No firmware of the pedal's maker in it.
# On Linux it needs the headers of ALSA (libasound2-dev); for Windows, MinGW-w64 (cmake/mingw.cmake).
#   cmake --preset desktop && cmake --build --preset desktop      build/desktop/waveod-desktop
#   cmake --preset windows && cmake --build --preset windows      build/windows/WaveBOX.exe
# It uses only waveOD's tree: ../waveod, or -DWAVEOD_DIR=PATH, or WAVEOD_DIR in the environment.
cmake_minimum_required(VERSION 3.25)
project(waveod-desktop C)

if(NOT WAVEOD_DIR AND DEFINED ENV{WAVEOD_DIR})
    set(WAVEOD_DIR "$ENV{WAVEOD_DIR}")
elseif(NOT WAVEOD_DIR)
    set(WAVEOD_DIR "${CMAKE_SOURCE_DIR}/../waveod")
endif()
get_filename_component(WAVEOD_DIR "${WAVEOD_DIR}" ABSOLUTE)
set(WAVEOD_DIR "${WAVEOD_DIR}" CACHE PATH "waveOD tree" FORCE)

if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Windows)$" OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    message(FATAL_ERROR "waveod-desktop: x86-64 Linux or Windows only")
endif()
if(NOT WIN32)
    find_package(ALSA REQUIRED)
endif()
find_package(Threads REQUIRED)

# the least CPU it runs on: x86-64-v3 is AVX2 and FMA (2013 on), fmaf the FMA instruction as on the pedal
set(WAVEOD_DESKTOP_ARCH "x86-64-v3" CACHE STRING "-march of waveod-desktop")

include(${WAVEOD_DIR}/cmake/sources.cmake)
# the application without what is the pedal's own: the screens (only the texts, for the notices), app/app.c (its main
# loop is platform/desktop/main.c), the panel and the USB stack
set(DESKTOP_SOURCES ${WAVEOD_APP_SOURCES})
list(FILTER DESKTOP_SOURCES EXCLUDE REGEX "^(ui|app|input|usb)/")
# every effect block of waveod's built in (engine/blocks.c)
file(GLOB BLOCKS RELATIVE "${WAVEOD_DIR}/src" CONFIGURE_DEPENDS "${WAVEOD_DIR}/src/blocks/*.c")
# and the ports of the original's effects (their ids: tools/gen_stock_ids.py)
file(GLOB PORTS RELATIVE "${WAVEOD_DIR}/src" CONFIGURE_DEPENDS "${WAVEOD_DIR}/src/blocks/*/*.c")
list(FILTER PORTS EXCLUDE REGEX "^blocks/(gp150|clone)/")
list(APPEND DESKTOP_SOURCES ${BLOCKS} ${PORTS})
list(REMOVE_DUPLICATES DESKTOP_SOURCES)
list(APPEND DESKTOP_SOURCES ui/i18n.c ui/i18n_msgs.c net/ws.c)
list(TRANSFORM DESKTOP_SOURCES PREPEND "${WAVEOD_DIR}/src/")
# the program's own platform layer, then the loader of 64-bit effect code (waveOD's)
set(PLATFORM_SOURCES main.c audio.c audio_mini.c latency_test.c flash.c hw.c vfx.c gp150_prst.c media.c storage.c t3k.c market.c
    audio_settings.c midi_port.c midi_control.c host.c web.c watch.c browser.c setup.c)
if(WIN32)
    list(APPEND PLATFORM_SOURCES os_windows.c child_windows.c windows/posix.c)
    # Steinberg's SDK (https://github.com/audiosdk/asio), kept out of the repository: docs/desktop.md, its licence
    set(ASIO_SDK "" CACHE PATH "the ASIO SDK's folder; without it there are only Windows' own devices")
else()
    list(APPEND PLATFORM_SOURCES os_linux.c child.c audio_alsa.c)
endif()
list(TRANSFORM PLATFORM_SOURCES PREPEND src/platform/desktop/)
list(APPEND DESKTOP_SOURCES ${PLATFORM_SOURCES} "${WAVEOD_DIR}/src/platform/linux/a64load.c")

set(VERSION_H "${CMAKE_BINARY_DIR}/generated/waveod_version.h")
add_custom_target(waveod_version
    COMMAND "${CMAKE_COMMAND}" -DSRC=${WAVEOD_DIR} -DOUT=${VERSION_H} -P "${WAVEOD_DIR}/cmake/version.cmake"
    BYPRODUCTS "${VERSION_H}" VERBATIM)
list(TRANSFORM WAVEOD_VERSION_SOURCES PREPEND "${WAVEOD_DIR}/src/")
set_source_files_properties(${WAVEOD_VERSION_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-include;${VERSION_H}" OBJECT_DEPENDS "${VERSION_H}")

# the web editor's window (browser.c); its own sources' warnings are not ours
add_library(webui STATIC third_party/webui/src/webui.c third_party/webui/src/civetweb/civetweb.c)
target_include_directories(webui PUBLIC third_party/webui/include)
target_compile_definitions(webui PRIVATE NDEBUG NO_CACHING NO_CGI NO_SSL USE_WEBSOCKET)
target_compile_options(webui PRIVATE -w)
target_link_libraries(webui PRIVATE Threads::Threads m ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(webui PRIVATE ws2_32 ole32 user32 shell32 advapi32)
endif()

add_executable(waveod-desktop ${DESKTOP_SOURCES})
add_dependencies(waveod-desktop waveod_version)
target_include_directories(waveod-desktop SYSTEM PRIVATE third_party/miniaudio)
target_include_directories(waveod-desktop PRIVATE src ${WAVEOD_DIR}/src ${WAVEOD_DIR}/config
    ${WAVEOD_DIR}/third_party/lvgl "${CMAKE_BINARY_DIR}/generated")
# WAVEOD_HOST: a PC build (no firmware sections; the ARM code of a module is not run)
target_compile_definitions(waveod-desktop PRIVATE WAVEOD_HOST WAVEOD_EXT_HOST
    "EXT_STOCK_BLOCKS=\"platform/desktop/stock_blocks.h\"" LV_CONF_INCLUDE_SIMPLE LV_LVGL_H_INCLUDE_SIMPLE)
set_target_properties(waveod-desktop PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
target_compile_options(waveod-desktop PRIVATE -march=${WAVEOD_DESKTOP_ARCH} -O2 -g -Wall -Wextra -Wno-unused-parameter
    -fno-strict-aliasing -ffp-contract=off
    -Wno-unknown-pragmas -Wno-enum-compare)     # clang pragmas and menu enums of the sources, which gcc remarks
target_link_libraries(waveod-desktop PRIVATE webui Threads::Threads m ${CMAKE_DL_LIBS})
if(WIN32)
    enable_language(RC)
    target_sources(waveod-desktop PRIVATE src/platform/desktop/windows/waveod.rc)
    target_include_directories(waveod-desktop BEFORE PRIVATE src/platform/desktop/windows)  # the sockets' headers
    set_source_files_properties(${PLATFORM_SOURCES} "${WAVEOD_DIR}/src/net/ws.c" PROPERTIES COMPILE_OPTIONS "-include;posix.h")
    target_compile_options(waveod-desktop PRIVATE $<$<COMPILE_LANGUAGE:C>:-mno-ms-bitfields>)  # the store's structures as on the pedal
    target_link_libraries(waveod-desktop PRIVATE ws2_32 winmm avrt ole32 advapi32)
    if(ASIO_SDK)
        enable_language(CXX)
        target_sources(waveod-desktop PRIVATE src/platform/desktop/windows/audio_asio.cpp)
        set_source_files_properties(src/platform/desktop/windows/audio_asio.cpp PROPERTIES
            COMPILE_OPTIONS "-std=gnu++17;-fno-exceptions;-fno-rtti;-isystem;${ASIO_SDK}/common")
        target_compile_definitions(waveod-desktop PRIVATE WAVEOD_ASIO)
        target_link_libraries(waveod-desktop PRIVATE uuid)
    endif()
    set_target_properties(waveod-desktop PROPERTIES OUTPUT_NAME WaveBOX WIN32_EXECUTABLE ON)
else()
    target_link_libraries(waveod-desktop PRIVATE ALSA::ALSA)
endif()

# TONE3000's flow, run by the program as a child (platform/desktop/t3k.c): the Studio's own code and its helper
configure_file(${WAVEOD_DIR}/studio/waveod_studio/tone3000.py t3k/tone3000.py COPYONLY)
configure_file(src/platform/desktop/t3k_helper.py t3k/t3k_helper.py COPYONLY)
configure_file(src/platform/desktop/market_helper.py t3k/market_helper.py COPYONLY)
# the first run (setup.c): where the GP-150's effects are downloaded from, and the factory stores (tools/factory_stores.py)
configure_file(src/platform/desktop/effects_helper.py t3k/effects_helper.py COPYONLY)
configure_file(src/platform/desktop/effects_repo.json t3k/repo.json COPYONLY)
foreach(PEDAL gp150 matribox)
    if(EXISTS "${CMAKE_SOURCE_DIR}/factory/${PEDAL}.bin")
        configure_file(factory/${PEDAL}.bin factory/${PEDAL}.bin COPYONLY)
    endif()
endforeach()
