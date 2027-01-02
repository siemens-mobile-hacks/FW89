# SPDX-License-Identifier: MIT
#
# The video engine (services/video) and FFmpeg's host configuration (third_party/ffmpeg,
# gen-host) with ASan; FW89's code with UBSan too (FFmpeg's fixed-point code shifts negative
# values, as GCC defines). test_video.py makes its clips with the system's ffmpeg and checks
# the engine against it. Needs audiod's host targets (../audio).
enable_language(C CXX)

set(FW89_VIDEO_WARNINGS -Wall -Wextra -Wshadow -Werror)
set(FW89_ASAN -fsanitize=address -fno-omit-frame-pointer)
set(FW89_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

add_subdirectory("${FW89_ROOT}/third_party/ffmpeg" "${CMAKE_CURRENT_BINARY_DIR}/ffmpeg")
target_compile_options(fw89_ffmpeg PRIVATE -g ${FW89_ASAN})
add_subdirectory("${FW89_ROOT}/services/video" "${CMAKE_CURRENT_BINARY_DIR}/video")
target_compile_options(fw89_video PRIVATE -g ${FW89_SANITIZE} ${FW89_VIDEO_WARNINGS})
target_compile_definitions(fw89_video PRIVATE FW89_VIDEO_TEST_TIMING=1 FW89_VIDEO_VORBIS_PACKAGE=1)

add_executable(vidtool vidtool.c "${FW89_ROOT}/test/host/audio/fakeout.c"
	"${FW89_ROOT}/test/host/audio/flacmodel.c")
set_target_properties(vidtool PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
	LINKER_LANGUAGE CXX)
target_compile_definitions(vidtool PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(vidtool PRIVATE -g -O1 ${FW89_VIDEO_WARNINGS} ${FW89_SANITIZE})
# mem counts the decoder's allocations by wrapping its calls.
target_link_options(vidtool PRIVATE ${FW89_SANITIZE}
	-Wl,--wrap=avcodec_send_packet,--wrap=avcodec_receive_frame,--wrap=avcodec_open2
	-Wl,--wrap=avcodec_alloc_context3,--wrap=avcodec_parameters_to_context
	-Wl,--wrap=avcodec_flush_buffers -Wl,--wrap=av_read_frame -Wl,--wrap=fsync)
target_include_directories(vidtool PRIVATE "${FW89_ROOT}/test/host/audio"
	"${FW89_ROOT}/services/audiod/src" "${FW89_ROOT}/services/video/src")
target_link_libraries(vidtool PRIVATE fw89_video fw89_ffmpeg fw89_audiod fw89_bus m ${CMAKE_DL_LIBS})

# FFmpeg as the phone's two packages (third_party/ffmpeg/package): libraries that vidtool opens with
# FW89_FFMPEG_LIB and FW89_FFMPEG_EXTRA_LIB. ffextra_old was made for other sources than ffmain.
set(_ff "${FW89_ROOT}/third_party/ffmpeg")
include("${_ff}/sources.cmake")
set_target_properties(fw89_ffmpeg PROPERTIES POSITION_INDEPENDENT_CODE ON)
# libavutil/attributes_internal.h then hides no name from the other library.
target_compile_options(fw89_ffmpeg PRIVATE -U__ELF__)
set(_objects "$<TARGET_OBJECTS:fw89_ffmpeg>")
list(TRANSFORM FFMPEG_EXTRA_SOURCES_HOST REPLACE "\\." "[.]" OUTPUT_VARIABLE _extra)
list(JOIN _extra "|" _extra)
set(_shared "src/libavcodec/aom_film_grain[.]c")
set(_lists "src/libavcodec/(allcodecs|parsers)[.]c")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ffbuild.c"
	"#include \"ffmpeg_build.h\"\nconst char FW89_FFMPEG_BUILD[] = \"\";\n")
add_library(ffmain MODULE "${CMAKE_CURRENT_BINARY_DIR}/ffbuild.c" "${_ff}/src/libavcodec/allcodecs.c"
	"${_ff}/src/libavcodec/parsers.c"
	"$<FILTER:${_objects},EXCLUDE,${_extra}|${_lists}>"
	"$<FILTER:${_objects},INCLUDE,${_shared}>")
foreach(_lib ffextra ffextra_old)
	add_library(${_lib} MODULE "${_ff}/package/extra.c" "$<FILTER:${_objects},INCLUDE,${_extra}>")
endforeach()
target_compile_definitions(ffextra_old PRIVATE FW89_FFMPEG_BUILD=fw89_ffmpeg_build_other)
foreach(_lib ffmain ffextra ffextra_old)
	add_dependencies(${_lib} fw89_ffmpeg_build)
	set_target_properties(${_lib} PROPERTIES C_STANDARD 17 C_EXTENSIONS ON PREFIX "")
	target_include_directories(${_lib} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/ffmpeg"
		$<TARGET_PROPERTY:fw89_ffmpeg,INCLUDE_DIRECTORIES>)
	target_compile_definitions(${_lib} PRIVATE $<TARGET_PROPERTY:fw89_ffmpeg,COMPILE_DEFINITIONS>
		FW89_LAVC_SPLIT=1)
	target_compile_options(${_lib} PRIVATE -g -w ${FW89_ASAN})
	target_link_options(${_lib} PRIVATE ${FW89_ASAN} -Wl,-Bsymbolic)
	target_link_libraries(${_lib} PRIVATE m)
endforeach()

set(FW89_VIDEO_ENV
	"VIDTOOL=$<TARGET_FILE:vidtool>"
	"FFMAIN=$<TARGET_FILE:ffmain>"
	"FFEXTRA=$<TARGET_FILE:ffextra>"
	"FFEXTRA_OLD=$<TARGET_FILE:ffextra_old>"
	"FW89_VIDEO_WORK=${CMAKE_BINARY_DIR}/video-work"
	"FW89_ROOT=${FW89_ROOT}"
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99"
	"UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
if(TARGET amrtool)
	list(APPEND FW89_VIDEO_ENV "AMRTOOL=$<TARGET_FILE:amrtool>")
endif()

# The VUY packing and the DIF matrix's model against the CPU's conversion (prototype "yuv").
add_executable(test_vuy test_vuy.c "${FW89_ROOT}/services/video/src/scale.c")
set_target_properties(test_vuy PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_options(test_vuy PRIVATE -g -O2 ${FW89_VIDEO_WARNINGS} ${FW89_SANITIZE})
target_link_options(test_vuy PRIVATE ${FW89_SANITIZE})
target_include_directories(test_vuy PRIVATE "${FW89_ROOT}/services/video/src")
add_test(NAME video.vuy COMMAND test_vuy)

# One ctest test per test method, so that ctest runs them at the same time (longest first, by
# its recorded costs), each with clips of its own.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/test_video.py")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/test_video.py" _video_tests REGEX "^    def test_")
# These play in real time. Host scheduling stalls add to the injected decode and presentation delays and
# can cause extra frame skips or audio underruns, so they run alone and may try again.
set(_real_time test_h264_pacing test_sound_format_changes test_times_start_again test_sync_each_sound
	test_late_h263_stays_in_motion test_h263_pcm_due_key test_h263_due_key)
foreach(_line ${_video_tests})
	string(REGEX REPLACE "^    def (test_[a-z0-9_]+).*" "\\1" _t "${_line}")
	set(_run "${FW89_PYTHON}" -B -m unittest -v test_video.Engine.${_t})
	set(_serial FALSE)
	if(_t IN_LIST _real_time)
		set(_run sh -c "\"$@\" || \"$@\" || \"$@\"" sh ${_run})
		set(_serial TRUE)
	endif()
	add_test(NAME video.engine.${_t} COMMAND ${_run} WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
	set(_env ${FW89_VIDEO_ENV})
	list(FILTER _env EXCLUDE REGEX "^FW89_VIDEO_WORK=")
	list(APPEND _env "FW89_VIDEO_WORK=${CMAKE_BINARY_DIR}/video-work/${_t}")
	set_tests_properties(video.engine.${_t} PROPERTIES ENVIRONMENT "${_env}" TIMEOUT 1200
		RUN_SERIAL ${_serial})
endforeach()

add_test(NAME video.memory
	COMMAND "${FW89_PYTHON}" -B -m unittest -v test_memory
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(video.memory PROPERTIES ENVIRONMENT "${FW89_VIDEO_ENV}" TIMEOUT 1200)

# Compile the production ARM routine and its dispatch, independent of gen-host.
find_program(FW89_ARM_GCC arm-none-eabi-gcc)
find_program(FW89_QEMU_ARM qemu-arm)
if(FW89_ARM_GCC AND FW89_QEMU_ARM)
	set(_ff "${FW89_ROOT}/third_party/ffmpeg")
	set(_blocks "${CMAKE_CURRENT_BINARY_DIR}/test_blocks.elf")
	set(_sources "${FW89_ROOT}/test/arm/video/test_blocks.c"
		"${_ff}/src/libavcodec/blockdsp.c" "${_ff}/src/libavcodec/arm/blockdsp_init_arm.c")
	add_custom_command(OUTPUT "${_blocks}"
		COMMAND "${FW89_ARM_GCC}" -mcpu=arm926ej-s -marm -Os -std=gnu17 --specs=rdimon.specs
			-Wl,-Ttext-segment=0x100000 "-I${_ff}/src" "-I${_ff}/gen-arm"
			-DHAVE_AV_CONFIG_H -DFW89_LAVC_8BIT=1 ${_sources} -o "${_blocks}"
		DEPENDS ${_sources} "${_ff}/gen-arm/config.h" "${_ff}/src/libavcodec/blockdsp.h"
		VERBATIM)
	add_custom_target(video_arm_blocks ALL DEPENDS "${_blocks}")
	add_test(NAME video.arm_blocks COMMAND "${FW89_QEMU_ARM}" -cpu arm926 "${_blocks}")

	set(_h264 "${CMAKE_CURRENT_BINARY_DIR}/test_h264.elf")
	set(_sources "${FW89_ROOT}/test/arm/video/test_h264.c"
		"${_ff}/src/libavcodec/h264idct.c" "${_ff}/src/libavcodec/arm/h264qpel_init_arm.c")
	add_custom_command(OUTPUT "${_h264}"
		COMMAND "${FW89_ARM_GCC}" -mcpu=arm926ej-s -marm -O3 -std=gnu17 --specs=rdimon.specs
			-Wl,-Ttext-segment=0x100000 "-I${_ff}/src" "-I${_ff}/gen-arm"
			"-I${_ff}/src/compat/atomics/dummy"
			-DHAVE_AV_CONFIG_H -DFW89_LAVC_8BIT=1 ${_sources} -o "${_h264}"
		DEPENDS ${_sources} "${_ff}/gen-arm/config.h" "${_ff}/src/libavcodec/h264idct_template.c"
			"${_ff}/src/libavcodec/h264qpel.h" "${_ff}/src/libavcodec/h264idct.h"
		VERBATIM)
	add_custom_target(video_arm_h264 ALL DEPENDS "${_h264}")
	add_test(NAME video.arm_h264 COMMAND "${FW89_QEMU_ARM}" -cpu arm926 "${_h264}")

	set(_xvid "${CMAKE_CURRENT_BINARY_DIR}/test_xvid_idct.elf")
	set(_sources "${FW89_ROOT}/test/arm/video/test_xvid_idct.c"
		"${_ff}/src/libavcodec/xvididct.c" "${_ff}/src/libavcodec/arm/xvididct_armv5te.S")
	add_custom_command(OUTPUT "${_xvid}"
		COMMAND "${FW89_ARM_GCC}" -mcpu=arm926ej-s -marm -Os -std=gnu17 --specs=rdimon.specs
			-Wl,-Ttext-segment=0x100000 "-I${_ff}/src" "-I${_ff}/gen-arm"
			-DHAVE_AV_CONFIG_H -DFW89_LAVC_8BIT=1 ${_sources} -o "${_xvid}"
		DEPENDS ${_sources} "${_ff}/gen-arm/config.h" "${_ff}/src/libavcodec/xvididct.h"
		VERBATIM)
	add_custom_target(video_arm_xvid_idct ALL DEPENDS "${_xvid}")
	add_test(NAME video.arm_xvid_idct COMMAND "${FW89_QEMU_ARM}" -cpu arm926 "${_xvid}")

	set(_simple "${CMAKE_CURRENT_BINARY_DIR}/test_simple_idct.elf")
	set(_sources "${FW89_ROOT}/test/arm/video/test_simple_idct.c"
		"${_ff}/src/libavcodec/arm/idctdsp_init_armv5te.c"
		"${_ff}/src/libavcodec/arm/simple_idct_armv5te.S")
	add_custom_command(OUTPUT "${_simple}"
		COMMAND "${FW89_ARM_GCC}" -mcpu=arm926ej-s -marm -O3 -std=gnu17 --specs=rdimon.specs
			-Wl,-Ttext-segment=0x100000 "-I${_ff}/src" "-I${_ff}/gen-arm"
			-DHAVE_AV_CONFIG_H -DFW89_LAVC_8BIT=1 ${_sources} -o "${_simple}"
		DEPENDS ${_sources} "${_ff}/gen-arm/config.h" "${_ff}/src/libavcodec/arm/idct.h"
			"${_ff}/src/libavcodec/arm/idctdsp_arm.h" "${_ff}/src/libavcodec/idctdsp.h"
		VERBATIM)
	add_custom_target(video_arm_simple_idct ALL DEPENDS "${_simple}")
	add_test(NAME video.arm_simple_idct COMMAND "${FW89_QEMU_ARM}" -cpu arm926 "${_simple}")

	set(_hpel "${CMAKE_CURRENT_BINARY_DIR}/test_hpel_avg.elf")
	set(_sources "${FW89_ROOT}/test/arm/video/test_hpel_avg.c"
		"${_ff}/src/libavcodec/hpeldsp.c" "${_ff}/src/libavcodec/arm/hpeldsp_init_arm.c"
		"${_ff}/src/libavcodec/arm/hpeldsp_arm.S" "${_ff}/src/libavcodec/arm/hpeldsp_armv5te.S")
	add_custom_command(OUTPUT "${_hpel}"
		COMMAND "${FW89_ARM_GCC}" -mcpu=arm926ej-s -marm -Os -std=gnu17 --specs=rdimon.specs
			-Wl,-Ttext-segment=0x100000 "-I${_ff}/src" "-I${_ff}/gen-arm"
			-DHAVE_AV_CONFIG_H -DFW89_LAVC_8BIT=1 ${_sources} -o "${_hpel}"
		DEPENDS ${_sources} "${_ff}/gen-arm/config.h" "${_ff}/src/libavcodec/hpeldsp.h"
		VERBATIM)
	add_custom_target(video_arm_hpel_avg ALL DEPENDS "${_hpel}")
	add_test(NAME video.arm_hpel_avg COMMAND "${FW89_QEMU_ARM}" -cpu arm926 "${_hpel}")

	set(_vscale "${CMAKE_CURRENT_BINARY_DIR}/test_vscale.elf")
	set(_video "${FW89_ROOT}/services/video/src")
	set(_sources "${FW89_ROOT}/test/arm/video/test_vscale.c" "${_video}/scale.c"
		"${_video}/scale_armv5te.S")
	add_custom_command(OUTPUT "${_vscale}"
		COMMAND "${FW89_ARM_GCC}" -mcpu=arm926ej-s -marm -O3 -std=gnu17 --specs=rdimon.specs
			-Wl,-Ttext-segment=0x100000 "-I${_video}" -DFW89_VSCALE_ARM=1 ${_sources}
			-o "${_vscale}"
		DEPENDS ${_sources} "${_video}/scale.h"
		VERBATIM)
	add_custom_target(video_arm_vscale ALL DEPENDS "${_vscale}")
	add_test(NAME video.arm_vscale COMMAND "${FW89_QEMU_ARM}" -cpu arm926 "${_vscale}")
endif()

add_executable(test_video_shim test_shim.c "${FW89_ROOT}/services/video/src/shim.c")
set_target_properties(test_video_shim PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_video_shim PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(test_video_shim PRIVATE -g -O1 ${FW89_VIDEO_WARNINGS} ${FW89_SANITIZE})
target_link_options(test_video_shim PRIVATE ${FW89_SANITIZE})
target_include_directories(test_video_shim PRIVATE "${FW89_ROOT}/services/video/include")
target_link_libraries(test_video_shim PRIVATE fw89_bus pthread)
add_test(NAME video.shim COMMAND test_video_shim)
