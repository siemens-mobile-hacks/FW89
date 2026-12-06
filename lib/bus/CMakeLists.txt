# SPDX-License-Identifier: MIT
#
# lib/bus: POSIX only (message queues, pthreads, clocks). Used by the host tests now and by the
# firmware build (T2.2) later. The consumer links the thread library (the host tests do).
add_library(fw89_bus STATIC
	src/bus.c
)
target_include_directories(fw89_bus PUBLIC include)
set_target_properties(fw89_bus PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_bus PRIVATE _POSIX_C_SOURCE=200809L)
