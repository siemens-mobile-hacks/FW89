# SPDX-License-Identifier: MIT
#
# The ARM fallback decoders of audiod (T5.1), built from the vendored sources as they are.
# Host builds use the portable C paths; ARM builds (CMAKE_SYSTEM_PROCESSOR arm*) use the ARMv5E
# assembly and inline helpers that upstream builds for ARM, in ARM (not Thumb) mode.
#
# Targets: fw89_codec_pvmp3, fw89_codec_pvaac, fw89_codec_amrnb, fw89_codec_amrwb,
# fw89_codec_tremor, fw89_codec_drflac, T5.2's resampler fw89_codec_speexdsp, the video
# player's Opus decoder fw89_codec_opus (services/video/src/pcm.c), and the Camera's AAC-LC
# encoder fw89_codec_voaacenc (D140).
# FW89_CODEC_FLAGS (a list) is added to every one, for the host tests' sanitizers or the phone
# build's optimisation level.

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
	set(FW89_CODECS_ARM ON)
else()
	set(FW89_CODECS_ARM OFF)
endif()
set(FW89_CODECS_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(fw89_codec_target name)
	set_target_properties(${name} PROPERTIES POSITION_INDEPENDENT_CODE OFF)
	# Vendored code: warnings are upstream's business. The fixed-point code (3GPP basic operators,
	# PV, Tremor, dr_flac) assumes that signed arithmetic wraps, as it does on ARM.
	target_compile_options(${name} PRIVATE -w -fwrapv ${FW89_CODEC_FLAGS})
	if(FW89_CODECS_ARM)
		target_compile_options(${name} PRIVATE -marm)
	endif()
endfunction()

# --- pvmp3 (C++, as upstream) -----------------------------------------------------------------
set(_d "${FW89_CODECS_DIR}/pvmp3/src")
set(_pvmp3_src
	pvmp3_normalize.cpp pvmp3_alias_reduction.cpp pvmp3_crc.cpp pvmp3_decode_header.cpp
	pvmp3_decode_huff_cw.cpp pvmp3_getbits.cpp pvmp3_dequantize_sample.cpp pvmp3_framedecoder.cpp
	pvmp3_get_main_data_size.cpp pvmp3_get_side_info.cpp pvmp3_get_scale_factors.cpp
	pvmp3_mpeg2_get_scale_data.cpp pvmp3_mpeg2_get_scale_factors.cpp pvmp3_mpeg2_stereo_proc.cpp
	pvmp3_huffman_decoding.cpp pvmp3_huffman_parsing.cpp pvmp3_tables.cpp pvmp3_imdct_synth.cpp
	pvmp3_mdct_6.cpp pvmp3_dct_6.cpp pvmp3_poly_phase_synthesis.cpp pvmp3_equalizer.cpp
	pvmp3_seek_synch.cpp pvmp3_stereo_proc.cpp pvmp3_reorder.cpp)
if(FW89_CODECS_ARM)
	enable_language(ASM)
	list(APPEND _pvmp3_src asm/pvmp3_polyphase_filter_window_gcc.s asm/pvmp3_mdct_18_gcc.s
		asm/pvmp3_dct_9_gcc.s asm/pvmp3_dct_16_gcc.s)
else()
	list(APPEND _pvmp3_src pvmp3_polyphase_filter_window.cpp pvmp3_mdct_18.cpp pvmp3_dct_9.cpp
		pvmp3_dct_16.cpp)
endif()
list(TRANSFORM _pvmp3_src PREPEND "${_d}/")
add_library(fw89_codec_pvmp3 STATIC ${_pvmp3_src})
# Upstream exports src/ too: the API header includes pvmp3_dec_defs.h.
target_include_directories(fw89_codec_pvmp3 PUBLIC "${FW89_CODECS_DIR}/pvmp3/include" "${_d}")
# A function-style macro: CMake only passes these as raw options.
target_compile_options(fw89_codec_pvmp3 PRIVATE "-DOSCL_UNUSED_ARG(x)=(void)(x)")
target_compile_options(fw89_codec_pvmp3 PRIVATE
	$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics>)
if(FW89_CODECS_ARM)
	target_compile_definitions(fw89_codec_pvmp3 PRIVATE PV_ARM_GCC_V5)
endif()
set_target_properties(fw89_codec_pvmp3 PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS ON)
fw89_codec_target(fw89_codec_pvmp3)

# --- PV AAC (C++98 code, built as upstream) ---------------------------------------------------
file(GLOB _pvaac_src CONFIGURE_DEPENDS "${FW89_CODECS_DIR}/pvaac/src/*.cpp")
add_library(fw89_codec_pvaac STATIC ${_pvaac_src})
target_include_directories(fw89_codec_pvaac PUBLIC "${FW89_CODECS_DIR}/pvaac/src")
target_compile_definitions(fw89_codec_pvaac PUBLIC AAC_PLUS HQ_SBR OSCL_IMPORT_REF= OSCL_EXPORT_REF=)
# Parametric stereo (HE-AAC v2) lays out its tables in a fixed buffer sized for 4-byte pointers
# (ps_allocate_decoder.cpp), so it is only built where pointers are 4 bytes: the phone, and the
# ARM runs of the host tests under qemu-arm.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
	target_compile_definitions(fw89_codec_pvaac PUBLIC PARAMETRICSTEREO)
endif()
target_compile_options(fw89_codec_pvaac PRIVATE "-DOSCL_UNUSED_ARG(x)=(void)(x)")
target_compile_options(fw89_codec_pvaac PRIVATE
	$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics -Wno-narrowing>)
# No PV_ARM_GCC_V5 here: upstream's Android.mk never set it, and its inline-assembly header no
# longer compiles. The portable header has targeted ARM-state word-by-halfword
# multiplies. Keep the other helpers independent of the upstream assembly port.
set_target_properties(fw89_codec_pvaac PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS ON)
fw89_codec_target(fw89_codec_pvaac)
# The SBR tools shift by counts of 32 and more (gain limits, envelopes, noise), relying on what
# an ARM register shift gives (0, or the sign fill). x86 masks the count, so on the host those
# results differ from the phone's; HE-AAC output is checked on the ARM build under qemu-arm.
if(FW89_CODEC_SANITIZE)
	target_compile_options(fw89_codec_pvaac PRIVATE -fno-sanitize=shift-exponent)
endif()

# --- opencore-amr (as C: upstream's --enable-compile-c) ---------------------------------------
set(_amr "${FW89_CODECS_DIR}/opencore-amr")
set(_gsm "${_amr}/opencore/codecs_v2/audio/gsm_amr")
file(GLOB _amrnb_src CONFIGURE_DEPENDS "${_gsm}/amr_nb/dec/src/*.cpp" "${_gsm}/amr_nb/common/src/*.cpp")
# Left out as upstream's amrnb/Makefile.am does (unused or encoder-side).
foreach(f decoder_gsm_amr pvgsmamrdecoder bits2prm copy div_32 l_abs r_fft vad1 vad2)
	list(FILTER _amrnb_src EXCLUDE REGEX "/${f}\\.cpp$")
endforeach()
list(APPEND _amrnb_src "${_amr}/amrnb/wrapper.cpp")
set_source_files_properties(${_amrnb_src} PROPERTIES LANGUAGE C)
add_library(fw89_codec_amrnb STATIC ${_amrnb_src})
target_include_directories(fw89_codec_amrnb PUBLIC "${_amr}/amrnb" PRIVATE "${_amr}/oscl"
	"${_gsm}/amr_nb/dec/src" "${_gsm}/amr_nb/common/include" "${_gsm}/amr_nb/dec/include"
	"${_gsm}/common/dec/include")
target_compile_definitions(fw89_codec_amrnb PRIVATE DISABLE_AMRNB_ENCODER)

file(GLOB _amrwb_src CONFIGURE_DEPENDS "${_gsm}/amr_wb/dec/src/*.cpp")
list(FILTER _amrwb_src EXCLUDE REGEX "/decoder_amr_wb\\.cpp$")
list(APPEND _amrwb_src "${_amr}/amrwb/wrapper.cpp")
set_source_files_properties(${_amrwb_src} PROPERTIES LANGUAGE C)
add_library(fw89_codec_amrwb STATIC ${_amrwb_src})
target_include_directories(fw89_codec_amrwb PUBLIC "${_amr}/amrwb" PRIVATE "${_amr}/oscl"
	"${_gsm}/amr_wb/dec/src" "${_gsm}/amr_wb/dec/include" "${_gsm}/common/dec/include")
foreach(t fw89_codec_amrnb fw89_codec_amrwb)
	set_target_properties(${t} PROPERTIES C_STANDARD 99 C_EXTENSIONS OFF)
	if(FW89_CODECS_ARM)
		target_compile_definitions(${t} PRIVATE PV_CPU_ARCH_VERSION=5 PV_COMPILER=1)
	endif()
	fw89_codec_target(${t})
endforeach()

# --- Tremor lowmem -----------------------------------------------------------------------------
set(_tr "${FW89_CODECS_DIR}/tremor")
add_library(fw89_codec_tremor STATIC
	${_tr}/bitwise.c ${_tr}/codebook.c ${_tr}/dsp.c ${_tr}/floor0.c ${_tr}/floor1.c
	${_tr}/floor_lookup.c ${_tr}/framing.c ${_tr}/info.c ${_tr}/mapping0.c ${_tr}/mdct.c
	${_tr}/misc.c ${_tr}/res012.c ${_tr}/vorbisfile.c)
target_include_directories(fw89_codec_tremor PUBLIC "${_tr}")
if(FW89_CODECS_ARM)
	target_compile_definitions(fw89_codec_tremor PRIVATE _ARM_ASSEM_)
endif()
set_target_properties(fw89_codec_tremor PROPERTIES C_STANDARD 99 C_EXTENSIONS ON)
fw89_codec_target(fw89_codec_tremor)

# --- dr_flac -----------------------------------------------------------------------------------
add_library(fw89_codec_drflac STATIC "${FW89_CODECS_DIR}/dr_libs/dr_flac_impl.c")
target_include_directories(fw89_codec_drflac PUBLIC "${FW89_CODECS_DIR}/dr_libs")
target_compile_definitions(fw89_codec_drflac PUBLIC DR_FLAC_NO_STDIO DR_FLAC_NO_OGG
	DR_FLAC_NO_WCHAR DR_FLAC_NO_SIMD)
set_target_properties(fw89_codec_drflac PROPERTIES C_STANDARD 17 C_EXTENSIONS OFF)
fw89_codec_target(fw89_codec_drflac)

# --- SpeexDSP resampler (T5.2) -------------------------------------------------------------------
# Fixed point, outside Speex: its names get the fw89_ prefix (speexdsp/PROVENANCE).
add_library(fw89_codec_speexdsp STATIC "${FW89_CODECS_DIR}/speexdsp/resample.c")
target_include_directories(fw89_codec_speexdsp PUBLIC "${FW89_CODECS_DIR}/speexdsp")
target_compile_definitions(fw89_codec_speexdsp PUBLIC OUTSIDE_SPEEX RANDOM_PREFIX=fw89 FIXED_POINT
	EXPORT=)
set_target_properties(fw89_codec_speexdsp PROPERTIES C_STANDARD 99 C_EXTENSIONS ON)
fw89_codec_target(fw89_codec_speexdsp)

# --- libopus, decoder only, fixed point (the video player's Opus: services/video/src/pcm.c) ------
# opus/sources.txt lists the decoder's files; ARM builds use upstream's ARMv5E inline helpers
# (celt/arm/*_armv5e.h, silk/arm/*_armv5e.h). VAR_ARRAYS: scratch on the caller's stack.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FW89_CODECS_DIR}/opus/sources.txt")
file(STRINGS "${FW89_CODECS_DIR}/opus/sources.txt" _opus_rel)
list(TRANSFORM _opus_rel PREPEND "${FW89_CODECS_DIR}/opus/")
add_library(fw89_codec_opus STATIC ${_opus_rel})
target_include_directories(fw89_codec_opus PUBLIC "${FW89_CODECS_DIR}/opus/include"
	PRIVATE "${FW89_CODECS_DIR}/opus/celt" "${FW89_CODECS_DIR}/opus/silk"
	"${FW89_CODECS_DIR}/opus/silk/fixed" "${FW89_CODECS_DIR}/opus")
target_compile_definitions(fw89_codec_opus PRIVATE OPUS_BUILD FIXED_POINT DISABLE_FLOAT_API
	VAR_ARRAYS HAVE_LRINTF)
if(FW89_CODECS_ARM)
	# ARM926 has no divide instruction. Use libopus's exact reciprocal table
	# for divisors through 256, including CELT range decoding.
	target_compile_definitions(fw89_codec_opus PRIVATE OPUS_ARM_INLINE_ASM OPUS_ARM_INLINE_EDSP
		USE_SMALL_DIV_TABLE)
endif()
set_target_properties(fw89_codec_opus PROPERTIES C_STANDARD 99 C_EXTENSIONS ON)
fw89_codec_target(fw89_codec_opus)

# --- VisualOn AAC-LC encoder, fixed point (the Camera's recordings, D140) ----------------------
# Upstream's file list (Makefile.am); ARM builds add its ARMv5E assembly as its --enable-armv5e.
set(_d "${FW89_CODECS_DIR}/vo-aacenc")
file(GLOB _voaac_src CONFIGURE_DEPENDS "${_d}/aacenc/src/*.c")
list(APPEND _voaac_src "${_d}/common/cmnMemory.c" "${_d}/aacenc/basic_op/basicop2.c"
	"${_d}/aacenc/basic_op/oper_32b.c")
if(FW89_CODECS_ARM)
	enable_language(ASM)
	file(GLOB _voaac_asm CONFIGURE_DEPENDS "${_d}/aacenc/src/asm/ARMV5E/*.s")
	list(APPEND _voaac_src ${_voaac_asm})
endif()
add_library(fw89_codec_voaacenc STATIC ${_voaac_src})
target_include_directories(fw89_codec_voaacenc PUBLIC "${_d}/common/include"
	PRIVATE "${_d}/aacenc/inc" "${_d}/aacenc/basic_op")
target_compile_definitions(fw89_codec_voaacenc PRIVATE __unused=)
if(FW89_CODECS_ARM)
	target_compile_definitions(fw89_codec_voaacenc PRIVATE ARMV5E ARM_INASM ARMV5_INASM)
endif()
set_target_properties(fw89_codec_voaacenc PROPERTIES C_STANDARD 99 C_EXTENSIONS ON)
fw89_codec_target(fw89_codec_voaacenc)

# --- PacketVideo MPEG-4 Part 2 / H.263 encoder (the Camera's recordings, D140) -----------------
# C++ as upstream (Android.bp: BX_RC); ARM builds take its ARMv5E inline assembly as the PV
# decoders do (PV_ARM_GCC_V5). Its malloc and free (and calloc, which GCC makes of a malloc and
# a memset) become services/encode's, which hand out the caller's work memory: the archive's
# references are renamed after the build (objcopy), so the sources and the C++ library headers
# stay as they are. The API header has C linkage.
set(_d "${FW89_CODECS_DIR}/pvm4venc")
file(GLOB _pvm4venc_src CONFIGURE_DEPENDS "${_d}/src/*.cpp")
add_library(fw89_codec_pvm4venc STATIC ${_pvm4venc_src})
target_include_directories(fw89_codec_pvm4venc PUBLIC "${_d}/include" PRIVATE "${_d}/src")
target_compile_definitions(fw89_codec_pvm4venc PRIVATE BX_RC)
find_program(FW89_OBJCOPY NAMES ${CMAKE_OBJCOPY} objcopy REQUIRED)
add_custom_command(TARGET fw89_codec_pvm4venc POST_BUILD
	COMMAND "${FW89_OBJCOPY}" --redefine-sym malloc=enc_m4v_pv_malloc
		--redefine-sym free=enc_m4v_pv_free --redefine-sym calloc=enc_m4v_pv_calloc
		$<TARGET_FILE:fw89_codec_pvm4venc>
	VERBATIM)
target_compile_options(fw89_codec_pvm4venc PRIVATE
	$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics>)
if(FW89_CODECS_ARM)
	target_compile_definitions(fw89_codec_pvm4venc PRIVATE PV_ARM_GCC_V5)
endif()
# log, sqrt and pow in its rate control and fast matching statistics.
if(NOT FW89_CODECS_ARM)
	target_link_libraries(fw89_codec_pvm4venc PUBLIC m)
endif()
set_target_properties(fw89_codec_pvm4venc PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS ON)
fw89_codec_target(fw89_codec_pvm4venc)
# BitstreamSavePartial shifts its word by 32 when the stream is byte aligned (0 on ARM; the
# saved word is not used then), as PV AAC does elsewhere.
if(FW89_CODEC_SANITIZE)
	target_compile_options(fw89_codec_pvm4venc PRIVATE -fno-sanitize=shift-exponent)
endif()
