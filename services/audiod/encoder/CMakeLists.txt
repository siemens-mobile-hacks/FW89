# SPDX-License-Identifier: MIT
#
# AAC-LC encoding for recordings (D140) over third_party/codecs/vo-aacenc. POSIX only, so the
# host tests build it too. FW89_AACENC_FLAGS (a list) is added to its sources.
get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT TARGET fw89_codec_voaacenc)
	add_subdirectory("${_root}/third_party/codecs" "${CMAKE_CURRENT_BINARY_DIR}/codecs")
endif()
add_library(fw89_aacenc STATIC src/aacenc.c)
target_include_directories(fw89_aacenc PUBLIC include)
set_target_properties(fw89_aacenc PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_aacenc PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(fw89_aacenc PRIVATE ${FW89_AACENC_FLAGS})
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
	target_compile_options(fw89_aacenc PRIVATE -marm)
endif()
target_link_libraries(fw89_aacenc PRIVATE fw89_codec_voaacenc)
