# SPDX-License-Identifier: MIT
#
# Host tests, run by scripts/check.sh (tier "host") as:
#   cmake -S test/host -B build/host && cmake --build build/host && ctest --test-dir build/host
cmake_minimum_required(VERSION 3.20)
project(fw89_host_tests LANGUAGES NONE)
enable_testing()

get_filename_component(FW89_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(FW89_PYTHON "${FW89_ROOT}/.venv/bin/python" CACHE FILEPATH "Python with tools/requirements.txt")

add_subdirectory(tools)
add_subdirectory(fw89img)
add_subdirectory(boardgen)
add_subdirectory(lib)
add_subdirectory(flashmap)
add_subdirectory(mklfs)
add_subdirectory(media)
add_subdirectory(audio)
add_subdirectory(platform)
add_subdirectory(ui)
