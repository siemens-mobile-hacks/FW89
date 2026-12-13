# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.15)
set(BSP "${CMAKE_CURRENT_LIST_DIR}/../../third_party/bsp")
set(CMAKE_TOOLCHAIN_FILE "${BSP}/lib/toolchain.cmake")
project(ram89 LANGUAGES C ASM)
set(FLASHER "${BSP}/loaders/flasher89/src")
add_executable(ram89 main.c "${FLASHER}/frame.c"
	"${BSP}/lib/common/lz4/lz4-decompress.c" "${BSP}/lib/common/xxh32/xxh32.c")
target_include_directories(ram89 PRIVATE "${FLASHER}")
target_compile_options(ram89 PRIVATE -O2)
target_bsp_setup(ram89 BOARD siemens-pmb8876 BOOT intram)
target_link_libraries(ram89 PRIVATE pmb887x)
