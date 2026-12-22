# Toolchain file for the device build: Arm GNU Toolchain, one pinned release.
#
# The compiler is found through ARM_GCC_DIR (cache or environment) or PATH.
# Any release other than PINNED_ARM_GCC is refused, so that two machines
# produce the same image.

set(PINNED_ARM_GCC "(Arm GNU Toolchain 15.2.Rel1 (Build arm-15.86)) 15.2.1 20251203")

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

if(NOT ARM_GCC_DIR AND DEFINED ENV{ARM_GCC_DIR})
  set(ARM_GCC_DIR "$ENV{ARM_GCC_DIR}")
endif()
set(ARM_GCC_DIR "${ARM_GCC_DIR}" CACHE PATH "bin directory of the Arm GNU Toolchain")

if(ARM_GCC_DIR)
  set(_hint HINTS "${ARM_GCC_DIR}" NO_DEFAULT_PATH)
endif()
find_program(ARM_GCC arm-none-eabi-gcc ${_hint} REQUIRED)
get_filename_component(_bin "${ARM_GCC}" DIRECTORY)

execute_process(COMMAND "${ARM_GCC}" --version OUTPUT_VARIABLE _ver ERROR_QUIET)
string(REGEX MATCH "^[^\r\n]*" _ver "${_ver}")
string(FIND "${_ver}" " ${PINNED_ARM_GCC}" _pos)
if(_pos LESS 0)
  message(FATAL_ERROR "Unpinned Arm compiler:\n  found    '${_ver}'\n  required '... ${PINNED_ARM_GCC}'")
endif()

set(CMAKE_C_COMPILER   "${ARM_GCC}")
set(CMAKE_ASM_COMPILER "${ARM_GCC}")
set(CMAKE_OBJCOPY "${_bin}/arm-none-eabi-objcopy${CMAKE_EXECUTABLE_SUFFIX}" CACHE FILEPATH "")
set(CMAKE_NM      "${_bin}/arm-none-eabi-nm${CMAKE_EXECUTABLE_SUFFIX}" CACHE FILEPATH "")
set(CMAKE_SIZE    "${_bin}/arm-none-eabi-size${CMAKE_EXECUTABLE_SUFFIX}" CACHE FILEPATH "")
set(CMAKE_OBJDUMP "${_bin}/arm-none-eabi-objdump${CMAKE_EXECUTABLE_SUFFIX}" CACHE FILEPATH "")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
