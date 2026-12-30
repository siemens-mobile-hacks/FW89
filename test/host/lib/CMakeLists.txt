# SPDX-License-Identifier: MIT
#
# lib/bus, lib/settings, lib/safefile, lib/path, lib/text, lib/obex, lib/midi, lib/srt, lib/upd89, lib/zones
# and lib/appstore's relocation streams on the host, built with ASan, UBSan and gcov coverage.
# scripts/coverage.py reports the line coverage of lib/ after ctest (check.sh tier 3).
enable_language(C)
find_package(Threads REQUIRED)

set(FW89_LIB_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Werror)
set(FW89_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

foreach(lib text path bus safefile settings obex midi srt upd89 zones)
	add_subdirectory("${FW89_ROOT}/lib/${lib}" "${CMAKE_CURRENT_BINARY_DIR}/lib-${lib}")
	target_compile_options(fw89_${lib} PRIVATE
		-g -O0 --coverage ${FW89_SANITIZE} ${FW89_LIB_WARNINGS})
	target_link_options(fw89_${lib} INTERFACE --coverage)
endforeach()
target_sources(fw89_bus PRIVATE "${FW89_ROOT}/test/host/mq_wait.c")
target_link_options(fw89_bus INTERFACE -Wl,--wrap=mq_open)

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
target_link_options(test_bus PRIVATE -Wl,--wrap=mq_timedreceive,--wrap=mq_close)
fw89_lib_test(test_midi fw89_midi)
fw89_lib_test(test_smf fw89_midi)
fw89_lib_test(test_srt fw89_srt)
fw89_lib_test(test_zones fw89_zones)
add_test(NAME lib.test_zones_dates COMMAND "${FW89_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/test_zones.py"
	$<TARGET_FILE:test_zones>)
fw89_lib_test(test_upd89 fw89_upd89)
target_include_directories(test_upd89 PRIVATE "${FW89_ROOT}/os/updater")
# lib/appstore's relocation streams: the codec alone, with elfload for the relocated words.
fw89_lib_test(test_relocs)
target_sources(test_relocs PRIVATE "${FW89_ROOT}/lib/appstore/src/relocs.c"
	"${FW89_ROOT}/lib/elfload/src/elfload.c")
target_include_directories(test_relocs PRIVATE "${FW89_ROOT}/lib/appstore/src"
	"${FW89_ROOT}/lib/elfload/include")
fw89_lib_test(test_obexd_session fw89_obex)
target_sources(test_obexd_session PRIVATE "${FW89_ROOT}/services/obexd/src/session.c")
target_include_directories(test_obexd_session PRIVATE "${FW89_ROOT}/services/obexd/src")
set(FW89_LIB_TEST_ARGS "${CMAKE_CURRENT_BINARY_DIR}/safefile-work")
fw89_lib_test(test_safefile fw89_safefile)
set(FW89_LIB_TEST_ARGS "${CMAKE_CURRENT_BINARY_DIR}/settings-work")
fw89_lib_test(test_settings fw89_settings)
set(FW89_LIB_TEST_ARGS "${CMAKE_CURRENT_BINARY_DIR}/obex-work")
fw89_lib_test(test_obex fw89_obex)
target_link_options(test_obex PRIVATE -Wl,--wrap=rename,--wrap=chmod,--wrap=fsync)
# Power cuts at every step (cut.h; FW89_CUT_WRAP from ../CMakeLists.txt).
foreach(t test_safefile test_settings)
	target_sources(${t} PRIVATE cut.c)
	target_link_options(${t} PRIVATE ${FW89_CUT_WRAP})
endforeach()
target_link_options(test_settings PRIVATE -Wl,--wrap=read)
