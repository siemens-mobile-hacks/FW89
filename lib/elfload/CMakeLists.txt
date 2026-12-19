# SPDX-License-Identifier: MIT
#
# lib/elfload: the phone's linker for FW89 modules (D111). POSIX only; the host tests drive it
# (test/host/lib/test_elfload.c, test/arm/elfload under qemu-arm).
add_library(fw89_elfload STATIC
	src/elfload.c
)
target_include_directories(fw89_elfload PUBLIC include)
set_target_properties(fw89_elfload PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_elfload PRIVATE _POSIX_C_SOURCE=200809L)
