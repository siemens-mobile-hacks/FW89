# SPDX-License-Identifier: MIT
#
# lib/settings: POSIX, lib/bus, lib/safefile and lib/text only. Used by the host tests now and by the firmware
# build (T2.2) later.
add_library(fw89_settings STATIC
	src/settings.c
)
target_include_directories(fw89_settings PUBLIC include)
target_link_libraries(fw89_settings PUBLIC fw89_bus PRIVATE fw89_safefile fw89_text)
set_target_properties(fw89_settings PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_settings PRIVATE _POSIX_C_SOURCE=200809L)
