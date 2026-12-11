# SPDX-License-Identifier: MIT
#
# libjpeg-turbo 3.2.1's JPEG decoder (PROVENANCE): the libjpeg API, 8-bit samples, Huffman and
# arithmetic coding, baseline, extended and progressive; no SIMD, no encoder, no transcoder, no
# TurboJPEG API. fw89/ holds FW89's configuration headers and jfw89.c (fw89_jpeg.h: the error
# manager, the memory hooks and the stubs of what is left out). One copy for the firmware and the
# host tests: services/mediad and services/java include() this file.
include_guard(GLOBAL)

set(_ljt "${CMAKE_CURRENT_LIST_DIR}/src")
add_library(fw89_jpeg STATIC
	"${_ljt}/jaricom.c"
	"${_ljt}/jcomapi.c"
	"${_ljt}/jdapimin.c"
	"${_ljt}/jdarith.c"
	"${_ljt}/jdatasrc.c"
	"${_ljt}/jdhuff.c"
	"${_ljt}/jdinput.c"
	"${_ljt}/jdmarker.c"
	"${_ljt}/jdmaster.c"
	"${_ljt}/jdphuff.c"
	"${_ljt}/jmemmgr.c"
	"${_ljt}/jpeg_nbits.c"
	"${_ljt}/wrapper/jdapistd-8.c"
	"${_ljt}/wrapper/jdcoefct-8.c"
	"${_ljt}/wrapper/jdcolor-8.c"
	"${_ljt}/wrapper/jddctmgr-8.c"
	"${_ljt}/wrapper/jdmainct-8.c"
	"${_ljt}/wrapper/jdmerge-8.c"
	"${_ljt}/wrapper/jdpostct-8.c"
	"${_ljt}/wrapper/jdsample-8.c"
	"${_ljt}/wrapper/jidctfst-8.c"
	"${_ljt}/wrapper/jidctint-8.c"
	"${_ljt}/wrapper/jidctred-8.c"
	"${_ljt}/wrapper/jutils-8.c"
	"${CMAKE_CURRENT_LIST_DIR}/fw89/jfw89.c"
)
target_include_directories(fw89_jpeg SYSTEM PUBLIC "${CMAKE_CURRENT_LIST_DIR}/fw89" "${_ljt}")
target_compile_definitions(fw89_jpeg PRIVATE NO_GETENV)
# Upstream's code is not held to FW89's warnings.
target_compile_options(fw89_jpeg PRIVATE -w)
# On the phone: -O2, in debug images too (speed matters more than size for a decoder, as for the
# audio codecs); CMakeLists.txt makes it ARM code.
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
	target_compile_options(fw89_jpeg PRIVATE -O2)
	target_sources(fw89_jpeg PRIVATE "${CMAKE_CURRENT_LIST_DIR}/fw89/jfw89jmp.S")
endif()
