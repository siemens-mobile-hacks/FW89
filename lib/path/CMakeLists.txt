# SPDX-License-Identifier: MIT
#
# lib/path: POSIX only. Used by the host tests now and by the firmware build (T2.2) later.
add_library(fw89_path STATIC
	src/path.c
)
target_include_directories(fw89_path PUBLIC include)
set_target_properties(fw89_path PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_path PRIVATE _POSIX_C_SOURCE=200809L)
