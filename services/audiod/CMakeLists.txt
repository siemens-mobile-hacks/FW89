# SPDX-License-Identifier: MIT
if(FW89_SGOLD_SHELL)
	add_library(fw89_audiod STATIC src/client.c)
	target_include_directories(fw89_audiod PUBLIC include)
	target_link_libraries(fw89_audiod PUBLIC fw89_bus)
	return()
endif()
#
# services/audiod (doc/audiod.md): the decoder registry and ARM fallback decoders, the
# player and its bus service. fw89_audiod is POSIX only and builds for the host tests
# too (FW89_AUDIOD_HOST); fw89_audiod_dsp is the phone's output through platform/dsp.h.
# FW89_AUDIOD_FLAGS (a list) is added to FW89's own audiod sources.
add_subdirectory(decoder)
add_subdirectory(encoder)

add_library(fw89_audiod STATIC
	src/cache.c
	src/call_tone.c
	src/client.c
	src/feed.c
	src/capture.c
	src/pipeline.c
	src/player.c
	src/service.c
	src/thread.c
)
target_include_directories(fw89_audiod PUBLIC include PRIVATE src "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/services/powerd/include" "${FW89_ROOT}/services/telephony/include")
target_link_libraries(fw89_audiod PUBLIC fw89_audiod_decoder fw89_bus fw89_settings fw89_midi fw89_srt
	PRIVATE fw89_codec_speexdsp)
set_target_properties(fw89_audiod PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
	C_EXTENSIONS OFF)
target_compile_definitions(fw89_audiod PRIVATE _POSIX_C_SOURCE=200809L FW89_AUDIOD_FEEDS)
target_compile_options(fw89_audiod PRIVATE ${FW89_AUDIOD_FLAGS})
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
	target_compile_options(fw89_audiod PRIVATE -marm)
	set_source_files_properties(src/pipeline.c src/player.c PROPERTIES COMPILE_OPTIONS -O2)
endif()

if(NOT FW89_AUDIOD_HOST)
	if(FW89_SGOLD_FULL)
		add_library(fw89_audiod_dsp STATIC src/out_sgold.c src/tones.c src/report.c)
		target_link_libraries(fw89_audiod_dsp PRIVATE fw89_codec_amrnb)
	else()
		add_library(fw89_audiod_dsp STATIC src/out_dsp.c src/tones.c src/report.c)
	endif()
	if(FW89_BLUETOOTH)
		target_sources(fw89_audiod_dsp PRIVATE src/wireless.c)
		target_link_libraries(fw89_audiod_dsp PRIVATE fw89_bluetooth)
		add_library(fw89_audiod_headset STATIC src/headset.c)
		target_include_directories(fw89_audiod_headset PUBLIC include)
		target_link_libraries(fw89_audiod_headset PRIVATE fw89_bluetooth)
		set_target_properties(fw89_audiod_headset PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
			C_EXTENSIONS OFF)
		target_compile_definitions(fw89_audiod_headset PRIVATE _POSIX_C_SOURCE=200809L)
	endif()
	target_include_directories(fw89_audiod_dsp PRIVATE src)
	target_link_libraries(fw89_audiod_dsp PUBLIC fw89_audiod fw89_platform)
	set_target_properties(fw89_audiod_dsp PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
		C_EXTENSIONS OFF)
	target_compile_definitions(fw89_audiod_dsp PRIVATE _POSIX_C_SOURCE=200809L)
	if(FW89_DEC_AAC)
		target_compile_definitions(fw89_audiod_dsp PRIVATE DEC_HAVE_AAC)
	endif()
	if(FW89_DEC_MP3)
		target_compile_definitions(fw89_audiod_dsp PRIVATE DEC_HAVE_MP3)
	endif()
	if(FW89_DEC_FLAC)
		target_compile_definitions(fw89_audiod_dsp PRIVATE DEC_HAVE_FLAC)
	endif()
endif()
