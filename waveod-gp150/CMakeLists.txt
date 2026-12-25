# waveOD on the GP-150: the pedal's firmware (Arm Toolchain for Embedded), the PC simulator of its screens and its unit
# tests (clang). It uses waveOD's tree: ../waveod, or -DWAVEOD_DIR=PATH, or WAVEOD_DIR in the environment.
#
#   cmake --preset fw   && cmake --build --preset fw     build/fw/gp150-min.elf   (pack it: tools/gp150/pack_waveod.py)
#   cmake --preset host && cmake --build --preset host   build/host/gp150-sim     (renders the screens to PNG files)
#                                                        build/host/gp150-tests
cmake_minimum_required(VERSION 3.25)
project(waveod-gp150 C)

if(NOT WAVEOD_DIR AND DEFINED ENV{WAVEOD_DIR})
    set(WAVEOD_DIR "$ENV{WAVEOD_DIR}")
elseif(NOT WAVEOD_DIR)
    set(WAVEOD_DIR "${CMAKE_SOURCE_DIR}/../waveod")
endif()
get_filename_component(WAVEOD_DIR "${WAVEOD_DIR}" ABSOLUTE)
set(WAVEOD_DIR "${WAVEOD_DIR}" CACHE PATH "waveOD tree" FORCE)

file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS "${WAVEOD_DIR}/third_party/lvgl/src/*.c")
if(NOT LVGL_SOURCES)
    message(FATAL_ERROR "${WAVEOD_DIR}/third_party/lvgl is missing: git submodule update --init")
endif()

# the GP-150's screen: the same sources on the pedal and in its simulator
file(GLOB GP150_UI_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/ui/gp150/fonts/*.c")
list(APPEND GP150_UI_SOURCES ${WAVEOD_DIR}/src/model/route.c ${WAVEOD_DIR}/src/model/route_prog.c src/ui/gp150/gp_ui.c src/ui/gp150/gp_app.c src/ui/gp150/gp_presets.c src/ui/gp150/gp_midi.c src/ui/gp150/gp_eq.c src/ui/gp150/gp_battery.c src/ui/gp150/gp_looper.c ${WAVEOD_DIR}/src/engine/looper.c ${WAVEOD_DIR}/src/dsp/global_eq.c ${WAVEOD_DIR}/src/dsp/biquad.c ${WAVEOD_DIR}/src/fw/globals_default.c ${WAVEOD_DIR}/src/ui/images/icons.c
     ${WAVEOD_DIR}/src/ui/i18n.c ${WAVEOD_DIR}/src/ui/i18n_msgs.c
     ${WAVEOD_DIR}/src/fw/preset_format.c ${WAVEOD_DIR}/src/fw/preset_default.c ${WAVEOD_DIR}/src/fw/preset_controls.c
     ${WAVEOD_DIR}/src/fw/wv_store.c ${WAVEOD_DIR}/src/fw/wv_preset.c ${WAVEOD_DIR}/src/fw/crc32.c)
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
set(APP_INCLUDES src ${WAVEOD_DIR}/src ${WAVEOD_DIR}/config ${WAVEOD_DIR}/third_party/lvgl)
# config/gp150/lv_conf.h first: it includes waveOD's and changes it
set(LVGL_INCLUDES config/gp150 ${WAVEOD_DIR}/config ${WAVEOD_DIR}/third_party/lvgl ${WAVEOD_DIR}/src/ui)

# the version (cmake/version.cmake), rewritten at every build when it changes, in the generated include folder
set(VERSION_H "${CMAKE_BINARY_DIR}/generated/waveod_version.h")
add_custom_target(waveod_version
    COMMAND "${CMAKE_COMMAND}" -DSRC=${WAVEOD_DIR} -DOUT=${VERSION_H} -P "${WAVEOD_DIR}/cmake/version.cmake"
    BYPRODUCTS "${VERSION_H}" VERBATIM)

if(WAVEOD_FW)
    # ---- firmware
    set(FW_OPT -O2 -DNDEBUG -fomit-frame-pointer -gdwarf-4)
    set(FW_FLAGS
        -ffreestanding -fno-builtin -ffunction-sections -fdata-sections -fno-unwind-tables
        -fno-asynchronous-unwind-tables -fno-stack-protector -fno-sanitize=all)
    # compiler-rt for this CPU (the multilib the flags select)
    separate_arguments(_cpu UNIX_COMMAND "${CMAKE_C_FLAGS}")
    execute_process(COMMAND "${CMAKE_C_COMPILER}" --target=${CMAKE_C_COMPILER_TARGET} ${_cpu} -print-libgcc-file-name
                    OUTPUT_VARIABLE BUILTINS OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    file(TO_CMAKE_PATH "${BUILTINS}" BUILTINS)

    # the C and math library: native code, without LTO; without -fno-math-errno, libm's sqrt calls itself for ever
    set(LIBC ${WAVEOD_DIR}/src/board/qme200/libc.c)
    set(LIBM ${WAVEOD_DIR}/src/board/qme200/libm.c)
    set_source_files_properties(${LIBC} ${LIBM} PROPERTIES COMPILE_OPTIONS "-fno-lto")
    set_property(SOURCE ${LIBM} APPEND PROPERTY COMPILE_OPTIONS "-fno-math-errno")

    # ---- minimal GP-150 firmware (one factory effect at a time): the RT1062 parts of qme200 are shared
    set(GP150_LD "${CMAKE_SOURCE_DIR}/src/board/gp150/gp150.ld")
    # its own LVGL (16 bits, config/gp150); the linker script puts it and the screen code in the SDRAM by file name
    add_library(lvgl_gp150 STATIC ${LVGL_SOURCES})
    target_include_directories(lvgl_gp150 PRIVATE ${LVGL_INCLUDES} ${WAVEOD_DIR}/config/freestanding)
    target_compile_options(lvgl_gp150 PRIVATE ${FW_OPT} ${LVGL_FLAGS} -ffunction-sections -fdata-sections
                           -fno-sanitize=all)
    add_executable(gp150-min
        src/board/gp150/startup.c src/board/gp150/pins.c src/board/gp150/audio.c src/board/gp150/keys.c
        src/board/gp150/lcd.c src/board/gp150/display.c src/engine/gp150/fx.c src/engine/gp150/reloc.c src/board/gp150/controls.c
        src/board/gp150/flash.c ${WAVEOD_DIR}/src/board/qme200/flexspi.c ${WAVEOD_DIR}/src/board/qme200/fmt.c
        src/board/gp150/bt.c src/board/gp150/bt_link.c src/board/gp150/bt_suite.c
        ${WAVEOD_DIR}/src/engine/chain_prog.c
        src/board/gp150/usb.c ${WAVEOD_DIR}/src/board/qme200/midi_hw.c src/board/gp150/midi_in.c src/board/gp150/suite.c src/engine/gp150/vfx.c src/engine/gp150/box_msgs.c ${WAVEOD_DIR}/src/editor/link.c ${WAVEOD_DIR}/src/editor/lzo.c src/board/gp150/nam.c ${WAVEOD_DIR}/src/nam/a2.c src/ui/gp150/gp_slots.c ${WAVEOD_DIR}/src/board/qme200/usb_dcd.c ${WAVEOD_DIR}/src/usb/usb_midi.c
        ${WAVEOD_DIR}/src/usb/usb_device.c ${WAVEOD_DIR}/src/usb/usb_audio.c ${WAVEOD_DIR}/src/usb/usb_desc.c
        ${GP150_UI_SOURCES} ${WAVEOD_DIR}/src/model/tuner.c ${WAVEOD_DIR}/src/dsp/pitch.c ${WAVEOD_DIR}/src/dsp/polytune.c ${WAVEOD_DIR}/src/dsp/rfft.c ${LIBM}
        src/board/gp150/main.c src/board/gp150/rt1062/system.c src/board/gp150/rt1062/clock.c src/board/gp150/rt1062/time.c
        src/board/gp150/rt1062/safety.c ${WAVEOD_DIR}/src/board/qme200/i2c_soft.c ${LIBC})
    set_target_properties(gp150-min PROPERTIES OUTPUT_NAME gp150-min.elf LINK_DEPENDS "${GP150_LD}")
    target_include_directories(gp150-min PRIVATE config/gp150 ${APP_INCLUDES} ${WAVEOD_DIR}/config/freestanding)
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

    # the GP-150's screen on the PC: src/ui/gp150/sim_main.c
    add_library(lvgl_gp150_host STATIC ${LVGL_SOURCES})
    target_include_directories(lvgl_gp150_host PRIVATE ${LVGL_INCLUDES})
    target_compile_options(lvgl_gp150_host PRIVATE ${HOST_OPT} ${LVGL_FLAGS} ${HOST_FLAGS})

    add_executable(gp150-sim ${GP150_UI_SOURCES} src/ui/gp150/sim_main.c ${WAVEOD_DIR}/src/host/png.c)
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

    add_executable(gp150-tests tests/test_main.c tests/test_bt.c tests/test_vfx.c src/board/gp150/bt_link.c
        ${WAVEOD_DIR}/src/fw/crc32.c)
    target_include_directories(gp150-tests PRIVATE ${APP_INCLUDES} ${WAVEOD_DIR}/tests)
    target_compile_options(gp150-tests PRIVATE ${HOST_OPT} ${HOST_UB} ${COMMON_FLAGS} ${HOST_FLAGS})
    if(NOT WIN32)
        target_link_libraries(gp150-tests PRIVATE m)
    endif()

    # cmake --build --preset host --target check
    add_custom_target(check COMMAND gp150-tests WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" USES_TERMINAL VERBATIM)
endif()
