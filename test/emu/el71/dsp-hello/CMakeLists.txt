# SPDX-License-Identifier: MIT
#
# DSP toolchain harness: a bare-metal program for FW89's firmware slot, built on the bsp's test support
# and EL71 audio driver (MIT, linked unchanged from third_party/bsp). Run it with run.py.
# FW89_DSP_GENERATED is the directory with the headers dspstream.py generates from dsp/hello/.
cmake_minimum_required(VERSION 3.15)

get_filename_component(FW89_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
set(BSP "${FW89_ROOT}/third_party/bsp")
set(CMAKE_TOOLCHAIN_FILE "${BSP}/lib/toolchain.cmake")

project(fw89_dsp_harness LANGUAGES C ASM)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(BOARD siemens-el71 CACHE STRING "bsp board name")
set(FW89_DSP_GENERATED "" CACHE PATH "directory with the generated fw89-dsp-*.h headers")
if(NOT FW89_DSP_GENERATED)
	message(FATAL_ERROR "set FW89_DSP_GENERATED (run.py does)")
endif()

set(BSP_UNIT "${BSP}/unit")
add_executable(dsp-hello
	harness.c
	"${BSP_UNIT}/test.c"
	"${BSP_UNIT}/dsp/dsp-hw.c"
	"${BSP_UNIT}/dsp/runtime.c"
	"${BSP_UNIT}/dsp/audio/pcm.c"
	"${BSP_UNIT}/dsp/audio/tone.c"
	"${BSP_UNIT}/dsp/audio/board/siemens/commands.c"
	"${BSP_UNIT}/dsp/audio/board/siemens/pasic.c"
	"${BSP_UNIT}/dsp/audio/board/siemens/siemens.c"
	"${BSP_UNIT}/dsp/audio/board/siemens/el71.c"
)
target_include_directories(dsp-hello PRIVATE "${BSP_UNIT}" "${FW89_DSP_GENERATED}")
target_compile_options(dsp-hello PRIVATE -Os -Wall -Wextra)
target_link_options(dsp-hello PRIVATE "LINKER:--wrap=test_watchdog_serve")
target_bsp_setup(dsp-hello BOARD "${BOARD}" LDSCRIPT "${CMAKE_CURRENT_LIST_DIR}/fw89-slot.ld")
target_link_libraries(dsp-hello PRIVATE pmb887x)
set_property(TARGET dsp-hello APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/fw89-slot.ld")
