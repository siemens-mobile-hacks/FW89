# SPDX-License-Identifier: MIT
#
# lib/bus, lib/settings, lib/path and lib/text on the host, built with ASan, UBSan and gcov
# coverage. scripts/coverage.py reports the line coverage of lib/ after ctest (check.sh tier 3).
enable_language(C)
find_package(Threads REQUIRED)

set(FW89_LIB_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Werror)
set(FW89_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

foreach(lib text path bus settings)
	add_subdirectory("${FW89_ROOT}/lib/${lib}" "${CMAKE_CURRENT_BINARY_DIR}/lib-${lib}")
	target_compile_options(fw89_${lib} PRIVATE
		-g -O0 --coverage ${FW89_SANITIZE} ${FW89_LIB_WARNINGS})
	target_link_options(fw89_${lib} INTERFACE --coverage)
endforeach()

function(fw89_lib_test name)
	add_executable(${name} ${name}.c)
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_compile_definitions(${name} PRIVATE _POSIX_C_SOURCE=200809L)
	target_compile_options(${name} PRIVATE -g -O1 ${FW89_LIB_WARNINGS} ${FW89_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_SANITIZE})
	target_link_libraries(${name} PRIVATE ${ARGN} Threads::Threads)
	add_test(NAME lib.${name} COMMAND ${name} ${FW89_LIB_TEST_ARGS})
	set_tests_properties(lib.${name} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
endfunction()

fw89_lib_test(test_text fw89_text)
fw89_lib_test(test_path fw89_path)
fw89_lib_test(test_bus fw89_bus)
set(FW89_LIB_TEST_ARGS "${CMAKE_CURRENT_BINARY_DIR}/settings-work")
fw89_lib_test(test_settings fw89_settings)
# The crash tests replace rename() and fsync() in lib/settings (GNU ld, host only).
target_link_options(test_settings PRIVATE -Wl,--wrap=rename,--wrap=fsync)
