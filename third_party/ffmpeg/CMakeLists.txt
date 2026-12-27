# SPDX-License-Identifier: MIT
#
# FFmpeg's libavformat, libavcodec and libavutil as tools/video/vendor_ffmpeg.py vendored them
# (D77, doc/video.md): the phone's configuration (gen-arm, ARM code with ARMv5TE assembly) in the
# firmware, the host's (gen-host, plain C) in the host tests. FFmpeg is LGPL-2.1-or-later.
# Not thread-safe as configured (no threads, dummy atomics): one thread at a time uses it
# (services/video's engine thread).
#
# In the firmware fw89_ffmpeg is the "ffmpeg" package and fw89_ffmpeg_extra the "ffmpeg-extra"
# one, whose decoders use the first (doc/video.md, "Two packages"). On the host fw89_ffmpeg has
# everything, and test/host/video splits its objects the same way.
include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")

if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
	set(_ff_gen gen-arm)
	set(_ff_sources ${FFMPEG_SOURCES_ARM} nuttx_math.c option_enums.c)
	set(_ff_extra ${FFMPEG_EXTRA_SOURCES_ARM} nuttx_math.c package/extra.c)
else()
	set(_ff_gen gen-host)
	set(_ff_sources ${FFMPEG_SOURCES_HOST} ${FFMPEG_EXTRA_SOURCES_HOST})
	list(REMOVE_DUPLICATES _ff_sources)
endif()

# ffmpeg_build.h: the build's name, which ties the two packages to each other.
file(GLOB_RECURSE _ff_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/src/*"
	"${CMAKE_CURRENT_LIST_DIR}/${_ff_gen}/*")
list(APPEND _ff_files "${CMAKE_CURRENT_LIST_DIR}/CMakeLists.txt" "${CMAKE_CURRENT_LIST_DIR}/sources.cmake"
	"${CMAKE_CURRENT_LIST_DIR}/nuttx_math.c" "${CMAKE_CURRENT_LIST_DIR}/option_enums.c")
set(_ff_build "${CMAKE_CURRENT_BINARY_DIR}/ffmpeg_build.h")
add_custom_command(OUTPUT "${_ff_build}"
	COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/video/ffmpeg_build.py" "${_ff_build}" ${_ff_files}
	DEPENDS ${_ff_files} "${FW89_ROOT}/tools/video/ffmpeg_build.py"
	COMMENT "FFmpeg build name" VERBATIM)
add_custom_target(fw89_ffmpeg_build DEPENDS "${_ff_build}")
set(FW89_FFMPEG_BUILD_H "${_ff_build}" CACHE INTERNAL "")

add_library(fw89_ffmpeg STATIC ${_ff_sources})
set(_ff_targets fw89_ffmpeg)
if(_ff_extra)
	add_library(fw89_ffmpeg_extra STATIC ${_ff_extra})
	add_dependencies(fw89_ffmpeg_extra fw89_ffmpeg_build)
	target_include_directories(fw89_ffmpeg_extra PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
	list(APPEND _ff_targets fw89_ffmpeg_extra)
endif()
foreach(_ff IN LISTS _ff_targets)
	target_include_directories(${_ff} SYSTEM
		PUBLIC "${CMAKE_CURRENT_LIST_DIR}/src" "${CMAKE_CURRENT_LIST_DIR}/${_ff_gen}"
		PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src/compat/atomics/dummy")
	target_compile_definitions(${_ff} PRIVATE HAVE_AV_CONFIG_H _ISOC11_SOURCE
		_FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE _XOPEN_SOURCE=600 FW89_LAVC_8BIT=1 FW89_LAVC_NOLOG=1
		FW89_LAVF_LOCAL_IO=1 FW89_LAVU_TX_SMALL=1 FW89_LAVF_SMALL=1)
	set_target_properties(${_ff} PROPERTIES C_STANDARD 17 C_EXTENSIONS ON)
	# FFmpeg's own warning set is long; its code is not held to FW89's.
	target_compile_options(${_ff} PRIVATE -w -Wno-error=incompatible-pointer-types -fomit-frame-pointer -fno-math-errno
		-fno-signed-zeros $<$<COMPILE_LANGUAGE:C>:-Os>)
	if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
		target_compile_definitions(${_ff} PRIVATE FW89_LAVC_SPLIT=1)
		target_compile_options(${_ff} PRIVATE -marm -mcpu=arm926ej-s
			$<$<COMPILE_LANGUAGE:ASM>:-DHAVE_AV_CONFIG_H>)
	endif()
endforeach()
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
	# HEVC at -O2: 20% fewer instructions per frame for about 60 KB (doc/video.md, Sizes).
	set(_ff_o2 ${_ff_extra})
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
endif()
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Generic")
	target_link_libraries(fw89_ffmpeg PUBLIC m)
endif()
