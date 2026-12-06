# SPDX-License-Identifier: MIT
#
# lib/text: POSIX only. Used by the host tests now and by the firmware build (T2.2) later.
add_library(fw89_text STATIC
	src/collate.c
	src/conv.c
	src/utf8.c
)
target_include_directories(fw89_text PUBLIC include)
set_target_properties(fw89_text PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_text PRIVATE _POSIX_C_SOURCE=200809L)
