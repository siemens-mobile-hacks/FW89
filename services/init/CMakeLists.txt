# SPDX-License-Identifier: MIT
#
# services/init: fw89_main, the init task. Firmware build only. An object library, so the image
# links fw89_main even though only NuttX's libraries refer to it.
#
# Debug builds read commands from the console (src/debug_cmd.c); the display test calls the
# display and DSP platform APIs (platform/include), which the chip's NuttX library provides.
add_library(fw89_init OBJECT
	src/fw89_main.c
	src/debug_cmd.c
	src/display_test.c
	src/key_log.c
	src/data_test.c
	src/dsp_cmd.c
)
target_link_libraries(fw89_init PUBLIC fw89_bus fw89_platform)
target_compile_definitions(fw89_init PRIVATE _POSIX_C_SOURCE=200809L FW89_BOARD_NAME="${FW89_BOARD}")
if(FW89_TELEPHONY)
	target_link_libraries(fw89_init PUBLIC fw89_telephony)
	target_compile_definitions(fw89_init PRIVATE FW89_TELEPHONY=1)
endif()
