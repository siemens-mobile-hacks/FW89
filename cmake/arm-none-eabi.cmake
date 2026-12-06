# SPDX-License-Identifier: MIT
#
# CMake toolchain for FW89's firmware userland (the top-level CMakeLists.txt): arm-none-eabi-gcc
# for the ARM926EJ-S, Thumb by default. tools/fw89.py passes it as CMAKE_TOOLCHAIN_FILE.
# Headers come only from the NuttX export and GCC's own include directory (-nostdinc, set in
# CMakeLists.txt), never from newlib (doc/spikes/S0.1-nuttx.md, export caveat 4).

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_CXX_COMPILER arm-none-eabi-g++)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)
set(CMAKE_AR arm-none-eabi-ar)
set(CMAKE_RANLIB arm-none-eabi-ranlib)
set(CMAKE_OBJCOPY arm-none-eabi-objcopy)
set(CMAKE_SIZE arm-none-eabi-size)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

# Thumb unless a target is listed in FW89_ARM_CODE (CMakeLists.txt), which adds -marm.
set(CMAKE_C_FLAGS_INIT "-mcpu=arm926ej-s -mfloat-abi=soft -mthumb -ffunction-sections -fdata-sections -fno-common")
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_C_FLAGS_INIT}")
set(CMAKE_ASM_FLAGS_INIT "-mcpu=arm926ej-s -mfloat-abi=soft")
