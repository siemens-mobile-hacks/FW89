# SPDX-License-Identifier: MIT
#
# lib/srt (doc/hw/srt.md): the tokenizer of the stock's SRT tone streams. POSIX only, no I/O; for
# the host tests until FW89 has a player.
add_library(fw89_srt STATIC
	src/srt.c
)
target_include_directories(fw89_srt PUBLIC include)
set_target_properties(fw89_srt PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
