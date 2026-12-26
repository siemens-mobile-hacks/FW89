# SPDX-License-Identifier: MIT
#
# lib/srt (doc/hw/srt.md): the stock's SRT tone streams read and played as the stock does; no
# I/O: a driven clock and output callbacks, so it runs on the host.
add_library(fw89_srt STATIC
	src/render.c
	src/srt.c
)
target_include_directories(fw89_srt PUBLIC include)
if(NOT CMAKE_CROSSCOMPILING) # NuttX has its own; the toolchain's would replace it
	target_link_libraries(fw89_srt PUBLIC m)
endif()
set_target_properties(fw89_srt PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
