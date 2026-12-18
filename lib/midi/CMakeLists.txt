# SPDX-License-Identifier: MIT
#
# lib/midi (doc/audiod.md "MIDI"): SMF reader, tone sequences and the DSP synth's records. POSIX
# only; used by audiod, lib/tags and the host tests.
add_library(fw89_midi STATIC
	src/pcm.c
	src/player.c
	src/smf.c
	src/synth.c
	src/tone.c
)
target_include_directories(fw89_midi PUBLIC include)
set_target_properties(fw89_midi PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_midi PRIVATE _POSIX_C_SOURCE=200809L)
