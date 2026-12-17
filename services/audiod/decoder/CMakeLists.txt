# SPDX-License-Identifier: MIT
#
# audiod's decoder registry and the ARM fallback decoders (T5.1). POSIX only, plus lib/tags
# and the vendored codecs, so it builds for the host tests and for the phone. Needs the
# fw89_tags target. FW89_DEC_FLAGS (a list) is added to FW89's own decoder sources.
option(FW89_DEC_MP3 "MP3 through pvmp3" ON)
option(FW89_DEC_AAC "AAC and M4A through PV aacdec" ON)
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
_fw89_dec(FW89_DEC_VORBIS DEC_HAVE_VORBIS src/dec_vorbis.c)
_fw89_dec(FW89_DEC_AMR DEC_HAVE_AMR src/dec_amr.c)
_fw89_dec(FW89_DEC_MP3 DEC_HAVE_MP3 src/dec_mp3.c)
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

# Only the SGOLD2 debug benchmark can select these codecs. Keep the upstream
# assembly and Huffman lookup path, with full precision AAC LC and MP3 tables.
if(FW89_BOARD AND NOT FW89_SGOLD_FULL AND CMAKE_BUILD_TYPE STREQUAL "Debug"
		AND FW89_DEC_AAC AND FW89_DEC_MP3)
	set(_helix "${_root}/third_party/codec-helix/src")
	file(GLOB _kernels CONFIGURE_DEPENDS "${_helix}/libhelix-*/*.c" "${_helix}/libhelix-*/*.S")
	add_library(fw89_helix STATIC ${_kernels})
	set_target_properties(fw89_helix PROPERTIES C_EXTENSIONS ON)
	target_include_directories(fw89_helix PUBLIC "${_helix}")
	target_compile_definitions(fw89_helix PRIVATE USE_DEFAULT_STDLIB HELIX_LOGGING_ACTIVE=0
		ARM HELIX_AAC_ARMV5E HELIX_AAC_ARM_ASM HELIX_AAC_HUFF_LUT HELIX_MP3_ARM_ASM)
	target_compile_options(fw89_helix PRIVATE -marm -O3 -fwrapv -fno-strict-aliasing)
	target_compile_definitions(fw89_audiod_decoder PUBLIC FW89_HELIX_BENCH)
	target_sources(fw89_audiod_decoder PRIVATE src/helix_bench.c)
	target_link_libraries(fw89_audiod_decoder PRIVATE fw89_helix)
endif()
