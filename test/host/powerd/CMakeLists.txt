# SPDX-License-Identifier: MIT
#
# services/powerd's pure parts (src/gauge.c, src/policy.c) on simulated values, once per board
# with the board's battery curve from boardgen, with ASan and UBSan.
enable_language(C)

set(FW89_POWERD_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all
	-fno-omit-frame-pointer)

foreach(board el71 s75 s68)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	execute_process(COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py"
		--board ${board} --out "${gen}" COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
		"${FW89_ROOT}/boards/${board}.toml")

	set(name test_powerd_${board})
	add_executable(${name} test_powerd.c "${FW89_ROOT}/services/powerd/src/gauge.c"
		"${FW89_ROOT}/services/powerd/src/policy.c" "${FW89_ROOT}/platform/power/battery.c"
		"${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/platform/power" "${FW89_ROOT}/services/powerd/include"
		"${FW89_ROOT}/services/powerd/src" "${FW89_ROOT}/lib/bus/include")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_POWERD_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_POWERD_SANITIZE})
	add_test(NAME powerd.${name} COMMAND ${name})
endforeach()
