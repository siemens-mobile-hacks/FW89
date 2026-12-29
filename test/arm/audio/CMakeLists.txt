# SPDX-License-Identifier: MIT
#
# audiod's decoders built for the phone's CPU (ARM926EJ-S, ARM mode) and run under qemu-arm
# user mode with newlib's semihosting: code size per decoder from the link map, heap,
# stack depth, output compared with the host build, and an instruction-count speed estimate.
# See bench.sh and doc/audiod-decoders.md.
cmake_minimum_required(VERSION 3.20)
project(fw89_audio_arm C CXX ASM)

set(FW89_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." CACHE PATH "FW89 checkout")
set(FW89_ARM_OPT "-O2" CACHE STRING "Optimisation of the decoders (-O2 or -Os)")
set(_sections -ffunction-sections -fdata-sections)
set(FW89_CODEC_FLAGS -g ${FW89_ARM_OPT} ${_sections})
set(FW89_DEC_FLAGS -g ${FW89_ARM_OPT} ${_sections} -Wall -Wextra -Wpedantic -Wshadow -Werror)

add_subdirectory("${FW89_ROOT}/lib/text" lib-text)
add_subdirectory("${FW89_ROOT}/lib/midi" lib-midi)
add_subdirectory("${FW89_ROOT}/lib/srt" lib-srt)
# This standalone build uses newlib instead of the NuttX math functions.
target_link_libraries(fw89_srt PUBLIC m)
add_subdirectory("${FW89_ROOT}/lib/tags" lib-tags)
foreach(t fw89_text fw89_tags)
	target_compile_options(${t} PRIVATE ${FW89_ARM_OPT} ${_sections})
endforeach()
option(FW89_MP3_MODEL "Include Helix and the MP3 and AAC DSP references for emulator comparisons"
	OFF)
set(FW89_DEC_HELIX ${FW89_MP3_MODEL})
add_subdirectory("${FW89_ROOT}/services/audiod/decoder" decoder)

set(_host "${FW89_ROOT}/test/host/audio")
add_executable(pcmdec "${_host}/pcmdec.c" "${_host}/memcount.c")
target_include_directories(pcmdec PRIVATE "${_host}")
# The ARM decoders use no C++ runtime. Link with gcc as the firmware does.
set_target_properties(pcmdec PROPERTIES C_STANDARD 17 LINKER_LANGUAGE C SUFFIX .elf)
target_compile_definitions(pcmdec PRIVATE PCMDEC_MEM_ONLY PCMDEC_STACK_PAINT)
if(FW89_MP3_MODEL)
	target_compile_definitions(pcmdec PRIVATE PCMDEC_MP3_MODEL PCMDEC_AAC_MODEL)
	target_sources(pcmdec PRIVATE "${_host}/mp3model.c" "${_host}/aacmodel.c")
endif()
target_compile_options(pcmdec PRIVATE -O2 -Wall -Wextra -Werror)
# qemu-arm cannot map an image linked at newlib's default 0x8000.
target_link_options(pcmdec PRIVATE --specs=rdimon.specs -Wl,--gc-sections
	-Wl,-Ttext-segment=0x100000 -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/pcmdec.map
	-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free)
target_link_libraries(pcmdec PRIVATE fw89_audiod_decoder)

# audiod's resampler and EQ: dspbench.py counts their instructions the same way.
add_executable(dspbench dspbench.c "${FW89_ROOT}/services/audiod/src/pipeline.c")
target_include_directories(dspbench PRIVATE "${FW89_ROOT}/services/audiod/include"
	"${FW89_ROOT}/lib/bus/include")
set_target_properties(dspbench PROPERTIES C_STANDARD 17 SUFFIX .elf)
target_compile_options(dspbench PRIVATE -O2 ${_sections} -Wall -Wextra -Werror)
target_link_options(dspbench PRIVATE --specs=rdimon.specs -Wl,--gc-sections
	-Wl,-Ttext-segment=0x100000)
target_link_libraries(dspbench PRIVATE fw89_codec_speexdsp m)

# Link the firmware Opus library alongside the generic interpolation loop.
set(_silk_reference "${FW89_ROOT}/third_party/codecs/opus/silk/resampler_private_IIR_FIR.c")
set_source_files_properties("${_silk_reference}" PROPERTIES
	COMPILE_DEFINITIONS "silk_resampler_private_IIR_FIR=reference_iir")
add_executable(test_silk test_silk.c "${_silk_reference}")
set_target_properties(test_silk PROPERTIES C_STANDARD 17 SUFFIX .elf)
target_include_directories(test_silk PRIVATE $<TARGET_PROPERTY:fw89_codec_opus,INCLUDE_DIRECTORIES>)
target_compile_definitions(test_silk PRIVATE OPUS_BUILD FIXED_POINT DISABLE_FLOAT_API VAR_ARRAYS)
target_compile_options(test_silk PRIVATE -O2 -fwrapv ${_sections})
target_link_options(test_silk PRIVATE --specs=rdimon.specs -Wl,--gc-sections -Wl,-Ttext-segment=0x100000)
target_link_libraries(test_silk PRIVATE fw89_codec_opus m)
