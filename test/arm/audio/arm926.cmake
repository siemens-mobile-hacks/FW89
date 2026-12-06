# SPDX-License-Identifier: MIT
#
# Bare-metal ARM926EJ-S (ARMv5TE, ARM mode) with newlib, for the decoder bench (T5.1). The
# firmware's own toolchain file comes with T2.2.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_CXX_COMPILER arm-none-eabi-g++)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_FLAGS_INIT "-mcpu=arm926ej-s -marm")
set(CMAKE_CXX_FLAGS_INIT "-mcpu=arm926ej-s -marm")
set(CMAKE_ASM_FLAGS_INIT "-mcpu=arm926ej-s -marm")
