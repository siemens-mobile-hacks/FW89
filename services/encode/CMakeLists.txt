# SPDX-License-Identifier: MIT
#
# services/encode: a library (no daemon), freestanding C only, with minih264e and PacketVideo's
# MPEG-4 encoder. FW89's picture and recording encoders (D138, D140); used by the SDK's camera
# calls, the recorder and fw89 camera-bench. A service library because it compiles third-party
# code (check_includes.py).
get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(NOT TARGET fw89_codec_pvm4venc)
	add_subdirectory("${_root}/third_party/codecs" "${CMAKE_CURRENT_BINARY_DIR}/codecs")
endif()
add_library(fw89_encode STATIC
	src/avi.c
	src/bmp.c
	src/dct.c
	src/exif.c
	src/h264.c
	src/ima.c
	src/jpeg.c
	src/m4v.c
	src/mp4.c
	src/rec.c
)
target_include_directories(fw89_encode PUBLIC include)
target_link_libraries(fw89_encode PRIVATE fw89_codec_pvm4venc)
# m4v.c reads PacketVideo's encoder state, so it alone sees its internal headers (src/ has a
# dct.h of its own too). PacketVideo's malloc and free are enc_m4v_pv_malloc and enc_m4v_pv_free
# there.
set_source_files_properties(src/m4v.c PROPERTIES INCLUDE_DIRECTORIES
	"${_root}/third_party/codecs/pvm4venc/src")
target_link_libraries(fw89_codec_pvm4venc INTERFACE fw89_encode)
# For speed, as the codecs, in debug images too.
target_compile_options(fw89_encode PRIVATE ${FW89_CODEC_FLAGS})
set_target_properties(fw89_encode PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
# minih264e (CC0, third_party/minih264) is compiled inside h264.c.
target_include_directories(fw89_encode PRIVATE "${FW89_ROOT}/third_party/minih264")
set_source_files_properties(src/h264.c PROPERTIES COMPILE_OPTIONS "-Wno-unused-function;-Wno-sign-compare;-Wno-unused-parameter;-Wno-pedantic;-Wno-shadow")
