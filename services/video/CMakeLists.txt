# SPDX-License-Identifier: MIT
#
# services/video: the video player's engine (video/video.h, doc/video.md) on FFmpeg
# (third_party/ffmpeg). ARM code at -O2: the scaler runs for every pixel shown.
add_library(fw89_video_names STATIC src/names.c)
target_include_directories(fw89_video_names PUBLIC include)
target_compile_definitions(fw89_video_names PRIVATE _POSIX_C_SOURCE=200809L)
add_library(fw89_video STATIC
	src/engine.c
	src/ff.c
	src/memest.c
	src/pcm.c
	src/profile.c
	src/scale.c
)
target_include_directories(fw89_video PUBLIC include PRIVATE src)
target_link_libraries(fw89_video PUBLIC fw89_bus fw89_video_names PRIVATE fw89_ffmpeg fw89_audiod fw89_tags)
# FW89_VIDEO_FFMPEG_PACKAGE: FFmpeg left out of the image, the engine calls the "ffmpeg" library
# package (D111, src/ff.c; tools/sdk/ffmpeg_package.py builds it). Its headers are still used.
if(FW89_VIDEO_FFMPEG_PACKAGE)
	target_compile_definitions(fw89_video PRIVATE FW89_VIDEO_FFMPEG_BUILTIN=0)
endif()
set_target_properties(fw89_video PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
	C_EXTENSIONS OFF)
target_compile_definitions(fw89_video PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(fw89_video PRIVATE -O2)
# Vorbis through Tremor, the integer decoder audiod's music uses, and Opus through libopus's
# fixed-point decoder (pcm.c): FFmpeg's own are floating point, 7 to 15 times slower here.
target_link_libraries(fw89_video PRIVATE fw89_codec_opus)
target_compile_definitions(fw89_video PRIVATE FW89_VIDEO_OPUS=1)
if(FW89_DEC_LIBRARY)
	target_compile_definitions(fw89_video PRIVATE FW89_VIDEO_VORBIS_PACKAGE=1)
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" OR CMAKE_SYSTEM_NAME STREQUAL "Generic")
	target_compile_options(fw89_video PRIVATE -marm)
endif()
# The scaler's ARMv5TE row loops (test/arm/video/test_vscale.c): the firmware only.
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
	# Unroll the native 4x4 RGB555 updates, including a quarter turn.
	set_source_files_properties(src/scale.c PROPERTIES COMPILE_OPTIONS -O3)
	target_sources(fw89_video PRIVATE src/scale_armv5te.S)
	target_compile_definitions(fw89_video PRIVATE FW89_VSCALE_ARM=1)
endif()
# The CPU governor's request while playing (platform/cpu.h): the firmware only.
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
	target_link_libraries(fw89_video PRIVATE fw89_platform)
	target_compile_definitions(fw89_video PRIVATE FW89_VIDEO_CPU=1)
endif()

# The image's side of an engine in the video package (FW89_VIDEO_ENGINE_PACKAGE, D131).
add_library(fw89_video_shim STATIC src/shim.c)
target_include_directories(fw89_video_shim PUBLIC include)
target_link_libraries(fw89_video_shim PUBLIC fw89_video_names)
target_compile_definitions(fw89_video_shim PRIVATE _POSIX_C_SOURCE=200809L)
