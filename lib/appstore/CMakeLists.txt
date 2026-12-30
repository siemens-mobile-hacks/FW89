# SPDX-License-Identifier: MIT
#
# lib/appstore: the apps store, installed modules linked in place in flash (D111). POSIX only;
# test/host/tools/test_appstore.py drives it (test/arm/appstore under qemu-arm and the host).
add_library(fw89_appstore STATIC
	src/appstore.c
	src/release.c
	src/emit.c
	src/relocs.c
)
target_include_directories(fw89_appstore PUBLIC include)
target_link_libraries(fw89_appstore PUBLIC fw89_elfload)
set_target_properties(fw89_appstore PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_appstore PRIVATE _POSIX_C_SOURCE=200809L)
