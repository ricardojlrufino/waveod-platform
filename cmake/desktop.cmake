# waveod-desktop (platform/desktop/main.c): the engine on a PC, x86-64 Linux, with the VFX, NAM and IRs; no firmware of the
# pedal in it and no screen. Needs ALSA's headers (libasound2-dev).
#   cmake --preset desktop && cmake --build --preset desktop      build/desktop/waveod-desktop
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    message(FATAL_ERROR "waveod-desktop: x86-64 Linux only for now")
endif()
enable_language(CXX)
find_package(ALSA REQUIRED)
find_package(Threads REQUIRED)

# the least CPU it runs on: x86-64-v3 is AVX2 and FMA (2013 on), which NAM needs to be light
set(WAVEOD_DESKTOP_ARCH "x86-64-v3" CACHE STRING "-march of waveod-desktop")

set(DESKTOP_SOURCES
    platform/desktop/main.c
    platform/linux/a64_fx.c platform/linux/a64load.c platform/linux/audio.c platform/linux/flash.c platform/linux/ir.c
    platform/linux/ir_conv.c platform/linux/nam_block.c platform/linux/nam.cpp
    net/ws.c net/midi_ws.c
    engine/gp150/vfx.c engine/gp150/box_msgs.c engine/chain_prog.c engine/cabir.c engine/cabmic.c engine/cabmic_tables.c
    dsp/rfft.c model/route.c model/route_prog.c editor/link.c editor/lzo.c
    ui/gp150/gp_app.c ui/gp150/gp_presets.c ui/i18n.c ui/i18n_msgs.c
    fw/preset_format.c fw/preset_default.c fw/preset_controls.c fw/wv_store.c fw/wv_preset.c fw/crc32.c)
list(TRANSFORM DESKTOP_SOURCES PREPEND src/)
# NAM's core; as objects of the program, so the model kinds that register themselves are all linked
file(GLOB NAM_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/third_party/nam/NAM/*.cpp"
     "${CMAKE_SOURCE_DIR}/third_party/nam/NAM/wavenet/*.cpp")

set(VERSION_H "${CMAKE_BINARY_DIR}/generated/waveod_version.h")
add_custom_target(waveod_version
    COMMAND "${CMAKE_COMMAND}" -DSRC=${CMAKE_SOURCE_DIR} -DOUT=${VERSION_H} -P "${CMAKE_SOURCE_DIR}/cmake/version.cmake"
    BYPRODUCTS "${VERSION_H}" VERBATIM)

add_executable(waveod-desktop ${DESKTOP_SOURCES} ${NAM_SOURCES})
add_dependencies(waveod-desktop waveod_version)
target_include_directories(waveod-desktop PRIVATE src config/gp150 "${CMAKE_BINARY_DIR}/generated"
    src/platform/linux third_party/nam third_party/nam/Dependencies/eigen third_party/nam/Dependencies/nlohmann)
# WAVEOD_A64: the engine of native records (a64_fx.c), named after the wavebox's CPU, where it came from
target_compile_definitions(waveod-desktop PRIVATE WAVEOD_LINUX WAVEOD_A64 WAVEOD_DESKTOP VFX_NATIVE
    FLASH_WV_STORE=0xd00000u FLASH_WV_STORE_SIZE=0x80000u NAM_SAMPLE_FLOAT NAM_ENABLE_A2_FAST)
set_target_properties(waveod-desktop PROPERTIES C_STANDARD 11 C_EXTENSIONS ON CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_compile_options(waveod-desktop PRIVATE -march=${WAVEOD_DESKTOP_ARCH}
    $<$<COMPILE_LANGUAGE:C>:-O2 -g -Wall -Wno-unused-function -ffp-contract=off>
    $<$<COMPILE_LANGUAGE:CXX>:-Ofast -DNDEBUG>)
target_link_libraries(waveod-desktop PRIVATE ALSA::ALSA Threads::Threads ${CMAKE_DL_LIBS} m)
