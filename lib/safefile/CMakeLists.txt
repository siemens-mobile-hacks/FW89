# SPDX-License-Identifier: MIT
#
# lib/safefile: power-cut-safe file updates and recovery (D28), and the work a switch-off waits for.
# POSIX only.
add_library(fw89_safefile STATIC
	src/safefile.c
	src/unfinished.c
)
target_include_directories(fw89_safefile PUBLIC include)
set_target_properties(fw89_safefile PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_safefile PRIVATE _POSIX_C_SOURCE=200809L)
