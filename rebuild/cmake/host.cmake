# Host build: core/ (pure C, no hardware headers) and its unit tests.
#
# Tests use the small assertion header tests/host/check.h, registered with
# CTest, so no third-party test framework is needed.

add_library(host_options INTERFACE)
target_compile_options(host_options INTERFACE -std=c11 -O1 -g -Wall -Wextra -Werror)
target_include_directories(host_options INTERFACE ${REBUILD_ROOT}/tests/host)

# Generated stock tables (FIRMWARE-PLAN 12).
file(GLOB STOCK_TABLE_SOURCES CONFIGURE_DEPENDS ${REBUILD_ROOT}/core/tables/stock_*.c)
add_library(stock_tables STATIC ${STOCK_TABLE_SOURCES})
target_include_directories(stock_tables PUBLIC ${REBUILD_ROOT}/core/tables)
target_link_libraries(stock_tables PRIVATE host_options)

# core/: pure C, the same sources the device build uses.
add_library(core STATIC ${REBUILD_ROOT}/core/config.c ${REBUILD_ROOT}/core/usb_strings.c
    ${REBUILD_ROOT}/core/keyboard.c ${REBUILD_ROOT}/core/keybed.c ${REBUILD_ROOT}/core/panel.c
    ${REBUILD_ROOT}/core/display.c ${REBUILD_ROOT}/core/encoder.c ${REBUILD_ROOT}/core/buttons.c
    ${REBUILD_ROOT}/core/settings.c ${REBUILD_ROOT}/core/analog.c ${REBUILD_ROOT}/core/feedback.c)
target_include_directories(core PUBLIC ${REBUILD_ROOT}/core)
target_link_libraries(core PUBLIC stock_tables PRIVATE host_options)

# One executable per test file under tests/host/test_*.c.
file(GLOB HOST_TESTS CONFIGURE_DEPENDS ${REBUILD_ROOT}/tests/host/test_*.c)
foreach(src IN LISTS HOST_TESTS)
  get_filename_component(name ${src} NAME_WE)
  add_executable(${name} ${src})
  target_link_libraries(${name} PRIVATE host_options core stock_tables)
  add_test(NAME host.${name} COMMAND ${name})
endforeach()

# Byte check of the compiled tables against the stock image (oracle 1).
# Needs the private checker and the stock image, which an exported rebuild/
# does not have: then the test reports as skipped, never as passed.
add_executable(stock_tables_dump ${REBUILD_ROOT}/tests/host/stock_tables_dump.c)
target_link_libraries(stock_tables_dump PRIVATE host_options stock_tables)

set(STOCK_TABLE_CHECKER "${REBUILD_ROOT}/../tools/stock_tables.py" CACHE FILEPATH
    "Private checker for the stock tables")
set(STOCK_IMAGE "${REBUILD_ROOT}/../firmware/vendor/Artist_88X_V1.06.bin" CACHE FILEPATH
    "Stock 1.06 image")
if(EXISTS "${STOCK_TABLE_CHECKER}" AND EXISTS "${STOCK_IMAGE}")
  add_test(NAME stock_tables.bytecheck
    COMMAND ${Python3_EXECUTABLE} -I ${STOCK_TABLE_CHECKER} check ${STOCK_IMAGE}
            $<TARGET_FILE:stock_tables_dump>)
else()
  add_test(NAME stock_tables.bytecheck
    COMMAND ${Python3_EXECUTABLE} -I -c
            "print('stock image or checker not available: skipped'); raise SystemExit(77)")
endif()
set_tests_properties(stock_tables.bytecheck PROPERTIES SKIP_RETURN_CODE 77)

# The M1 USB path on the host: TinyUSB core + MIDI class, our descriptor
# callbacks and app/service.c, against a mock controller (tests/host/usb).
set(TINYUSB ${REBUILD_ROOT}/third_party/tinyusb/src)
add_executable(test_usb_session
    ${REBUILD_ROOT}/tests/host/usb/test_usb_session.c
    ${REBUILD_ROOT}/tests/host/usb/mock_dcd.c
    ${REBUILD_ROOT}/drivers/usb_midi.c
    ${REBUILD_ROOT}/app/service.c
    ${TINYUSB}/tusb.c
    ${TINYUSB}/common/tusb_fifo.c
    ${TINYUSB}/device/usbd.c
    ${TINYUSB}/class/midi/midi_device.c)
target_include_directories(test_usb_session PRIVATE
    ${REBUILD_ROOT}/tests/host/usb ${REBUILD_ROOT}/tests/host ${REBUILD_ROOT}/drivers
    ${REBUILD_ROOT}/app ${TINYUSB})
target_link_libraries(test_usb_session PRIVATE core stock_tables)
# Same optimisation level and aliasing rule as the device build: at -O1 GCC
# does not apply strict aliasing, which hid the eb6924c3 failure (M1-LOG).
target_compile_options(test_usb_session PRIVATE -std=gnu11 -Os -fno-strict-aliasing -g)
add_test(NAME host.test_usb_session COMMAND test_usb_session)

# The loader's pure modules (research/BOOTLOADER-PLAN.md BL2): the same
# sources the device build uses, against a flash model with the chip's rules
# and power cuts (tests/host/boot/test_boot.c).
add_executable(test_boot
    ${REBUILD_ROOT}/tests/host/boot/test_boot.c
    ${REBUILD_ROOT}/boot/crc32.c
    ${REBUILD_ROOT}/boot/image.c
    ${REBUILD_ROOT}/boot/decide.c
    ${REBUILD_ROOT}/boot/install.c
    ${REBUILD_ROOT}/boot/sysex7.c
    ${REBUILD_ROOT}/boot/journal.c
    ${REBUILD_ROOT}/boot/swap.c
    ${REBUILD_ROOT}/boot/flow.c
    ${REBUILD_ROOT}/boot/proto.c)
target_include_directories(test_boot PRIVATE ${REBUILD_ROOT}/boot)
target_link_libraries(test_boot PRIVATE host_options)
add_test(NAME host.test_boot COMMAND test_boot)

# The unified bootloader's pure modules (research/UNIFIED-BOOTLOADER-DESIGN.md),
# built with BOOT_UNIFIED: its memory map and the journal's image records.
add_executable(test_unified
    ${REBUILD_ROOT}/tests/host/boot/test_unified.c
    ${REBUILD_ROOT}/boot/crc32.c
    ${REBUILD_ROOT}/boot/image.c
    ${REBUILD_ROOT}/boot/journal.c
    ${REBUILD_ROOT}/boot/swap.c
    ${REBUILD_ROOT}/boot/install.c
    ${REBUILD_ROOT}/boot/slotcheck.c
    ${REBUILD_ROOT}/boot/vproto.c
    ${REBUILD_ROOT}/boot/uflow.c
    ${REBUILD_ROOT}/boot/uinstall.c
    ${REBUILD_ROOT}/boot/proto.c
    ${REBUILD_ROOT}/boot/sysex7.c)
target_include_directories(test_unified PRIVATE ${REBUILD_ROOT}/boot)
target_compile_definitions(test_unified PRIVATE BOOT_UNIFIED)
target_link_libraries(test_unified PRIVATE host_options)
add_test(NAME host.test_unified COMMAND test_unified)
# G9: the unified bootloader's parsers fuzzed (a short run here; the long
# run with sanitizers is tests/host/boot/fuzz_wsl.sh under WSL).
add_executable(fuzz_unified
    ${REBUILD_ROOT}/tests/host/boot/fuzz_unified.c
    ${REBUILD_ROOT}/boot/crc32.c
    ${REBUILD_ROOT}/boot/image.c
    ${REBUILD_ROOT}/boot/journal.c
    ${REBUILD_ROOT}/boot/swap.c
    ${REBUILD_ROOT}/boot/install.c
    ${REBUILD_ROOT}/boot/slotcheck.c
    ${REBUILD_ROOT}/boot/vproto.c
    ${REBUILD_ROOT}/boot/uflow.c
    ${REBUILD_ROOT}/boot/uinstall.c
    ${REBUILD_ROOT}/boot/proto.c
    ${REBUILD_ROOT}/boot/sysex7.c)
target_include_directories(fuzz_unified PRIVATE ${REBUILD_ROOT}/boot)
target_compile_definitions(fuzz_unified PRIVATE BOOT_UNIFIED)
target_link_libraries(fuzz_unified PRIVATE host_options)
add_test(NAME host.fuzz_unified COMMAND fuzz_unified 1)

# Runs core/keyboard on a script (private differential check: tools/oracle/keyboard_diff.py).
add_executable(keyboard_dump ${REBUILD_ROOT}/tests/host/keyboard_dump.c)
target_link_libraries(keyboard_dump PRIVATE host_options core stock_tables)

# Driven by the private tools/oracle/keybed_diff.py (stock FUN_080109F8 in
# the emulator against core/keybed).
# Driven by the private tools/oracle/panel_diff.py (stock FUN_080107B0 and
# FUN_08009C58 in the emulator against core/panel).
add_executable(panel_dump ${REBUILD_ROOT}/tests/host/panel_dump.c)
target_link_libraries(panel_dump PRIVATE host_options core stock_tables)

# Driven by the private tools/oracle/encoder_diff.py (stock FUN_08008E7C).
add_executable(encoder_dump ${REBUILD_ROOT}/tests/host/encoder_dump.c)
target_link_libraries(encoder_dump PRIVATE host_options core stock_tables)

# Driven by the private tools/oracle/analog_diff.py (stock FUN_08015938, FUN_080135E4,
# FUN_0800A780, FUN_080132F8, FUN_08013D0C).
add_executable(analog_dump ${REBUILD_ROOT}/tests/host/analog_dump.c)
target_link_libraries(analog_dump PRIVATE host_options core stock_tables)

# Driven by the private tools/oracle/buttons_diff.py (stock FUN_08009DD8 + FUN_0800B64C).
add_executable(buttons_dump ${REBUILD_ROOT}/tests/host/buttons_dump.c)
target_link_libraries(buttons_dump PRIVATE host_options core stock_tables)

# Driven by the private tools/oracle/feedback_diff.py (stock FUN_08006960).
add_executable(feedback_dump ${REBUILD_ROOT}/tests/host/feedback_dump.c)
target_link_libraries(feedback_dump PRIVATE host_options core stock_tables)

add_executable(keybed_dump ${REBUILD_ROOT}/tests/host/keybed_dump.c)
target_link_libraries(keybed_dump PRIVATE host_options core stock_tables)
