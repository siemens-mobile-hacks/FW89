# SPDX-License-Identifier: MIT
add_library(fw89_lz4 STATIC frame.c
    "${FW89_ROOT}/third_party/bsp/lib/common/lz4/lz4-compress.c")
target_include_directories(fw89_lz4 PUBLIC "${FW89_ROOT}/platform/include"
    PRIVATE "${FW89_ROOT}/third_party/bsp/lib/common/lz4")
target_compile_options(fw89_lz4 PRIVATE -Wall -Wextra -Werror)
