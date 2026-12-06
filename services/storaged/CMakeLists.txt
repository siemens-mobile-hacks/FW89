# SPDX-License-Identifier: MIT
#
# services/storaged: mounts the memory card at /card (storaged/storaged.h). Firmware build only:
# it calls platform/sd, which the chip's NuttX library provides.
add_library(fw89_storaged STATIC src/storaged.c)
target_include_directories(fw89_storaged PUBLIC include)
target_link_libraries(fw89_storaged PUBLIC fw89_bus fw89_platform)
target_compile_definitions(fw89_storaged PRIVATE _POSIX_C_SOURCE=200809L)
