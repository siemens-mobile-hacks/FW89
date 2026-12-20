# SPDX-License-Identifier: MIT
#
# services/encode: a library (no daemon), freestanding C only, with minih264e. FW89's picture and
# recording encoders (D138, D140); used by the SDK's camera calls, the recorder and fw89
# camera-bench. A service library because it compiles third-party code (check_includes.py).
add_library(fw89_encode STATIC
	src/bmp.c
	src/dct.c
	src/exif.c
	src/h264.c
	src/jpeg.c
	src/m4v.c
	src/mp4.c
)
target_include_directories(fw89_encode PUBLIC include)
set_target_properties(fw89_encode PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
# minih264e (CC0, third_party/minih264) is compiled inside h264.c.
target_include_directories(fw89_encode PRIVATE "${FW89_ROOT}/third_party/minih264")
set_source_files_properties(src/h264.c PROPERTIES COMPILE_OPTIONS "-Wno-unused-function;-Wno-sign-compare;-Wno-unused-parameter;-Wno-pedantic;-Wno-shadow")
