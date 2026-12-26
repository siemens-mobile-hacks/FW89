# SPDX-License-Identifier: MIT
#
# FFmpeg's libavformat, libavcodec and libavutil as tools/video/vendor_ffmpeg.py vendored them
# (D77, doc/video.md): the phone's configuration (gen-arm, ARM code with ARMv5TE assembly) in the
# firmware, the host's (gen-host, plain C) in the host tests. FFmpeg is LGPL-2.1-or-later.
# Not thread-safe as configured (no threads, dummy atomics): one thread at a time uses it
# (services/video's engine thread).
include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")

if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
	set(_ff_gen gen-arm)
	set(_ff_sources ${FFMPEG_SOURCES_ARM} nuttx_math.c option_enums.c)
else()
	set(_ff_gen gen-host)
	set(_ff_sources ${FFMPEG_SOURCES_HOST})
endif()

add_library(fw89_ffmpeg STATIC ${_ff_sources})
target_include_directories(fw89_ffmpeg SYSTEM
	PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src" "${CMAKE_CURRENT_LIST_DIR}/${_ff_gen}"
	PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src/compat/atomics/dummy")
target_compile_definitions(fw89_ffmpeg PRIVATE HAVE_AV_CONFIG_H _ISOC11_SOURCE
	_FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE _XOPEN_SOURCE=600 FW89_LAVC_8BIT=1 FW89_LAVC_NOLOG=1
	FW89_LAVF_LOCAL_IO=1 FW89_LAVU_TX_SMALL=1 FW89_LAVF_SMALL=1)
set_target_properties(fw89_ffmpeg PROPERTIES C_STANDARD 17 C_EXTENSIONS ON)
# FFmpeg's own warning set is long; its code is not held to FW89's.
target_compile_options(fw89_ffmpeg PRIVATE -w -Wno-error=incompatible-pointer-types -fomit-frame-pointer -fno-math-errno
	-fno-signed-zeros $<$<COMPILE_LANGUAGE:C>:-Os>)
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
	# HEVC at -O2: 20% fewer instructions per frame for about 60 KB (doc/video.md, Sizes).
	set(_ff_o2 ${_ff_sources})
	list(FILTER _ff_o2 INCLUDE REGEX "libavcodec/hevc/")
	# VP8 macroblock decoding dominates QVGA WebM (doc/video.md, Speed).
	# MPEG-4 block decode uses 12% fewer ARM instructions at -O2 (doc/video.md).
	# MPEG picture reconstruction saves 0.8% on EL71 widescreen H.263.
	# H.264 entropy and quarter-pel code saves 2.5 to 3.8% across three profiles.
	set_source_files_properties(${_ff_o2} src/libavcodec/vp8.c src/libavcodec/mpeg4videodec.c
		src/libavcodec/mpegvideo_dec.c
		src/libavcodec/h264_cavlc.c src/libavcodec/h264_cabac.c src/libavcodec/h264qpel.c
		PROPERTIES COMPILE_OPTIONS -O2)
	# Specialize H.264 full-pel copies by source alignment and inline the
	# macroblock filter helpers. Keep the pixel filters in h264dsp.c at -Os.
	# Keep the paired MS Video 1 stores together and reduce spills on the ARM926.
	set_source_files_properties(src/libavcodec/msvideo1.c PROPERTIES COMPILE_OPTIONS "-O3;-fno-schedule-insns")
	set_source_files_properties(src/libavcodec/arm/h264qpel_init_arm.c
		src/libavcodec/h264_loopfilter.c src/libavcodec/ituh263dec.c
		src/libavcodec/arm/idctdsp_init_armv5te.c PROPERTIES COMPILE_OPTIONS -O3)
	target_compile_options(fw89_ffmpeg PRIVATE -marm -mcpu=arm926ej-s
		$<$<COMPILE_LANGUAGE:ASM>:-DHAVE_AV_CONFIG_H>)
endif()
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Generic")
	target_link_libraries(fw89_ffmpeg PUBLIC m)
endif()
