# SPDX-License-Identifier: MIT
#
# services/video: the video player's engine (video/video.h, doc/video.md) on FFmpeg
# (third_party/ffmpeg). ARM code at -O2: the scaler runs for every pixel shown.
add_library(fw89_video STATIC
	src/engine.c
	src/memest.c
	src/scale.c
)
target_include_directories(fw89_video PUBLIC include PRIVATE src)
target_link_libraries(fw89_video PUBLIC fw89_bus PRIVATE fw89_ffmpeg fw89_audiod fw89_tags)
set_target_properties(fw89_video PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
	C_EXTENSIONS OFF)
target_compile_definitions(fw89_video PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(fw89_video PRIVATE -O2)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" OR CMAKE_SYSTEM_NAME STREQUAL "Generic")
	target_compile_options(fw89_video PRIVATE -marm)
endif()
