# waveod build: firmware for the QME-200 (Cortex-M7, Arm Toolchain for Embedded) and the PC builds (simulator, unit
# tests; clang), from the same sources. Two build trees, one per toolchain (CMakePresets.json):
#
#   cmake --preset fw   && cmake --build --preset fw     build/fw/waveod.elf        (pack it with tools/mkfw.py)
#   cmake --preset host && cmake --build --preset host   build/host/waveod-sim.exe  (renders the UI to PNG files)
#                                                        build/host/waveod-tests.exe (the unit tests)
cmake_minimum_required(VERSION 3.25)
project(waveod C)

option(WAVEOD_DESKTOP "only waveod-desktop, the engine as a PC program (cmake/desktop.cmake)" OFF)
if(WAVEOD_DESKTOP)
    include(cmake/desktop.cmake)
    return()
endif()

include(cmake/sources.cmake)
list(TRANSFORM WAVEOD_APP_SOURCES PREPEND src/)
list(TRANSFORM WAVEOD_BOARD_SOURCES PREPEND src/)
list(TRANSFORM WAVEOD_HOST_SOURCES PREPEND src/)
list(TRANSFORM WAVEOD_TESTED_SOURCES PREPEND src/)
list(TRANSFORM WAVEOD_TEST_SOURCES PREPEND tests/)
list(TRANSFORM WAVEOD_VERSION_SOURCES PREPEND src/)

file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/third_party/lvgl/src/*.c")
if(NOT LVGL_SOURCES)
    message(FATAL_ERROR "third_party/lvgl is missing: git submodule update --init")
endif()

# the GP-150's screen: the same sources on the pedal and in its simulator
file(GLOB GP150_UI_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/ui/gp150/fonts/*.c")
list(APPEND GP150_UI_SOURCES src/model/route.c src/model/route_prog.c src/ui/gp150/gp_ui.c src/ui/gp150/gp_app.c src/ui/gp150/gp_presets.c src/ui/gp150/gp_midi.c src/ui/gp150/gp_eq.c src/ui/gp150/gp_battery.c src/ui/gp150/gp_looper.c src/engine/looper.c src/dsp/global_eq.c src/dsp/biquad.c src/fw/globals_default.c src/ui/images/icons.c
     src/ui/i18n.c src/ui/i18n_msgs.c
     src/fw/preset_format.c src/fw/preset_default.c src/fw/preset_controls.c
     src/fw/wv_store.c src/fw/wv_preset.c src/fw/crc32.c)
# waveod's preset store, where the GP-150 has room for it (ui/gp150/gp_presets.h)
set(GP150_STORE FLASH_WV_STORE=0xd00000u FLASH_WV_STORE_SIZE=0x80000u)

set(WAVEOD_FW OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
    set(WAVEOD_FW ON)
endif()

# the optimisation is set here, per target, not by the build type
set(CMAKE_C_FLAGS_RELEASE "")
set(CMAKE_C_FLAGS_DEBUG "")
set(CMAKE_C_FLAGS_RELWITHDEBINFO "")
set(CMAKE_C_FLAGS_MINSIZEREL "")

set(COMMON_FLAGS
    -std=gnu11 -Wall -Wextra -Wno-unused-parameter -fno-strict-aliasing
    # separate multiply and add, like the original's vmla / vmls: the same rounding in the DSP code
    -ffp-contract=off
    -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE)
set(LVGL_FLAGS -std=gnu11 -w -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE)
set(APP_INCLUDES src config third_party/lvgl)
set(LVGL_INCLUDES config third_party/lvgl src/ui)

# the version (cmake/version.cmake), rewritten at every build when it changes, included by the files that show it
set(VERSION_H "${CMAKE_BINARY_DIR}/generated/waveod_version.h")
add_custom_target(waveod_version
    COMMAND "${CMAKE_COMMAND}" -DSRC=${CMAKE_SOURCE_DIR} -DOUT=${VERSION_H} -P "${CMAKE_SOURCE_DIR}/cmake/version.cmake"
    BYPRODUCTS "${VERSION_H}" VERBATIM)
set_source_files_properties(${WAVEOD_VERSION_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-include;${VERSION_H}" OBJECT_DEPENDS "${VERSION_H}")

if(WAVEOD_FW)
    # ---- firmware
    set(FW_OPT -O2 -DNDEBUG -fomit-frame-pointer -gdwarf-4)
    set(FW_FLAGS
        -ffreestanding -fno-builtin -ffunction-sections -fdata-sections -fno-unwind-tables
        -fno-asynchronous-unwind-tables -fno-stack-protector -fno-sanitize=all)
    set(FW_LD "${CMAKE_SOURCE_DIR}/src/board/qme200/qme200.ld")

    # compiler-rt for this CPU (the multilib the flags select)
    separate_arguments(_cpu UNIX_COMMAND "${CMAKE_C_FLAGS}")
    execute_process(COMMAND "${CMAKE_C_COMPILER}" --target=${CMAKE_C_COMPILER_TARGET} ${_cpu} -print-libgcc-file-name
                    OUTPUT_VARIABLE BUILTINS OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    file(TO_CMAKE_PATH "${BUILTINS}" BUILTINS)

    # LVGL stays out of the link-time optimisation: the linker script puts liblvgl.a's code in the SDRAM by file name
    add_library(lvgl STATIC ${LVGL_SOURCES})
    target_include_directories(lvgl PRIVATE ${LVGL_INCLUDES} config/freestanding)
    target_compile_options(lvgl PRIVATE ${FW_OPT} ${LVGL_FLAGS} -ffunction-sections -fdata-sections -fno-sanitize=all)

    add_executable(waveod ${WAVEOD_APP_SOURCES} ${WAVEOD_BOARD_SOURCES})
    add_dependencies(waveod waveod_version)
    # the flash lock test command (editor/wv_msgs.c, 0x1F00001F): test builds only (preset fw-locktest)
    option(WAVEOD_LOCK_TEST "flash lock test command, never for a release" OFF)
    if(WAVEOD_LOCK_TEST)
        target_compile_definitions(waveod PRIVATE WAVEOD_LOCK_TEST=1)
    endif()
    set_target_properties(waveod PROPERTIES OUTPUT_NAME waveod.elf LINK_DEPENDS "${FW_LD}")
    target_include_directories(waveod PRIVATE ${APP_INCLUDES} config/freestanding)
    target_compile_options(waveod PRIVATE ${FW_OPT} -flto ${COMMON_FLAGS} ${FW_FLAGS})
    target_link_options(waveod PRIVATE -flto -Wl,--lto-O3 -Wl,-O3 -T "${FW_LD}" -Wl,--gc-sections
                        -Wl,--entry=reset_handler -Wl,-Map=${CMAKE_BINARY_DIR}/waveod.map)
    target_link_libraries(waveod PRIVATE lvgl "${BUILTINS}")
    # the C and math library: native code, so the calls the compiler generates find them after the LTO
    set_source_files_properties(src/board/qme200/libc.c src/board/qme200/libm.c PROPERTIES COMPILE_OPTIONS "-fno-lto")
    set_property(SOURCE src/board/qme200/libm.c APPEND PROPERTY COMPILE_OPTIONS "-fno-math-errno")
    add_custom_command(TARGET waveod POST_BUILD COMMAND "${CMAKE_SIZE}" -A "$<TARGET_FILE:waveod>" VERBATIM)

    # ---- minimal GP-150 firmware (one factory effect at a time): the RT1062 parts of qme200 are shared
    #   cmake --build --preset fw --target gp150-min
    set(GP150_LD "${CMAKE_SOURCE_DIR}/src/board/gp150/gp150.ld")
    # its own LVGL (16 bits, config/gp150); the linker script puts it and the screen code in the SDRAM by file name
    add_library(lvgl_gp150 STATIC ${LVGL_SOURCES})
    set_target_properties(lvgl_gp150 PROPERTIES EXCLUDE_FROM_ALL ON)
    target_include_directories(lvgl_gp150 PRIVATE config/gp150 third_party/lvgl src/ui config/freestanding)
    target_compile_options(lvgl_gp150 PRIVATE ${FW_OPT} ${LVGL_FLAGS} -ffunction-sections -fdata-sections
                           -fno-sanitize=all)
    add_executable(gp150-min EXCLUDE_FROM_ALL
        src/board/gp150/startup.c src/board/gp150/pins.c src/board/gp150/audio.c src/board/gp150/keys.c
        src/board/gp150/lcd.c src/board/gp150/display.c src/engine/gp150/fx.c src/engine/gp150/reloc.c src/board/gp150/controls.c
        src/board/gp150/flash.c src/board/qme200/flexspi.c src/board/qme200/fmt.c
        src/board/gp150/bt.c src/board/gp150/bt_link.c src/board/gp150/bt_suite.c
        src/engine/chain_prog.c
        src/board/gp150/usb.c src/board/qme200/midi_hw.c src/board/gp150/midi_in.c src/board/gp150/suite.c src/engine/gp150/vfx.c src/engine/gp150/box_msgs.c src/editor/link.c src/editor/lzo.c src/board/gp150/nam.c src/nam/a2.c src/ui/gp150/gp_slots.c src/board/qme200/usb_dcd.c src/usb/usb_midi.c
        src/usb/usb_device.c src/usb/usb_audio.c src/usb/usb_desc.c
        ${GP150_UI_SOURCES} src/model/tuner.c src/dsp/pitch.c src/dsp/polytune.c src/dsp/rfft.c src/board/qme200/libm.c
        src/board/gp150/main.c src/board/gp150/rt1062/system.c src/board/gp150/rt1062/clock.c src/board/gp150/rt1062/time.c
        src/board/gp150/rt1062/safety.c src/board/qme200/i2c_soft.c src/board/qme200/libc.c)
    set_target_properties(gp150-min PROPERTIES OUTPUT_NAME gp150-min.elf LINK_DEPENDS "${GP150_LD}")
    target_include_directories(gp150-min PRIVATE config/gp150 ${APP_INCLUDES} config/freestanding)
    target_compile_definitions(gp150-min PRIVATE ${GP150_STORE} PITCH_RATE=24000.0f USB_AUDIO_RATE=48000u USB_IDENT_GP150
                               BIQUAD_INV_FS=2.0833333e-05f LOOPER_RATE=48000.0f
                               "LOOPER_STATE=__attribute__((section(\".sdram_bss\")))")
    target_compile_options(gp150-min PRIVATE ${FW_OPT} ${COMMON_FLAGS} ${FW_FLAGS})
    target_link_options(gp150-min PRIVATE -T "${GP150_LD}" -Wl,--gc-sections -Wl,--entry=reset_handler
                        -Wl,-Map=${CMAKE_BINARY_DIR}/gp150-min.map)
    target_link_libraries(gp150-min PRIVATE lvgl_gp150 "${BUILTINS}")
    add_dependencies(gp150-min waveod_version)
    target_include_directories(gp150-min PRIVATE "${CMAKE_BINARY_DIR}/generated")
else()
    # ---- PC builds
    # this PC's CPU (fmaf is the FMA instruction, as on the pedal)
    set(HOST_OPT -O2 -g -march=native)
    set(HOST_FLAGS -DWAVEOD_HOST)
    if(WIN32)
        list(APPEND HOST_FLAGS -D_CRT_SECURE_NO_WARNINGS -D_USE_MATH_DEFINES)
    endif()
    # undefined behaviour traps in waveod's code (not LVGL's)
    set(HOST_UB -fsanitize=undefined -fsanitize-trap=undefined)

    add_library(lvgl_host STATIC ${LVGL_SOURCES})
    target_include_directories(lvgl_host PRIVATE ${LVGL_INCLUDES})
    target_compile_options(lvgl_host PRIVATE ${HOST_OPT} ${LVGL_FLAGS} ${HOST_FLAGS})

    add_executable(waveod-sim ${WAVEOD_APP_SOURCES} ${WAVEOD_HOST_SOURCES})
    add_dependencies(waveod-sim waveod_version)
    target_include_directories(waveod-sim PRIVATE ${APP_INCLUDES})
    target_compile_options(waveod-sim PRIVATE ${HOST_OPT} ${HOST_UB} ${COMMON_FLAGS} ${HOST_FLAGS})
    target_link_libraries(waveod-sim PRIVATE lvgl_host)
    if(WIN32)
        target_link_libraries(waveod-sim PRIVATE user32 gdi32)      # the command "window" (host/host_window.c)
    else()
        target_link_libraries(waveod-sim PRIVATE m)                 # the C library's maths, apart from libc on Linux
    endif()

    # the GP-150's screen on the PC: cmake --build --preset host --target gp150-sim (ui/gp150/sim_main.c)
    add_library(lvgl_gp150_host STATIC ${LVGL_SOURCES})
    set_target_properties(lvgl_gp150_host PROPERTIES EXCLUDE_FROM_ALL ON)
    target_include_directories(lvgl_gp150_host PRIVATE config/gp150 third_party/lvgl src/ui)
    target_compile_options(lvgl_gp150_host PRIVATE ${HOST_OPT} ${LVGL_FLAGS} ${HOST_FLAGS})

    add_executable(gp150-sim EXCLUDE_FROM_ALL ${GP150_UI_SOURCES} src/ui/gp150/sim_main.c src/host/png.c)
    target_include_directories(gp150-sim PRIVATE config/gp150 ${APP_INCLUDES})
    target_compile_definitions(gp150-sim PRIVATE ${GP150_STORE} BIQUAD_INV_FS=2.0833333e-05f LOOPER_RATE=48000.0f
                               WAVEOD_HOST)
    target_compile_options(gp150-sim PRIVATE ${HOST_OPT} ${HOST_UB} ${COMMON_FLAGS} ${HOST_FLAGS})
    target_link_libraries(gp150-sim PRIVATE lvgl_gp150_host)
    if(NOT WIN32)
        target_link_libraries(gp150-sim PRIVATE m)
    endif()
    add_dependencies(gp150-sim waveod_version)
    target_include_directories(gp150-sim PRIVATE "${CMAKE_BINARY_DIR}/generated")

    add_executable(waveod-tests ${WAVEOD_TESTED_SOURCES} ${WAVEOD_TEST_SOURCES})
    target_include_directories(waveod-tests PRIVATE ${APP_INCLUDES} tests)
    target_compile_options(waveod-tests PRIVATE ${HOST_OPT} ${HOST_UB} ${COMMON_FLAGS} ${HOST_FLAGS})
    if(NOT WIN32)
        target_link_libraries(waveod-tests PRIVATE m)         # the C library's maths, apart from libc on Linux
    endif()

    # cmake --build --preset host --target check   (the tests that need the original firmware: tools/wvbuild.py)
    add_custom_target(check COMMAND waveod-tests WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" USES_TERMINAL VERBATIM)
endif()
