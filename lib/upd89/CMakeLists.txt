# SPDX-License-Identifier: MIT
#
# lib/upd89: reads and checks firmware update files (doc/updates.md). C library only.
add_library(fw89_upd89 STATIC
	src/upd89.c src/body.c
)
target_include_directories(fw89_upd89 PUBLIC include)
set_target_properties(fw89_upd89 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_upd89 PRIVATE _POSIX_C_SOURCE=200809L)
