# SPDX-License-Identifier: MIT
#
# audiod's decoder registry and the ARM fallback decoders (T5.1). POSIX only, plus lib/tags
# and the vendored codecs, so it builds for the host tests and for the phone. Needs the
# fw89_tags target. FW89_DEC_FLAGS (a list) is added to FW89's own decoder sources.
option(FW89_DEC_MP3 "MP3 decoding" ON)
option(FW89_DEC_AAC "AAC and M4A decoding" ON)
option(FW89_DEC_AMR "AMR-NB and AMR-WB through opencore-amr" ON)
option(FW89_DEC_VORBIS "Ogg Vorbis through Tremor" ON)
option(FW89_DEC_FLAC "FLAC through dr_flac" ON)
option(FW89_DEC_WAV "WAV (own code)" ON)

get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT TARGET fw89_codec_pvmp3)
	add_subdirectory("${_root}/third_party/codecs" "${CMAKE_CURRENT_BINARY_DIR}/codecs")
endif()

add_library(fw89_audiod_decoder STATIC src/common.c src/registry.c)
target_include_directories(fw89_audiod_decoder PUBLIC include)
target_link_libraries(fw89_audiod_decoder PUBLIC fw89_tags)
set_target_properties(fw89_audiod_decoder PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
	C_EXTENSIONS OFF)
target_compile_definitions(fw89_audiod_decoder PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(fw89_audiod_decoder PRIVATE ${FW89_DEC_FLAGS})
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
	target_compile_options(fw89_audiod_decoder PRIVATE -marm)
	# flac-dsp's framing (CRC-16 over every byte) stands in for dr_flac, which is built at -O2.
	set_source_files_properties(src/dec_flac_dsp.c PROPERTIES COMPILE_OPTIONS -O2)
endif()

macro(_fw89_dec opt def)
	if(${opt})
		target_sources(fw89_audiod_decoder PRIVATE ${ARGN})
		target_compile_definitions(fw89_audiod_decoder PRIVATE ${def})
	endif()
endmacro()
_fw89_dec(FW89_DEC_WAV DEC_HAVE_WAV src/dec_wav.c)
_fw89_dec(FW89_DEC_FLAC DEC_HAVE_FLAC src/dec_flac.c src/dec_flac_dsp.c)
# FW89_DEC_LIBRARY (D131): Ogg Vorbis and AMR-WB are the "codecs" library package's
# (fw89_audiod_codecs), the image has stand-ins that open it (src/dec_library.c).
if(FW89_DEC_LIBRARY AND FW89_DEC_VORBIS AND FW89_DEC_AMR)
	target_sources(fw89_audiod_decoder PRIVATE src/dec_library.c src/dec_amr.c)
	target_compile_definitions(fw89_audiod_decoder PRIVATE DEC_HAVE_VORBIS DEC_HAVE_AMR
		DEC_AMR_NB_ONLY DEC_LIBRARY)
	target_link_libraries(fw89_audiod_decoder PRIVATE fw89_codec_amrnb)
	add_library(fw89_audiod_codecs STATIC src/dec_vorbis.c src/dec_amr.c)
	target_compile_definitions(fw89_audiod_codecs PRIVATE _POSIX_C_SOURCE=200809L DEC_AMR_WB_ONLY)
	target_compile_options(fw89_audiod_codecs PRIVATE -marm ${FW89_DEC_FLAGS})
	target_include_directories(fw89_audiod_codecs PRIVATE include src)
	target_link_libraries(fw89_audiod_codecs PRIVATE fw89_tags fw89_codec_tremor fw89_codec_amrwb)
	set_target_properties(fw89_audiod_codecs PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
		C_EXTENSIONS OFF)
	set(FW89_DEC_VORBIS OFF)
	set(FW89_DEC_AMR OFF)
endif()
_fw89_dec(FW89_DEC_VORBIS DEC_HAVE_VORBIS src/dec_vorbis.c)
_fw89_dec(FW89_DEC_AMR DEC_HAVE_AMR src/dec_amr.c)
_fw89_dec(FW89_DEC_MP3 DEC_HAVE_MP3 src/dec_mp3.c src/mp3_synth.c)
_fw89_dec(FW89_DEC_AAC DEC_HAVE_AAC src/dec_aac.c src/mp4.c)
if(FW89_DEC_FLAC)
	target_link_libraries(fw89_audiod_decoder PRIVATE fw89_codec_drflac)
endif()
if(FW89_DEC_VORBIS)
	target_link_libraries(fw89_audiod_decoder PRIVATE fw89_codec_tremor)
endif()
if(FW89_DEC_AMR)
	target_link_libraries(fw89_audiod_decoder PRIVATE fw89_codec_amrnb fw89_codec_amrwb)
endif()
if(FW89_DEC_MP3)
	target_link_libraries(fw89_audiod_decoder PRIVATE fw89_codec_pvmp3)
endif()
if(FW89_DEC_AAC)
	target_link_libraries(fw89_audiod_decoder PRIVATE fw89_codec_pvaac)
endif()

# Helix (D106): every board, SGOLD too (its speaker path leaves the ARM all the decoding) except
# in its RAM image, where the 240 KB would leave Java without its heap,
# with the ARM kernels and Huffman lookup. Tests set FW89_DEC_HELIX for mp3-dsp (doc/mp3-dsp.md):
# Helix is then built but not chosen automatically, and the host gets the C kernels.
if(FW89_BOARD AND NOT (FW89_SGOLD_FULL AND FW89_RAMBOOT))
	set(FW89_DEC_HELIX ON)
endif()
if(FW89_DEC_HELIX AND FW89_DEC_AAC AND FW89_DEC_MP3)
	# FW89's codec-helix changes not yet upstream: patches/*.patch, applied in name order to a copy
	# in the build tree (as tools/fw89.py does for NuttX). Drop a patch once the pin contains it.
	set(_helix_up "${_root}/third_party/codec-helix")
	set(_helix_copy "${CMAKE_BINARY_DIR}/codec-helix")
	file(GLOB_RECURSE _helix_inputs CONFIGURE_DEPENDS "${_helix_up}/src/*")
	file(GLOB _helix_patches CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/patches/*.patch")
	list(SORT _helix_patches)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_helix_inputs} ${_helix_patches})
	set(_stamp "")
	foreach(_f IN LISTS _helix_inputs _helix_patches)
		file(SHA256 "${_f}" _h)
		string(APPEND _stamp "${_f} ${_h}\n")
	endforeach()
	string(SHA256 _stamp "${_stamp}")
	set(_old "")
	if(EXISTS "${_helix_copy}/.fw89-stamp")
		file(READ "${_helix_copy}/.fw89-stamp" _old)
	endif()
	if(NOT _old STREQUAL _stamp)
		file(REMOVE_RECURSE "${_helix_copy}")
		file(COPY "${_helix_up}/src" DESTINATION "${_helix_copy}")
		foreach(_p IN LISTS _helix_patches)
			execute_process(COMMAND ${CMAKE_COMMAND} -E env --unset=GIT_DIR --unset=GIT_WORK_TREE
					--unset=GIT_INDEX_FILE GIT_CEILING_DIRECTORIES=${CMAKE_BINARY_DIR}
					git apply "${_p}"
				WORKING_DIRECTORY "${_helix_copy}" RESULT_VARIABLE _rc ERROR_VARIABLE _err)
			if(NOT _rc EQUAL 0)
				message(FATAL_ERROR "${_p} does not apply to third_party/codec-helix: rebase it\n${_err}")
			endif()
		endforeach()
		file(WRITE "${_helix_copy}/.fw89-stamp" "${_stamp}")
	endif()
	set(_helix "${_helix_copy}/src")
	file(GLOB _kernels CONFIGURE_DEPENDS "${_helix}/libhelix-*/*.c")
	if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
		file(GLOB _asm CONFIGURE_DEPENDS "${_helix}/libhelix-*/*.S")
		add_library(fw89_helix STATIC ${_kernels} ${_asm})
		target_compile_definitions(fw89_helix PRIVATE ARM HELIX_AAC_ARMV5E HELIX_AAC_ARM_ASM
			HELIX_AAC_HUFF_LUT HELIX_MP3_ARM_ASM)
		target_compile_options(fw89_helix PRIVATE -marm)
	else()
		add_library(fw89_helix STATIC ${_kernels})
	endif()
	set_target_properties(fw89_helix PROPERTIES C_EXTENSIONS ON FW89_THIRD_PARTY ON)
	target_include_directories(fw89_helix PUBLIC "${_helix}")
	# MP3SetDsp and AACSetDsp: mp3-dsp (src/mp3_helix_dsp.c), aac-dsp and m4a-dsp
	# (src/aac_helix_dsp.c); helix-mp3, helix-aac and helix-m4a don't set them.
	# HELIX_LOGGING_ACTIVE: aac_helix_dsp.c reaches ConfigHelix.h through Helix's coder.h.
	target_compile_definitions(fw89_helix PUBLIC HELIX_MP3_DSP HELIX_AAC_DSP HELIX_LOGGING_ACTIVE=0)
	target_compile_definitions(fw89_helix PRIVATE USE_DEFAULT_STDLIB)
	target_compile_options(fw89_helix PRIVATE -O3 -fwrapv -fno-strict-aliasing)
	target_compile_definitions(fw89_audiod_decoder PUBLIC FW89_HELIX)
	if(NOT FW89_BOARD)
		target_compile_definitions(fw89_audiod_decoder PRIVATE DEC_HELIX_EXPLICIT)
	endif()
	target_sources(fw89_audiod_decoder PRIVATE src/helix.c src/mp3_helix_dsp.c
		src/aac_helix_dsp.c src/aac_synth.c)
	target_link_libraries(fw89_audiod_decoder PRIVATE fw89_helix)
endif()
