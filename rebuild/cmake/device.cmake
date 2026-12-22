# Device build: the application image and its guards (FIRMWARE-PLAN 3.1, 9).

set(LINKER_SCRIPT ${REBUILD_ROOT}/board/at32f403arct7_app.ld)
set(IMAGE_NAME "rebuild_artist_88x_dev" CACHE STRING
    "Packed file name without .bin; must match iMap's *artist_88x_* pattern")
set(TINYUSB ${REBUILD_ROOT}/third_party/tinyusb/src)

# Our code: strict C11 (D4). Third-party targets opt into GNU extensions.
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CPU_FLAGS -mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16)

# Reproducible output: no absolute paths in debug info or __FILE__.
set(REPRO_FLAGS
    -ffile-prefix-map=${REBUILD_ROOT}=rebuild
    -ffile-prefix-map=${CMAKE_BINARY_DIR}=build
    -Wdate-time -Werror=date-time)

# -fno-strict-aliasing: TinyUSB requires it (osal_none.h copies queued events
# as intptr_t elements). Without it GCC -Os deleted the whole USB event
# dispatch of image eb6924c3, which then never enumerated (M1-LOG, step 4,
# 2026-12-16). The probe "strictalias" below proves the guard that catches it.
set(DEVICE_COMMON_FLAGS
    ${CPU_FLAGS} ${REPRO_FLAGS}
    -Os -g3 -ffunction-sections -fdata-sections -fno-common
    -Wall -Wextra)
add_library(device_options INTERFACE)
target_compile_options(device_options INTERFACE ${DEVICE_COMMON_FLAGS} -fno-strict-aliasing)
target_compile_definitions(device_options INTERFACE AT32F403ARCT7 USE_STDPERIPH_DRIVER)
target_include_directories(device_options INTERFACE
    ${REBUILD_ROOT}/board
    ${REBUILD_ROOT}/app
    ${REBUILD_ROOT}/drivers
    ${REBUILD_ROOT}/core
    ${REBUILD_ROOT}/core/tables
    ${TINYUSB}
    ${ARTERY_LIB}/cmsis/cm4/core_support
    ${ARTERY_LIB}/cmsis/cm4/device_support
    ${ARTERY_LIB}/drivers/inc)
target_link_options(device_options INTERFACE
    ${CPU_FLAGS} -nostartfiles --specs=nano.specs --specs=nosys.specs
    -Wl,--gc-sections -Wl,--no-warn-rwx-segments
    -Wl,--print-memory-usage)

# Third-party sources (warnings are theirs, not ours). No flash driver:
# keyboard images before M7 cannot write flash (SAFETY rule 19b).
add_library(artery STATIC
    ${ARTERY_LIB}/cmsis/cm4/device_support/system_at32f403a_407.c
    ${ARTERY_LIB}/drivers/src/at32f403a_407_crm.c
    ${ARTERY_LIB}/drivers/src/at32f403a_407_tmr.c)
target_link_libraries(artery PUBLIC device_options)
target_compile_options(artery PRIVATE -w)

add_library(tinyusb STATIC
    ${TINYUSB}/tusb.c
    ${TINYUSB}/common/tusb_fifo.c
    ${TINYUSB}/device/usbd.c
    ${TINYUSB}/class/midi/midi_device.c
    ${TINYUSB}/portable/st/stm32_fsdev/dcd_stm32_fsdev.c
    ${TINYUSB}/portable/st/stm32_fsdev/fsdev_common.c)
target_link_libraries(tinyusb PUBLIC device_options)
# TinyUSB uses the GNU `asm` keyword.
target_compile_options(tinyusb PRIVATE -w)
set_target_properties(tinyusb PROPERTIES C_EXTENSIONS ON)

file(GLOB STOCK_TABLE_SOURCES CONFIGURE_DEPENDS ${REBUILD_ROOT}/core/tables/stock_*.c)
add_library(core STATIC
    ${REBUILD_ROOT}/core/config.c
    ${REBUILD_ROOT}/core/usb_strings.c
    ${REBUILD_ROOT}/core/keyboard.c
    ${REBUILD_ROOT}/core/keybed.c
    ${REBUILD_ROOT}/core/panel.c
    ${REBUILD_ROOT}/core/display.c
    ${REBUILD_ROOT}/core/encoder.c
    ${REBUILD_ROOT}/core/buttons.c
    ${REBUILD_ROOT}/core/settings.c
    ${REBUILD_ROOT}/core/analog.c
    ${REBUILD_ROOT}/core/feedback.c
    ${STOCK_TABLE_SOURCES})
target_link_libraries(core PUBLIC device_options)

set(BOARD_SOURCES
    ${REBUILD_ROOT}/board/startup.c
    ${REBUILD_ROOT}/board/board.c
    ${REBUILD_ROOT}/board/clock.c
    ${REBUILD_ROOT}/board/tick.c
    ${REBUILD_ROOT}/board/usb_hw.c
    ${REBUILD_ROOT}/drivers/usb_midi.c
    ${REBUILD_ROOT}/drivers/keybed_hw.c
    ${REBUILD_ROOT}/drivers/panel_hw.c
    ${REBUILD_ROOT}/drivers/analog_hw.c
    ${REBUILD_ROOT}/drivers/ch423s.c
    ${REBUILD_ROOT}/drivers/din_midi.c
    ${REBUILD_ROOT}/app/panel_app.c
    ${REBUILD_ROOT}/app/service.c)
add_library(board STATIC ${BOARD_SOURCES})
# Stock's settings pages for reading (app/stock_pages_ro.c) in every image
# without the stock-settings writer; ub_app links the writer's window
# instead (drivers/stock_settings_store.h; M6).
add_library(stock_pages_ro STATIC ${REBUILD_ROOT}/app/stock_pages_ro.c)
target_link_libraries(stock_pages_ro PUBLIC device_options)
target_link_libraries(board PUBLIC device_options artery tinyusb core stock_pages_ro)

# The update-flag writer: alone in its library and in the linker's
# .flag_writer window (drivers/update_flag.h). The only code that can unlock
# flash in every application image except ub_app, which also links the
# settings writer (below).
add_library(flag_writer STATIC ${REBUILD_ROOT}/drivers/update_flag.c)
target_link_libraries(flag_writer PUBLIC device_options)
# The vector table fills every IRQ with Default_Handler, then overrides some.
set_source_files_properties(${REBUILD_ROOT}/board/startup.c
    PROPERTIES COMPILE_OPTIONS "-Wno-override-init")

# Links an executable, then runs the guards on it: forbidden-symbol check
# (every flash driver function), no symbol inside the vendor bootloader, and
# flash_guard.py on the raw binary in flag-writer mode (unlock keys,
# flash-controller and flag-page addresses only inside the pinned flag-writer
# window; no bootloader addresses; literal or movw/movt), then the pack step.
# A failing guard fails the build of that target. An extra argument
# REQUIRE_WRITER also requires the flag writer to be linked at 0x08006200.
function(firmware_image target out_name)
  set(_writer)
  if("REQUIRE_WRITER" IN_LIST ARGN)
    set(_writer --require-flag-writer)
  endif()
  set_target_properties(${target} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${LINKER_SCRIPT})
  target_link_options(${target} PRIVATE -T${LINKER_SCRIPT})
  target_link_options(${target} PRIVATE -Wl,-Map=$<TARGET_FILE_DIR:${target}>/${target}.map)
  # The old packed image goes first, so a refused build never leaves a
  # stale file under an installable name.
  set(_packed $<TARGET_FILE_DIR:${target}>/${out_name}.bin)
  set(_raw $<TARGET_FILE_DIR:${target}>/${target}.raw.bin)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -f ${_packed} ${_packed}.sha256
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${target}> ${_raw}
    COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
            --nm ${CMAKE_NM} --elf $<TARGET_FILE:${target}> --flag-writer ${_writer} --bin ${_raw} --require-usb
    COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/pack.py
            --elf $<TARGET_FILE:${target}> --bin ${_raw} --out ${_packed}
    VERBATIM)
endfunction()

add_executable(firmware ${REBUILD_ROOT}/app/main.c)
target_link_libraries(firmware PRIVATE board flag_writer)
firmware_image(firmware ${IMAGE_NAME} REQUIRE_WRITER)

# --- The chained loader (research/BOOTLOADER-PLAN.md, position B) ---------
# Its own link script and post-build: raw binary, then boot_pack.py fills
# in the header's length and CRC and writes build/device/loader.bin. Not an
# installable file by itself (no *artist_88x_* name); the combined image
# with an application is made by boot_pack.py combine.
set(LOADER_LINKER_SCRIPT ${REBUILD_ROOT}/board/at32f403arct7_boot.ld)
set(BOOT_SOURCES
    ${REBUILD_ROOT}/boot/entry.c
    ${REBUILD_ROOT}/boot/crc32.c
    ${REBUILD_ROOT}/boot/loader.c
    ${REBUILD_ROOT}/boot/flash_drv.c
    ${REBUILD_ROOT}/boot/image.c
    ${REBUILD_ROOT}/boot/decide.c
    ${REBUILD_ROOT}/boot/install.c
    ${REBUILD_ROOT}/boot/journal.c
    ${REBUILD_ROOT}/boot/swap.c
    ${REBUILD_ROOT}/boot/flow.c
    ${REBUILD_ROOT}/boot/sysex7.c
    ${REBUILD_ROOT}/boot/proto.c
    ${REBUILD_ROOT}/drivers/usb_midi.c)
add_executable(loader ${BOOT_SOURCES})
target_include_directories(loader PRIVATE ${REBUILD_ROOT}/boot)
target_compile_definitions(loader PRIVATE BOOT_DEVICE)
target_link_libraries(loader PRIVATE device_options flag_writer artery tinyusb core)
target_link_options(loader PRIVATE -Wl,-Map=$<TARGET_FILE_DIR:loader>/loader.map)
target_link_options(loader PRIVATE -T${LOADER_LINKER_SCRIPT})
set_target_properties(loader PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${LOADER_LINKER_SCRIPT})
add_custom_command(TARGET loader POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_FILE_DIR:loader>/loader.bin
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:loader> $<TARGET_FILE_DIR:loader>/loader.raw.bin
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
          --nm ${CMAKE_NM} --objdump ${CMAKE_OBJDUMP} --elf $<TARGET_FILE:loader> --loader
          --bin $<TARGET_FILE_DIR:loader>/loader.raw.bin --require-usb
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/boot_pack.py loader
          --raw $<TARGET_FILE_DIR:loader>/loader.raw.bin --out $<TARGET_FILE_DIR:loader>/loader.bin
  VERBATIM)

# --- The unified bootloader at 0x08000000 (research/UNIFIED-BOOTLOADER-DESIGN.md)
# Built with BOOT_UNIFIED (its memory map, protocol 3, the journal's image
# records). Not installable over USB by design (UD2): it goes on the bench
# over J6 only (UB-L5). Output: ub_boot.elf and ub_boot.raw.bin; the header
# is filled in by boot_pack.py unified -> ub_boot.bin.
set(UB_LINKER_SCRIPT ${REBUILD_ROOT}/board/at32f403arct7_ub.ld)
set(UB_SOURCES
    ${REBUILD_ROOT}/boot/ub_entry.c
    ${REBUILD_ROOT}/boot/ub_main.c
    ${REBUILD_ROOT}/boot/ub_hw.c
    ${REBUILD_ROOT}/boot/ub_flag.c
    ${REBUILD_ROOT}/boot/ub_usbdesc.c
    ${REBUILD_ROOT}/boot/crc32.c
    ${REBUILD_ROOT}/boot/flash_drv.c
    ${REBUILD_ROOT}/boot/image.c
    ${REBUILD_ROOT}/boot/install.c
    ${REBUILD_ROOT}/boot/journal.c
    ${REBUILD_ROOT}/boot/swap.c
    ${REBUILD_ROOT}/boot/slotcheck.c
    ${REBUILD_ROOT}/boot/uflow.c
    ${REBUILD_ROOT}/boot/uinstall.c
    ${REBUILD_ROOT}/boot/vproto.c
    ${REBUILD_ROOT}/boot/proto.c
    ${REBUILD_ROOT}/boot/sysex7.c
    ${REBUILD_ROOT}/drivers/usb_midi.c)
# Libraries rebuilt for the bootloader without if-conversion (see below).
foreach(_lib artery tinyusb core)
  get_target_property(_srcs ${_lib} SOURCES)
  add_library(${_lib}_noit STATIC ${_srcs})
  target_link_libraries(${_lib}_noit PUBLIC device_options)
  target_compile_options(${_lib}_noit PRIVATE -w -fno-if-conversion -fno-if-conversion2)
endforeach()
set_target_properties(tinyusb_noit PROPERTIES C_EXTENSIONS ON)
add_executable(ub_boot ${UB_SOURCES})
target_include_directories(ub_boot PRIVATE ${REBUILD_ROOT}/boot ${REBUILD_ROOT}/board)
target_compile_definitions(ub_boot PRIVATE BOOT_DEVICE BOOT_UNIFIED UB_UPDATE_DESCRIPTORS)
# No predicated (IT-block) memory access: Unicorn 2.1.4 loses the Thumb IT
# state after a hooked store inside an IT block (reproduced 2026-12-17), so
# the emulated gates would not run what the chip runs. tools/check_no_it_mem.py
# checks the result.
target_compile_options(ub_boot PRIVATE -fno-if-conversion -fno-if-conversion2)
target_link_libraries(ub_boot PRIVATE device_options artery_noit tinyusb_noit core_noit)
target_link_options(ub_boot PRIVATE -Wl,-Map=$<TARGET_FILE_DIR:ub_boot>/ub_boot.map -T${UB_LINKER_SCRIPT})
set_target_properties(ub_boot PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${UB_LINKER_SCRIPT})
add_custom_command(TARGET ub_boot POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_FILE_DIR:ub_boot>/ub_boot.bin
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:ub_boot> $<TARGET_FILE_DIR:ub_boot>/ub_boot.raw.bin
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/boot_pack.py unified
          --raw $<TARGET_FILE_DIR:ub_boot>/ub_boot.raw.bin --out $<TARGET_FILE_DIR:ub_boot>/ub_boot.bin
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard.py $<TARGET_FILE_DIR:ub_boot>/ub_boot.bin --mode unified
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_no_it_mem.py --objdump ${CMAKE_OBJDUMP} $<TARGET_FILE:ub_boot>)
add_test(NAME guard.unified_clean
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard.py $<TARGET_FILE_DIR:ub_boot>/ub_boot.bin --mode unified)
add_test(NAME guard.unified_no_it_mem
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_no_it_mem.py --objdump ${CMAKE_OBJDUMP} $<TARGET_FILE:ub_boot>)
add_test(NAME guard.unified_probes
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard_unified_probes.py $<TARGET_FILE_DIR:ub_boot>/ub_boot.bin)
add_test(NAME guard.unified_refused_for_usb
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard.py $<TARGET_FILE_DIR:ub_boot>/ub_boot.bin)
set_tests_properties(guard.unified_refused_for_usb PROPERTIES WILL_FAIL TRUE)
# The application behind the unified bootloader (design 7): linked at
# 0x08006000 with its header, the pinned flag writer at 0x08006200 (iMap's
# request writes the flag, as stock does). Post-build: the plain image's
# guards (flag-writer mode, the writer required), then boot_pack.py ub-app.
set(UB_APP_LINKER_SCRIPT ${REBUILD_ROOT}/board/at32f403arct7_ub_app.ld)
add_library(board_ub STATIC ${BOARD_SOURCES})
target_link_libraries(board_ub PUBLIC device_options artery tinyusb core boot_pure)
target_compile_definitions(board_ub PUBLIC BOARD_APP_BASE=0x08006000u BOOT_BEHIND_LOADER BOOT_UB_APP BOOT_UNIFIED)
# The settings record writer and reader (DEBOUNCE-DESIGN DB4-DB5; SAFETY 19b
# as changed by the user on 2026-12-20): the second and last code that can
# unlock flash, alone in its library and in the linker's .settings_writer
# window. Only ub_app links it; every other image keeps the debounce in RAM.
add_library(settings_writer STATIC ${REBUILD_ROOT}/drivers/settings_store.c)
target_link_libraries(settings_writer PUBLIC device_options)
# The stock-settings writer (M6-PLAN D-M6-1; SAFETY 19b as changed by the
# user on 2026-12-21): the third and last code that can unlock flash, alone
# in its library and in the linker's .stock_settings_writer window
# 0x08006500-0x080067FF, with the pages' reader. Only ub_app links it, with
# its own build of the board (APP_STOCK_STORE: panel_app's saves call it);
# every other image reads the pages through stock_pages_ro and writes none.
add_library(stock_settings_writer STATIC ${REBUILD_ROOT}/drivers/stock_settings_store.c)
target_link_libraries(stock_settings_writer PUBLIC device_options)
# Every constant inside the window: no switch converted into a lookup table
# (GCC put the page addresses in .rodata, outside the pinned bytes, on the
# first build), no jump tables; no if-conversion (IT blocks), as ub_boot, so
# the emulated gates run what the chip runs.
set(STOCK_WRITER_FLAGS -fno-tree-switch-conversion -fno-jump-tables -fno-if-conversion -fno-if-conversion2)
target_compile_options(stock_settings_writer PRIVATE ${STOCK_WRITER_FLAGS})
add_library(board_ub_store STATIC ${BOARD_SOURCES})
target_link_libraries(board_ub_store PUBLIC device_options artery tinyusb core boot_pure)
target_compile_definitions(board_ub_store PUBLIC BOARD_APP_BASE=0x08006000u BOOT_BEHIND_LOADER BOOT_UB_APP
    BOOT_UNIFIED APP_STOCK_STORE)
add_executable(ub_app
    ${REBUILD_ROOT}/app/main.c
    ${REBUILD_ROOT}/app/app_header.c
    ${REBUILD_ROOT}/app/boot_request.c)
target_link_libraries(ub_app PRIVATE board_ub_store flag_writer settings_writer stock_settings_writer)
target_compile_definitions(ub_app PRIVATE APP_SETTINGS_STORE)
target_link_options(ub_app PRIVATE -T${UB_APP_LINKER_SCRIPT} -Wl,-Map=$<TARGET_FILE_DIR:ub_app>/ub_app.map)
set_target_properties(ub_app PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${UB_APP_LINKER_SCRIPT})
# The fourth version byte of ub_firmware.bin: 1.0.7.<FW_BUILD>. Raise it here
# for a local milestone build; the public repository's release workflow passes
# -DFW_BUILD=<next free number> and reads this line as the lowest one to use.
if(NOT DEFINED FW_BUILD)
  set(FW_BUILD 6)
endif()
math(EXPR FW_BUILD_NEXT "${FW_BUILD} + 1")
add_custom_command(TARGET ub_app POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_FILE_DIR:ub_app>/ub_firmware.bin
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:ub_app> $<TARGET_FILE_DIR:ub_app>/ub_app.raw.bin
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
          --nm ${CMAKE_NM} --elf $<TARGET_FILE:ub_app> --flag-writer --require-flag-writer
          --require-settings-writer --require-stock-settings-writer
          --bin $<TARGET_FILE_DIR:ub_app>/ub_app.raw.bin --require-usb
  # Header build byte 6 (1.0.7.6, M6 follow-up 2026-12-21): the first image
  # that writes stock's settings pages (M6), so its install can be told apart
  # on the unit. (Build 4, 1.0.7.4, was the first with fix K19 (F19);
  # build 2, 1.0.7.2, the first with F18 and the stored debounce, tag
  # debounce-image-9ed5c5b7.)
  # The version reply to iMap stays 1.07 (D6).
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/boot_pack.py ub-app --build ${FW_BUILD}
          --raw $<TARGET_FILE_DIR:ub_app>/ub_app.raw.bin --out $<TARGET_FILE_DIR:ub_app>/ub_firmware.bin
  # The same code with the next header build byte (1.0.7.7 beside 1.0.7.6), so a live v2 install
  # really rewrites slot A, as firmware_slot_b1 did for BL5/BL7. (Builds 1
  # and 3 were this file before; the a88 pins and tests use the 1.0.7.1 one
  # from build/ub5-device.)
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/boot_pack.py ub-app --build ${FW_BUILD_NEXT}
          --raw $<TARGET_FILE_DIR:ub_app>/ub_app.raw.bin --out $<TARGET_FILE_DIR:ub_app>/ub_firmware_b1.bin
  VERBATIM)
# Trial test images behind the unified bootloader (UB5 trial gates), as the
# firmware_slot_* ones below but linked at 0x08006000 with the flag writer
# and packed with boot_pack.py ub-app --build 9. Emulated gates only: never
# for a unit without their own go.
function(ub_trial_test_image name defs)
  add_executable(${name} ${REBUILD_ROOT}/app/main.c ${REBUILD_ROOT}/app/app_header.c
      ${REBUILD_ROOT}/app/boot_request.c)
  target_link_libraries(${name} PRIVATE board_ub flag_writer stock_pages_ro)
  target_compile_definitions(${name} PRIVATE ${defs})
  target_link_options(${name} PRIVATE -T${UB_APP_LINKER_SCRIPT})
  set_target_properties(${name} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${UB_APP_LINKER_SCRIPT})
  add_custom_command(TARGET ${name} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}> $<TARGET_FILE_DIR:${name}>/${name}.raw.bin
    COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
            --nm ${CMAKE_NM} --elf $<TARGET_FILE:${name}> --flag-writer
            --bin $<TARGET_FILE_DIR:${name}>/${name}.raw.bin
    COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/boot_pack.py ub-app --build 9
            --raw $<TARGET_FILE_DIR:${name}>/${name}.raw.bin --out $<TARGET_FILE_DIR:${name}>/${name}.bin
    VERBATIM)
endfunction()
ub_trial_test_image(ub_firmware_hang "APP_TEST_HANG")
ub_trial_test_image(ub_firmware_nousb "APP_TEST_NO_USB;APP_TRIAL_FEED_MS=3000u")
ub_trial_test_image(ub_firmware_o9 "APP_TEST_NO_LICK_FEED")
# UB0 size spike (research/UNIFIED-BOOTLOADER-PLAN.md 3.1): the loader plus
# drafts of the unified bootloader's new parts, linked at 0x08000000 in
# 24 KB. Only an ELF for measuring; no .bin, no post-build, never flashed.
add_executable(ub_spike ${BOOT_SOURCES} ${REBUILD_ROOT}/boot/spike/ub_spike.c ${REBUILD_ROOT}/board/clock.c)
target_include_directories(ub_spike PRIVATE ${REBUILD_ROOT}/boot ${REBUILD_ROOT}/boot/spike ${REBUILD_ROOT}/board)
target_compile_definitions(ub_spike PRIVATE BOOT_DEVICE UB_SPIKE)
target_link_libraries(ub_spike PRIVATE device_options flag_writer artery tinyusb core)
target_link_options(ub_spike PRIVATE -Wl,-Map=$<TARGET_FILE_DIR:ub_spike>/ub_spike.map -T${REBUILD_ROOT}/board/at32f403arct7_ub_spike.ld)
set_target_properties(ub_spike PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${REBUILD_ROOT}/board/at32f403arct7_ub_spike.ld)

# Loader probes (gate G5 layer 4, G1): the loader built with one deliberate
# fault each; its guards must refuse it, for the stated reason.
function(loader_probe name def)
  add_executable(probe_boot_${name} EXCLUDE_FROM_ALL ${BOOT_SOURCES})
  target_include_directories(probe_boot_${name} PRIVATE ${REBUILD_ROOT}/boot)
  target_compile_definitions(probe_boot_${name} PRIVATE BOOT_DEVICE ${def})
  target_link_libraries(probe_boot_${name} PRIVATE device_options flag_writer artery tinyusb core)
  target_link_options(probe_boot_${name} PRIVATE -T${LOADER_LINKER_SCRIPT})
  set_target_properties(probe_boot_${name} PROPERTIES SUFFIX ".elf")
  add_custom_command(TARGET probe_boot_${name} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:probe_boot_${name}> $<TARGET_FILE_DIR:loader>/probe_boot_${name}.raw.bin
    COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
            --nm ${CMAKE_NM} --objdump ${CMAKE_OBJDUMP} --elf $<TARGET_FILE:probe_boot_${name}> --loader
            --bin $<TARGET_FILE_DIR:loader>/probe_boot_${name}.raw.bin --require-usb
    VERBATIM)
endfunction()
loader_probe(widelimit BOOT_PROBE_WIDE_LIMIT)
loader_probe(fp BOOT_PROBE_FP)
loader_probe(usd BOOT_PROBE_USD)
set(BOOT_PROBE_NAMES widelimit fp usd)
set(BOOT_PROBE_REASONS
    "FLASH DRIVER window 0x08006300-0x080065ff does not match the reviewed bytes"
    "FLOATING-POINT INSTRUCTION in the loader"
    "FORBIDDEN CONSTANT (in image|built by movw/movt): 0x45670123 \\(flash unlock key 1 outside the windows\\)")
foreach(name reason IN ZIP_LISTS BOOT_PROBE_NAMES BOOT_PROBE_REASONS)
  add_test(NAME guard.boot_${name}_fails
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target probe_boot_${name})
  set_tests_properties(guard.boot_${name}_fails PROPERTIES WILL_FAIL TRUE RESOURCE_LOCK device_build_tree)
  add_test(NAME guard.boot_${name}_reason
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target probe_boot_${name})
  set_tests_properties(guard.boot_${name}_reason PROPERTIES
    PASS_REGULAR_EXPRESSION "${reason}" RESOURCE_LOCK device_build_tree)
endforeach()
# The real loader and the combined image pass their guards.
add_test(NAME guard.loader_clean
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
          --nm ${CMAKE_NM} --objdump ${CMAKE_OBJDUMP} --elf $<TARGET_FILE:loader> --loader
          --bin $<TARGET_FILE_DIR:loader>/loader.raw.bin --require-usb)
add_test(NAME guard.combined_flash_guard
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard.py
          $<TARGET_FILE_DIR:loader>/rebuild_artist_88x_boot.bin)
add_test(NAME guard.combined_refused_by_old_modes
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard.py
          $<TARGET_FILE_DIR:loader>/loader.bin --mode flag-writer)
set_tests_properties(guard.combined_refused_by_old_modes PROPERTIES WILL_FAIL TRUE)
# --- The application behind the loader (slot A, BL4) ----------------------
# The same application, linked at 0x0800B000 with an image header, holding
# no flash write at all (requests go to the loader through the RAM cell).
# Post-build: the guards in no-flash-write mode, the header (boot_pack.py
# app), then the combined image, loader + application, for the vendor
# bootloader's upload path: rebuild_artist_88x_boot.bin.
set(SLOT_LINKER_SCRIPT ${REBUILD_ROOT}/board/at32f403arct7_slot.ld)
add_library(boot_pure STATIC
    ${REBUILD_ROOT}/boot/crc32.c
    ${REBUILD_ROOT}/boot/image.c
    ${REBUILD_ROOT}/boot/sysex7.c
    ${REBUILD_ROOT}/boot/proto.c
    ${REBUILD_ROOT}/boot/install.c
    ${REBUILD_ROOT}/boot/journal.c
    ${REBUILD_ROOT}/boot/swap.c
    ${REBUILD_ROOT}/boot/decide.c)
target_include_directories(boot_pure PUBLIC ${REBUILD_ROOT}/boot)
target_link_libraries(boot_pure PUBLIC device_options)
add_library(board_slot STATIC ${BOARD_SOURCES})
target_link_libraries(board_slot PUBLIC device_options artery tinyusb core boot_pure stock_pages_ro)
target_compile_definitions(board_slot PUBLIC BOARD_APP_BASE=0x0800B000u BOOT_BEHIND_LOADER)
add_executable(firmware_slot
    ${REBUILD_ROOT}/app/main.c
    ${REBUILD_ROOT}/app/app_header.c
    ${REBUILD_ROOT}/app/boot_request.c)
target_link_libraries(firmware_slot PRIVATE board_slot)
target_link_options(firmware_slot PRIVATE -T${SLOT_LINKER_SCRIPT}
    -Wl,-Map=$<TARGET_FILE_DIR:firmware_slot>/firmware_slot.map)
set_target_properties(firmware_slot PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${SLOT_LINKER_SCRIPT})
add_dependencies(firmware_slot loader)
set(_slot_dir $<TARGET_FILE_DIR:firmware_slot>)
add_custom_command(TARGET firmware_slot POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -f ${_slot_dir}/firmware_slot.bin
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:firmware_slot> ${_slot_dir}/firmware_slot.raw.bin
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
          --nm ${CMAKE_NM} --elf $<TARGET_FILE:firmware_slot> --no-flash-write
          --bin ${_slot_dir}/firmware_slot.raw.bin --require-usb
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/boot_pack.py app
          --raw ${_slot_dir}/firmware_slot.raw.bin --out ${_slot_dir}/firmware_slot.bin
  # The same code with header build byte 1 (1.0.7.1): the live v2 update
  # (BL5) then really rewrites slot A instead of finding it equal.
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/boot_pack.py app --build 1
          --raw ${_slot_dir}/firmware_slot.raw.bin --out ${_slot_dir}/firmware_slot_b1.bin
  VERBATIM)
# The combined image is remade whenever either part was relinked.
add_custom_target(boot_image ALL
  COMMAND ${CMAKE_COMMAND} -E rm -f ${_slot_dir}/rebuild_artist_88x_boot.bin
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/boot_pack.py combine
          --loader ${_slot_dir}/loader.bin --app ${_slot_dir}/firmware_slot.bin
          --out ${_slot_dir}/rebuild_artist_88x_boot.bin
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard.py ${_slot_dir}/rebuild_artist_88x_boot.bin
  DEPENDS loader firmware_slot
  VERBATIM)

# Test images for the trial start (L2, plan 7.3), for the emulated gates
# only: never for a unit without their own go. Each carries the trial flag
# and is packed for slot A with header build byte 9.
#   firmware_slot_hang   hangs at once, never feeds the watchdog
#   firmware_slot_nousb  runs, feeds, but has no USB, so it never confirms;
#                        its feeding window is 3 s (product: 30 s) so the
#                        emulated gate runs in minutes, not hours
#   firmware_slot_o9     see below
function(trial_test_image name defs)
  add_executable(${name} ${REBUILD_ROOT}/app/main.c ${REBUILD_ROOT}/app/app_header.c
      ${REBUILD_ROOT}/app/boot_request.c)
  target_link_libraries(${name} PRIVATE board_slot)
  target_compile_definitions(${name} PRIVATE ${defs})
  target_link_options(${name} PRIVATE -T${SLOT_LINKER_SCRIPT})
  set_target_properties(${name} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${SLOT_LINKER_SCRIPT})
  add_custom_command(TARGET ${name} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}> ${_slot_dir}/${name}.raw.bin
    COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
            --nm ${CMAKE_NM} --elf $<TARGET_FILE:${name}> --no-flash-write
            --bin ${_slot_dir}/${name}.raw.bin
    COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/boot_pack.py app --build 9
            --raw ${_slot_dir}/${name}.raw.bin --out ${_slot_dir}/${name}.bin
    VERBATIM)
endfunction()
trial_test_image(firmware_slot_hang "APP_TEST_HANG")
trial_test_image(firmware_slot_nousb "APP_TEST_NO_USB;APP_TRIAL_FEED_MS=3000u")
# The normal application without the LICK backstop (main.c): after it
# confirms, nothing feeds the watchdog, so if a reset did not stop it (O9
# false) the unit resets about every 8 s until a power cycle. For the O9
# check on the unit (BL7 runbook), with its own go.
trial_test_image(firmware_slot_o9 "APP_TEST_NO_LICK_FEED")

# --- Negative probes: each must fail to build, for the stated reason. ------
add_library(artery_flash_probe STATIC ${ARTERY_LIB}/drivers/src/at32f403a_407_flash.c)
target_link_libraries(artery_flash_probe PUBLIC device_options)
target_compile_definitions(artery_flash_probe PUBLIC PROBE_FLASH_DRIVER)
target_compile_options(artery_flash_probe PRIVATE -w)

add_executable(probe_oversize EXCLUDE_FROM_ALL ${REBUILD_ROOT}/tests/probes/oversize.c)
target_link_libraries(probe_oversize PRIVATE board)
firmware_image(probe_oversize probe_artist_88x_oversize)

add_executable(probe_forbidden EXCLUDE_FROM_ALL ${REBUILD_ROOT}/tests/probes/forbidden.c)
target_link_libraries(probe_forbidden PRIVATE board artery_flash_probe)
firmware_image(probe_forbidden probe_artist_88x_forbidden)

add_executable(probe_flashwrite EXCLUDE_FROM_ALL ${REBUILD_ROOT}/tests/probes/flashwrite.c)
target_link_libraries(probe_flashwrite PRIVATE board artery_flash_probe)
firmware_image(probe_flashwrite probe_artist_88x_flashwrite)

add_executable(probe_flashkey EXCLUDE_FROM_ALL ${REBUILD_ROOT}/tests/probes/flashkey.c)
target_link_libraries(probe_flashkey PRIVATE board)
firmware_image(probe_flashkey probe_artist_88x_flashkey)

# flash_guard.py rules, one probe each (no other rule may be the reason).
foreach(p flashkey_movw flashctrl bootptr bootsym)
  add_executable(probe_${p} EXCLUDE_FROM_ALL ${REBUILD_ROOT}/tests/probes/${p}.c)
  target_link_libraries(probe_${p} PRIVATE board)
  firmware_image(probe_${p} probe_artist_88x_${p})
endforeach()
# The bootloader's flash-unlock routine (FUN_080019b8), as a linked symbol.
target_link_options(probe_bootsym PRIVATE -Wl,--defsym=boot_flash_unlock=0x080019B9)

# The flag-writer rules: the real image with a tampered writer (writes 0x0001),
# and an image that names the flag page outside the window.
add_library(flag_writer_tamper STATIC EXCLUDE_FROM_ALL ${REBUILD_ROOT}/drivers/update_flag.c)
target_link_libraries(flag_writer_tamper PUBLIC device_options)
target_compile_definitions(flag_writer_tamper PRIVATE UPDATE_FLAG_PROBE_TAMPER)
add_executable(probe_flagwriter_tamper EXCLUDE_FROM_ALL ${REBUILD_ROOT}/app/main.c)
target_link_libraries(probe_flagwriter_tamper PRIVATE board flag_writer_tamper)
firmware_image(probe_flagwriter_tamper probe_artist_88x_flagwriter_tamper REQUIRE_WRITER)
add_executable(probe_flagaddr EXCLUDE_FROM_ALL ${REBUILD_ROOT}/tests/probes/flagaddr.c)
target_link_libraries(probe_flagaddr PRIVATE board)
firmware_image(probe_flagaddr probe_artist_88x_flagaddr)

# The settings-writer rules (DEBOUNCE-DESIGN DB5): ub_app with a tampered
# writer (sector 120 instead of 121), and an image that names the settings
# sector outside the window. Each must fail to build.
add_library(settings_writer_tamper STATIC EXCLUDE_FROM_ALL ${REBUILD_ROOT}/drivers/settings_store.c)
target_link_libraries(settings_writer_tamper PUBLIC device_options)
target_compile_definitions(settings_writer_tamper PRIVATE SETTINGS_PROBE_TAMPER)
add_executable(probe_settings_tamper EXCLUDE_FROM_ALL
    ${REBUILD_ROOT}/app/main.c ${REBUILD_ROOT}/app/app_header.c ${REBUILD_ROOT}/app/boot_request.c)
target_link_libraries(probe_settings_tamper PRIVATE board_ub flag_writer settings_writer_tamper stock_pages_ro)
target_compile_definitions(probe_settings_tamper PRIVATE APP_SETTINGS_STORE)
target_link_options(probe_settings_tamper PRIVATE -T${UB_APP_LINKER_SCRIPT})
set_target_properties(probe_settings_tamper PROPERTIES SUFFIX ".elf")
add_custom_command(TARGET probe_settings_tamper POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:probe_settings_tamper> $<TARGET_FILE_DIR:probe_settings_tamper>/probe_settings_tamper.raw.bin
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
          --nm ${CMAKE_NM} --elf $<TARGET_FILE:probe_settings_tamper> --flag-writer --require-flag-writer
          --require-settings-writer --bin $<TARGET_FILE_DIR:probe_settings_tamper>/probe_settings_tamper.raw.bin
  VERBATIM)
add_executable(probe_settingsaddr EXCLUDE_FROM_ALL ${REBUILD_ROOT}/tests/probes/settingsaddr.c)
target_link_libraries(probe_settingsaddr PRIVATE board)
firmware_image(probe_settingsaddr probe_artist_88x_settingsaddr)
set(SETTINGS_PROBE_NAMES settings_tamper settings_tamper_key settingsaddr)
set(SETTINGS_PROBE_REASONS
    "SETTINGS WRITER window 0x08006300-0x080064ff does not match the reviewed bytes"
    "FORBIDDEN CONSTANT in image: 0x45670123 \\(flash unlock key 1\\)"
    "FORBIDDEN CONSTANT (in image|built by movw/movt): 0x0803c800 \\(rebuild settings sector\\)")
foreach(name reason IN ZIP_LISTS SETTINGS_PROBE_NAMES SETTINGS_PROBE_REASONS)
  string(REGEX REPLACE "_key$" "" _target ${name})
  add_test(NAME guard.${name}_fails
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target probe_${_target})
  set_tests_properties(guard.${name}_fails PROPERTIES WILL_FAIL TRUE RESOURCE_LOCK device_build_tree)
  add_test(NAME guard.${name}_reason
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target probe_${_target})
  set_tests_properties(guard.${name}_reason PROPERTIES
    PASS_REGULAR_EXPRESSION "${reason}" RESOURCE_LOCK device_build_tree)
endforeach()
# The stock-settings writer's rules (M6-PLAN D-M6-1; SAFETY 19b, 2026-12-21):
# ub_app with a tampered writer (the record moved onto the update flag's
# page), and ub_app's layout with the real, pinned writer plus ordinary code
# that names a stock settings page. Each must fail to build, for the stated
# reason.
add_library(stock_settings_writer_tamper STATIC EXCLUDE_FROM_ALL ${REBUILD_ROOT}/drivers/stock_settings_store.c)
target_link_libraries(stock_settings_writer_tamper PUBLIC device_options)
target_compile_definitions(stock_settings_writer_tamper PRIVATE STOCK_SETTINGS_PROBE_TAMPER)
target_compile_options(stock_settings_writer_tamper PRIVATE ${STOCK_WRITER_FLAGS})
add_executable(probe_stock_tamper EXCLUDE_FROM_ALL
    ${REBUILD_ROOT}/app/main.c ${REBUILD_ROOT}/app/app_header.c ${REBUILD_ROOT}/app/boot_request.c)
target_link_libraries(probe_stock_tamper PRIVATE board_ub_store flag_writer settings_writer
    stock_settings_writer_tamper)
target_compile_definitions(probe_stock_tamper PRIVATE APP_SETTINGS_STORE)
target_link_options(probe_stock_tamper PRIVATE -T${UB_APP_LINKER_SCRIPT})
set_target_properties(probe_stock_tamper PROPERTIES SUFFIX ".elf")
add_custom_command(TARGET probe_stock_tamper POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:probe_stock_tamper> $<TARGET_FILE_DIR:probe_stock_tamper>/probe_stock_tamper.raw.bin
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
          --nm ${CMAKE_NM} --elf $<TARGET_FILE:probe_stock_tamper> --flag-writer --require-flag-writer
          --require-settings-writer --require-stock-settings-writer
          --bin $<TARGET_FILE_DIR:probe_stock_tamper>/probe_stock_tamper.raw.bin
  VERBATIM)
add_executable(probe_stockpage EXCLUDE_FROM_ALL ${REBUILD_ROOT}/tests/probes/stockpage.c)
target_link_libraries(probe_stockpage PRIVATE board_ub stock_settings_writer)
target_link_options(probe_stockpage PRIVATE -T${UB_APP_LINKER_SCRIPT})
set_target_properties(probe_stockpage PROPERTIES SUFFIX ".elf")
add_custom_command(TARGET probe_stockpage POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:probe_stockpage> $<TARGET_FILE_DIR:probe_stockpage>/probe_stockpage.raw.bin
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
          --nm ${CMAKE_NM} --elf $<TARGET_FILE:probe_stockpage> --flag-writer
          --bin $<TARGET_FILE_DIR:probe_stockpage>/probe_stockpage.raw.bin
  VERBATIM)
set(STOCK_PROBE_NAMES stock_tamper stock_tamper_key stock_tamper_flag stockpage)
set(STOCK_PROBE_REASONS
    "STOCK SETTINGS WRITER window 0x08006500-0x080067ff does not match the reviewed bytes"
    "FORBIDDEN CONSTANT in image: 0x45670123 \\(flash unlock key 1\\)"
    "FORBIDDEN CONSTANT (in image|built by movw/movt): 0x0803e800 \\(update flag page\\)"
    "FORBIDDEN CONSTANT (in image|built by movw/movt): 0x0803f000 \\(stock settings page\\)")
foreach(name reason IN ZIP_LISTS STOCK_PROBE_NAMES STOCK_PROBE_REASONS)
  string(REGEX REPLACE "_(key|flag)$" "" _target ${name})
  add_test(NAME guard.${name}_fails
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target probe_${_target})
  set_tests_properties(guard.${name}_fails PROPERTIES WILL_FAIL TRUE RESOURCE_LOCK device_build_tree)
  add_test(NAME guard.${name}_reason
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target probe_${_target})
  set_tests_properties(guard.${name}_reason PROPERTIES
    PASS_REGULAR_EXPRESSION "${reason}" RESOURCE_LOCK device_build_tree)
endforeach()
# The real ub_app passes with all three writers pinned, and the packed file
# passes the pre-flash gate (as usbflash runs it).
add_test(NAME guard.ub_app_settings_clean
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
          --nm ${CMAKE_NM} --elf $<TARGET_FILE:ub_app> --flag-writer --require-flag-writer
          --require-settings-writer --require-stock-settings-writer
          --bin $<TARGET_FILE_DIR:ub_app>/ub_app.raw.bin --require-usb)
add_test(NAME guard.ub_firmware_flash_guard
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard.py $<TARGET_FILE_DIR:ub_app>/ub_firmware.bin)
set_tests_properties(guard.ub_firmware_flash_guard PROPERTIES
  PASS_REGULAR_EXPRESSION
  "PASS \\(flag-writer \\(pinned\\) \\+ settings writer \\(pinned\\) \\+ stock-settings writer \\(pinned\\)")
# flash_guard's own unit tests of the stock-settings rules (on the real
# image's bytes: the pages outside the window, a changed window, an image
# without the writer that reads the pages).
add_test(NAME guard.stock_rules
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard_stock_probes.py
          $<TARGET_FILE_DIR:ub_app>/ub_app.raw.bin $<TARGET_FILE_DIR:firmware>/firmware.raw.bin)

# The real image, but TinyUSB compiled as image eb6924c3 was: strict aliasing
# allowed. Its USB event dispatch is compiled out, so --require-usb must fail.
add_library(device_options_strictalias INTERFACE)
target_compile_options(device_options_strictalias INTERFACE ${DEVICE_COMMON_FLAGS})
target_compile_definitions(device_options_strictalias INTERFACE
    $<TARGET_PROPERTY:device_options,INTERFACE_COMPILE_DEFINITIONS>)
target_include_directories(device_options_strictalias INTERFACE
    $<TARGET_PROPERTY:device_options,INTERFACE_INCLUDE_DIRECTORIES>)
target_link_options(device_options_strictalias INTERFACE
    $<TARGET_PROPERTY:device_options,INTERFACE_LINK_OPTIONS>)
get_target_property(_tusb_sources tinyusb SOURCES)
add_library(tinyusb_strictalias STATIC EXCLUDE_FROM_ALL ${_tusb_sources})
target_link_libraries(tinyusb_strictalias PUBLIC device_options_strictalias)
target_compile_options(tinyusb_strictalias PRIVATE -w)
set_target_properties(tinyusb_strictalias PROPERTIES C_EXTENSIONS ON)
add_library(board_strictalias STATIC EXCLUDE_FROM_ALL ${BOARD_SOURCES})
target_link_libraries(board_strictalias PUBLIC device_options artery tinyusb_strictalias core stock_pages_ro)
add_executable(probe_strictalias EXCLUDE_FROM_ALL ${REBUILD_ROOT}/app/main.c)
target_link_libraries(probe_strictalias PRIVATE board_strictalias flag_writer)
firmware_image(probe_strictalias probe_artist_88x_strictalias)

set(PROBE_NAMES oversize forbidden flashwrite flashkey flashkey_movw flashctrl bootptr bootsym
    flagwriter_tamper flagaddr strictalias)
set(PROBE_REASONS
    "region `FLASH' overflowed"
    "FORBIDDEN SYMBOL linked: flash_fap_enable"
    "FORBIDDEN SYMBOL linked: flash_sector_erase"
    "FORBIDDEN CONSTANT in image: 0x45670123"
    "FORBIDDEN CONSTANT built by movw/movt: 0x45670123"
    "FORBIDDEN CONSTANT (in image|built by movw/movt): 0x400220[0-9a-f][0-9a-f] \\(flash controller register\\)"
    "FORBIDDEN CONSTANT (in image|built by movw/movt): 0x080019b9 \\(points into the vendor bootloader\\)"
    "FORBIDDEN SYMBOL address: boot_flash_unlock = 0x080019b9"
    "FLAG WRITER window 0x08006200-0x080062FF does not match the reviewed bytes"
    "FORBIDDEN CONSTANT (in image|built by movw/movt): 0x0803e800 \\(update flag page\\)"
    "MISSING SYMBOL \\(USB event dispatch compiled out\\?\\): dcd_set_address")
foreach(name reason IN ZIP_LISTS PROBE_NAMES PROBE_REASONS)
  add_test(NAME guard.${name}_fails
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target probe_${name})
  set_tests_properties(guard.${name}_fails PROPERTIES WILL_FAIL TRUE RESOURCE_LOCK device_build_tree)
  add_test(NAME guard.${name}_reason
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target probe_${name})
  set_tests_properties(guard.${name}_reason PROPERTIES
    PASS_REGULAR_EXPRESSION "${reason}" RESOURCE_LOCK device_build_tree)
endforeach()

# The real image passes its guards (re-runs them on the built ELF and bin).
add_test(NAME guard.firmware_symbols_clean
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/check_symbols.py
          --nm ${CMAKE_NM} --elf $<TARGET_FILE:firmware> --flag-writer --require-flag-writer
          --bin $<TARGET_FILE_DIR:firmware>/firmware.raw.bin --require-usb)
# The packed file, as the flashing tools see it, passes the pre-flash gate.
add_test(NAME guard.firmware_packed_flash_guard
  COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard.py
          $<TARGET_FILE_DIR:firmware>/${IMAGE_NAME}.bin)
# Positive control on real compiler output: stock 1.06 saves settings, so it
# holds the unlock keys and the controller address; the gate must refuse it.
set(_stock_bin ${REBUILD_ROOT}/../firmware/vendor/Artist_88X_V1.06.bin)
if(EXISTS ${_stock_bin})
  add_test(NAME guard.flash_guard_refuses_stock
    COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/flash_guard.py ${_stock_bin})
  set_tests_properties(guard.flash_guard_refuses_stock PROPERTIES
    PASS_REGULAR_EXPRESSION "0x45670123 \\(flash unlock key 1\\).*0xcdef89ab \\(flash unlock key 2\\).*REFUSED")
endif()
