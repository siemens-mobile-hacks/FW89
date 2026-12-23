# SPDX-License-Identifier: MIT
# The BSP's usb-cdc-acm example with SERIAL_EN low from the start.
cmake_minimum_required(VERSION 3.15)
set(BSP ${CMAKE_CURRENT_SOURCE_DIR}/../../../third_party/bsp)
set(CMAKE_TOOLCHAIN_FILE ${BSP}/lib/toolchain.cmake)
project(app LANGUAGES C ASM)

add_executable(app start.c ${BSP}/examples/usb-cdc-acm/main.c ${BSP}/lib/usb-cdc-acm.c ${BSP}/unit/cgu/clock.c)
set_source_files_properties(${BSP}/examples/usb-cdc-acm/main.c PROPERTIES COMPILE_DEFINITIONS main=example_main)
target_include_directories(app PRIVATE ${BSP}/unit)
target_compile_options(app PUBLIC -Os)
target_bsp_setup(app BOARD siemens-s75 BOOT intram)
target_link_libraries(app PRIVATE pmb887x)
