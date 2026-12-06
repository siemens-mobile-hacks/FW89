# SPDX-License-Identifier: MIT
#
# platform/flashmap on the host with a RAM model of hal/cfi, once per board: boardgen writes each
# board's board.h and board.c into the build directory.
enable_language(C)

set(FW89_FLASHMAP_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all
	-fno-omit-frame-pointer)

foreach(board el71 s75)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	add_custom_command(OUTPUT "${gen}/board.h" "${gen}/board.c"
		COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py" --board ${board}
			--out "${gen}"
		DEPENDS "${FW89_ROOT}/boards/${board}.toml" "${FW89_ROOT}/tools/boardgen/boardgen.py"
			"${FW89_ROOT}/tools/boardgen/emit.py" "${FW89_ROOT}/tools/boardgen/overlay.py"
		VERBATIM)
	add_executable(test_flashmap_${board} test_flashmap.c fake_cfi.c
		"${FW89_ROOT}/platform/src/flashmap/flashmap.c" "${gen}/board.c")
	set_target_properties(test_flashmap_${board} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(test_flashmap_${board} PRIVATE "${gen}"
		"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include")
	target_compile_definitions(test_flashmap_${board} PRIVATE
		"FW89_BOARD_NAME_STR=\"${board}\"")
	target_compile_options(test_flashmap_${board} PRIVATE -g -O1 -Wall -Wextra -Werror
		-include "${CMAKE_CURRENT_SOURCE_DIR}/fake_cfi.h" ${FW89_FLASHMAP_SANITIZE})
	target_link_options(test_flashmap_${board} PRIVATE ${FW89_FLASHMAP_SANITIZE})
	add_test(NAME flashmap.${board} COMMAND test_flashmap_${board})
endforeach()
