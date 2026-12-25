# SPDX-License-Identifier: MIT
#
# AAC-LC encoding for recordings (D140) over third_party/codecs/vo-aacenc. POSIX only, so the
# host tests build it too. FW89_AACENC_FLAGS (a list) is added to its sources.
get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT TARGET fw89_codec_voaacenc)
	add_subdirectory("${_root}/third_party/codecs" "${CMAKE_CURRENT_BINARY_DIR}/codecs")
endif()
add_library(fw89_aacenc STATIC)
set(_targets fw89_aacenc)
# FW89_CODEC_LIBRARIES (D131): the encoder is the "codecs" package's (fw89_aacenc_lib), the image has
# stand-ins that open it.
if(FW89_CODEC_LIBRARIES)
	target_sources(fw89_aacenc PRIVATE src/library.c)
	target_include_directories(fw89_aacenc PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../decoder/include")
	target_link_libraries(fw89_aacenc PRIVATE fw89_tags)
	add_library(fw89_aacenc_lib STATIC src/aacenc.c)
	target_link_libraries(fw89_aacenc_lib PRIVATE fw89_codec_voaacenc)
	list(APPEND _targets fw89_aacenc_lib)
else()
	target_sources(fw89_aacenc PRIVATE src/aacenc.c)
	target_link_libraries(fw89_aacenc PRIVATE fw89_codec_voaacenc)
endif()
foreach(_t IN LISTS _targets)
	target_include_directories(${_t} PUBLIC include)
	set_target_properties(${_t} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
	target_compile_definitions(${_t} PRIVATE _POSIX_C_SOURCE=200809L)
	target_compile_options(${_t} PRIVATE ${FW89_AACENC_FLAGS})
	if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
		target_compile_options(${_t} PRIVATE -marm)
	endif()
endforeach()
