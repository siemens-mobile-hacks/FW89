# SPDX-License-Identifier: MIT
#
# services/encode: a library (no daemon), freestanding C only. FW89's picture and
# recording encoders (D138, D140); used by the SDK's camera calls, the recorder and fw89
# camera-bench.
add_library(fw89_encode STATIC
	src/bmp.c
	src/dct.c
	src/jpeg.c
	src/m4v.c
	src/mp4.c
)
target_include_directories(fw89_encode PUBLIC include)
set_target_properties(fw89_encode PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
