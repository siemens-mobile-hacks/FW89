# SPDX-License-Identifier: MIT
#
# lib/tags: POSIX, lib/text and lib/midi only. Used by the host tests now and by the firmware build (T2.2)
# later.
add_library(fw89_tags STATIC
	src/id3.c
	src/midi.c
	src/mp4.c
	src/mpeg.c
	src/tags.c
	src/vorbis.c
	src/wav.c
)
target_include_directories(fw89_tags PUBLIC include)
set_target_properties(fw89_tags PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_tags PRIVATE _POSIX_C_SOURCE=200809L)
target_link_libraries(fw89_tags PUBLIC fw89_text PRIVATE fw89_midi)
