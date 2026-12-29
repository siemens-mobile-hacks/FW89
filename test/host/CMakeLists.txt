# SPDX-License-Identifier: MIT
#
# Host tests, run by scripts/check.sh (tier "host") as:
#   cmake -S test/host -B build/host && cmake --build build/host && ctest --test-dir build/host
cmake_minimum_required(VERSION 3.20)
project(fw89_host_tests LANGUAGES NONE)
enable_testing()

get_filename_component(FW89_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(SIEGSM "${FW89_ROOT}/third_party/siegsm")
set(FW89_PYTHON "${FW89_ROOT}/.venv/bin/python" CACHE FILEPATH "Python with tools/requirements.txt")
# Simulated power cuts (lib/cut.h) replace the calls that change files (GNU ld, host only).
set(FW89_CUT_WRAP -Wl,--wrap=write,--wrap=pwrite,--wrap=fsync,--wrap=rename,--wrap=unlink)

# The executables a per-board block of a directory added since BEFORE (its BUILDSYSTEM_TARGETS
# then) get GEN/board.c: the board's descriptor and fw89_board() (D84); with PLATFORM also
# platform/board's API on the ones built from runner.c (which stands in for the detection's facts).
function(fw89_host_board_sources gen before)
	cmake_parse_arguments(arg "PLATFORM" "" "" ${ARGN})
	get_property(after DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
	foreach(t IN LISTS after)
		if(t IN_LIST before)
			continue()
		endif()
		get_target_property(type ${t} TYPE)
		get_target_property(srcs ${t} SOURCES)
		if(NOT type STREQUAL "EXECUTABLE" OR "${gen}/board.c" IN_LIST srcs)
			continue()
		endif()
		target_sources(${t} PRIVATE "${gen}/board.c")
		if(arg_PLATFORM AND "runner.c" IN_LIST srcs)
			target_sources(${t} PRIVATE "${FW89_ROOT}/platform/board/platform_board.c"
				"${FW89_ROOT}/hal/src/board/board_match.c"
				"${FW89_ROOT}/test/host/ui/board_facts.c")
			target_link_options(${t} PRIVATE -Wl,--wrap=platform_board_device,--wrap=platform_board_key)
			set_source_files_properties("${FW89_ROOT}/platform/board/platform_board.c"
				"${FW89_ROOT}/hal/src/board/board_match.c"
				"${FW89_ROOT}/test/host/ui/board_facts.c" TARGET_DIRECTORY ${t}
				PROPERTIES INCLUDE_DIRECTORIES "${gen};${FW89_ROOT}/hal/include;${FW89_ROOT}/platform/include")
		endif()
	endforeach()
endfunction()

add_subdirectory(tools)
add_subdirectory(fw89img)
add_subdirectory(boardgen)
add_subdirectory(lib)
add_subdirectory(sieffs)
add_subdirectory(fat)
add_subdirectory(sgold_storage)
add_subdirectory(sgold_gsm)
add_subdirectory(flashmap)
add_subdirectory(media)
add_subdirectory(audio)
add_subdirectory(video)
add_subdirectory(encode)
add_subdirectory(hal)
add_subdirectory(platform)
add_subdirectory(arch)
add_subdirectory(powerd)
add_subdirectory(usb)
add_subdirectory(sms)
add_subdirectory(bluetooth)
add_subdirectory(ui)
add_subdirectory(sdk)
add_subdirectory(apps)
add_subdirectory(market)
add_subdirectory(java)
set(FW89_OSMOCOM_SRC "${FW89_ROOT}/build/osmocom-src" CACHE PATH "Pinned Osmocom sources")
add_subdirectory("${SIEGSM}/test/host/osmocom" osmocom)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_subdirectory(adb)
endif()
