# SPDX-License-Identifier: MIT
#
# lib/tags and services/mediad on the host, built with ASan and UBSan, lib/tags also with gcov
# coverage. lib/text, lib/path and lib/bus come from ../lib.
enable_language(C)
add_subdirectory("${FW89_ROOT}/services/archive" "${CMAKE_CURRENT_BINARY_DIR}/archive")

set(FW89_MEDIA_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Werror)
set(FW89_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

add_subdirectory("${FW89_ROOT}/lib/tags" "${CMAKE_CURRENT_BINARY_DIR}/lib-tags")
target_compile_options(fw89_tags PRIVATE -g -O1 --coverage ${FW89_SANITIZE} ${FW89_MEDIA_WARNINGS})
target_link_options(fw89_tags INTERFACE --coverage)
add_subdirectory("${FW89_ROOT}/services/mediad" "${CMAKE_CURRENT_BINARY_DIR}/services-mediad")
target_compile_options(fw89_mediad PRIVATE -g -O1 ${FW89_SANITIZE} ${FW89_MEDIA_WARNINGS})
target_compile_options(fw89_jpeg PRIVATE -g -O1 ${FW89_SANITIZE})
target_compile_options(fw89_lodepng PRIVATE -g -O1 ${FW89_SANITIZE})
target_compile_options(fw89_picture PRIVATE -g -O1 ${FW89_SANITIZE} ${FW89_MEDIA_WARNINGS})
target_compile_options(fw89_miniz PRIVATE -g -O1 ${FW89_SANITIZE})

function(fw89_media_tool name)
	add_executable(${name} ${ARGN})
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_compile_definitions(${name} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(${name} PRIVATE -g -O1 ${FW89_MEDIA_WARNINGS} ${FW89_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_SANITIZE})
	target_link_libraries(${name} PRIVATE fw89_tags)
endfunction()

fw89_media_tool(tagdump tagdump.c)
fw89_media_tool(tagfuzz tagfuzz.c)
fw89_media_tool(pictool pictool.c)
target_link_libraries(pictool PRIVATE fw89_picture)
target_link_options(pictool PRIVATE -Wl,--wrap=pread)
fw89_media_tool(test_png_write test_png_write.c)
target_link_libraries(test_png_write PRIVATE fw89_picture)
add_test(NAME media.png_write COMMAND test_png_write)
# These use mediad's internal interfaces as well as its public ones.
fw89_media_tool(mediatool mediatool.c)
fw89_media_tool(test_mediad test_mediad.c)
fw89_media_tool(test_folder test_folder.c)
foreach(t mediatool test_mediad test_folder)
	target_link_libraries(${t} PRIVATE fw89_mediad)
	target_include_directories(${t} PRIVATE "${FW89_ROOT}/services/mediad/src")
endforeach()
target_link_options(test_folder PRIVATE -Wl,--wrap=md_alloc,--wrap=md_realloc)
# Power cuts at every step of mediad's file updates (../lib/cut.h).
target_sources(test_mediad PRIVATE ../lib/cut.c)
target_include_directories(test_mediad PRIVATE ../lib)
target_link_options(test_mediad PRIVATE ${FW89_CUT_WRAP}
	-Wl,--wrap=stat,--wrap=read,--wrap=__read_chk,--wrap=pread,--wrap=__pread_chk,--wrap=md_alloc,--wrap=md_calloc,--wrap=md_realloc)

# mediad's service thread with an audiod of the test's own.
fw89_media_tool(test_daemon test_daemon.c "${FW89_ROOT}/services/mediad/src/daemon.c")
target_link_libraries(test_daemon PRIVATE fw89_mediad fw89_audiod fw89_safefile fw89_settings)
target_include_directories(test_daemon PRIVATE "${FW89_ROOT}/services/storaged/include"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_daemon PRIVATE DEPTH=8 SAVE_EVERY_MS=1000 SAVE_QUIET_MS=700 STACK_SIZE=65536
	MEDIAD_ROOT_CARD="${CMAKE_CURRENT_BINARY_DIR}/daemon-card")
# The service's clock is the test's, which can stop it and move it on.
set_source_files_properties("${FW89_ROOT}/services/mediad/src/daemon.c" PROPERTIES
	COMPILE_DEFINITIONS clock_gettime=test_clock)

set(FW89_MEDIA_ENV
	"TAGDUMP=$<TARGET_FILE:tagdump>"
	"TAGFUZZ=$<TARGET_FILE:tagfuzz>"
	"MEDIATOOL=$<TARGET_FILE:mediatool>"
	"PICTOOL=$<TARGET_FILE:pictool>"
	"FW89_MEDIA_WORK=${CMAKE_BINARY_DIR}/media-work"
	"FW89_ROOT=${FW89_ROOT}"
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99"
	"UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

add_test(NAME media.tags
	COMMAND "${FW89_PYTHON}" -B -m unittest -v test_tags
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(media.tags PROPERTIES ENVIRONMENT "${FW89_MEDIA_ENV}")

# test_mediad makes only its own directory; with ctest -j it may start before the Python tests
# have made media-work.
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/media-work")
add_test(NAME media.mediad.unit
	COMMAND test_mediad "${CMAKE_BINARY_DIR}/media-work/mediad-unit")
set_tests_properties(media.mediad.unit PROPERTIES ENVIRONMENT "${FW89_MEDIA_ENV}")
add_test(NAME media.mediad.folder
	COMMAND test_folder "${CMAKE_BINARY_DIR}/media-work/mediad-folder")
set_tests_properties(media.mediad.folder PROPERTIES ENVIRONMENT "${FW89_MEDIA_ENV}")
add_test(NAME media.mediad.daemon
	COMMAND test_daemon "${CMAKE_BINARY_DIR}/media-work/mediad-daemon")
set_tests_properties(media.mediad.daemon PROPERTIES ENVIRONMENT "${FW89_MEDIA_ENV}" TIMEOUT 120)

add_test(NAME media.mediad.library
	COMMAND "${FW89_PYTHON}" -B -m unittest -v test_library
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(media.mediad.library PROPERTIES ENVIRONMENT "${FW89_MEDIA_ENV}")

# The picture decoders (mediad/picture.h) against Pillow, on pictures test_pictures.py makes.
add_test(NAME media.pictures
	COMMAND "${FW89_PYTHON}" -B -m unittest -v test_pictures
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(media.pictures PROPERTIES ENVIRONMENT "${FW89_MEDIA_ENV}")
