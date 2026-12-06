# SPDX-License-Identifier: MIT
#
# services/init: fw89_main, the init task. Firmware build only. An object library, so the image
# links fw89_main even though only NuttX's libraries refer to it.
#
# Debug builds read commands from the console (src/debug_cmd.c); the display test calls the
# display platform API (platform/include), which the chip's NuttX library provides.
add_library(fw89_init OBJECT
	src/fw89_main.c
	src/debug_cmd.c
	src/display_test.c
	src/data_test.c
)
target_link_libraries(fw89_init PUBLIC fw89_bus)
target_include_directories(fw89_init PRIVATE "${FW89_ROOT}/platform/include")
target_compile_definitions(fw89_init PRIVATE _POSIX_C_SOURCE=200809L FW89_BOARD_NAME="${FW89_BOARD}")
