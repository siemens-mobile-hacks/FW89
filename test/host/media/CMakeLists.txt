# SPDX-License-Identifier: MIT
#
# lib/tags and services/mediad on the host, built with ASan and UBSan.
enable_language(C)

set(FW89_MEDIA_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Werror)
set(FW89_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

add_subdirectory("${FW89_ROOT}/lib/tags" "${CMAKE_CURRENT_BINARY_DIR}/lib-tags")
target_compile_options(fw89_tags PRIVATE -g -O1 ${FW89_SANITIZE} ${FW89_MEDIA_WARNINGS})

function(fw89_media_tool name)
	add_executable(${name} ${ARGN})
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_compile_definitions(${name} PRIVATE _POSIX_C_SOURCE=200809L)
	target_compile_options(${name} PRIVATE -g -O1 ${FW89_MEDIA_WARNINGS} ${FW89_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_SANITIZE})
	target_link_libraries(${name} PRIVATE fw89_tags)
endfunction()

fw89_media_tool(tagdump tagdump.c)
fw89_media_tool(tagfuzz tagfuzz.c)

set(FW89_MEDIA_ENV
	"TAGDUMP=$<TARGET_FILE:tagdump>"
	"TAGFUZZ=$<TARGET_FILE:tagfuzz>"
	"FW89_MEDIA_WORK=${CMAKE_BINARY_DIR}/media-work"
	"FW89_ROOT=${FW89_ROOT}"
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99"
	"UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

add_test(NAME media.tags
	COMMAND "${FW89_PYTHON}" -B -m unittest -v test_tags
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(media.tags PROPERTIES ENVIRONMENT "${FW89_MEDIA_ENV}")
