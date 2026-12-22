cmake_minimum_required(VERSION 3.25)

# Two builds from one tree, chosen by preset (CMakePresets.json):
#   device  cross-compiled image for the AT32F403ARCT7 (toolchain file)
#   host    core/ and its unit tests, built with the PC compiler
project(artist88x_rebuild C ASM)

enable_testing()
find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)

set(REBUILD_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
set(ARTERY_LIB ${REBUILD_ROOT}/third_party/at32f403a_407/libraries)

# Tool self-tests (no compiler needed): pack step refuses bad images.
add_test(NAME tools.pack_selftest
         COMMAND ${Python3_EXECUTABLE} -I ${REBUILD_ROOT}/tools/tests/test_pack.py)

if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
  include(cmake/device.cmake)
else()
  include(cmake/host.cmake)
endif()
