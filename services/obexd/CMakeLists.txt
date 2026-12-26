# SPDX-License-Identifier: MIT
#
# services/obexd: the serial port's AT commands and OBEX server for PC tools (obexd/obexd.h,
# doc/obex.md). Firmware build only: it mutes the console through platform/console.h.
add_library(fw89_obexd STATIC src/obexd.c src/session.c)
target_include_directories(fw89_obexd PUBLIC include)
target_link_libraries(fw89_obexd PUBLIC fw89_obex fw89_platform)
target_compile_definitions(fw89_obexd PRIVATE _POSIX_C_SOURCE=200809L)
