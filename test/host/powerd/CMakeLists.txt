# SPDX-License-Identifier: MIT
#
# services/powerd's pure parts (src/gauge.c, src/policy.c, with src/charge.c and src/amc.c) on simulated values, once per board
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
		"${FW89_ROOT}/services/powerd/src/cutoff.c"
		"${FW89_ROOT}/services/powerd/src/display.c" "${FW89_ROOT}/services/powerd/src/amc.c"
		"${FW89_ROOT}/services/powerd/src/charge.c" "${FW89_ROOT}/platform/power/charger_eval.c"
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

add_executable(test_charge test_charge.c "${FW89_ROOT}/services/powerd/src/charge.c"
	"${FW89_ROOT}/services/powerd/src/amc.c"
	"${FW89_ROOT}/platform/power/charger_eval.c")
set_target_properties(test_charge PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_charge PRIVATE "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/services/powerd/include" "${FW89_ROOT}/services/powerd/src"
	"${FW89_ROOT}/lib/bus/include")
target_compile_options(test_charge PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_POWERD_SANITIZE})
target_link_options(test_charge PRIVATE ${FW89_POWERD_SANITIZE})
add_test(NAME powerd.test_charge COMMAND test_charge)

set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-s66")
execute_process(COMMAND "${FW89_PYTHON}" -c
	"import boardgen, pathlib, sys; boardgen.r65_files(pathlib.Path(sys.argv[1]), shell=True, full=True)"
	"${gen}" WORKING_DIRECTORY "${FW89_ROOT}/tools/boardgen" COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_powerd_s66 test_s66.c "${FW89_ROOT}/platform/power/sgold_battery.c"
	"${FW89_ROOT}/platform/power/temperature.c" "${FW89_ROOT}/platform/dsp/sha256.c")
set_target_properties(test_powerd_s66 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_powerd_s66 PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/power" "${FW89_ROOT}/services/powerd/src"
	"${CMAKE_CURRENT_SOURCE_DIR}/sgold_ntc")
target_compile_options(test_powerd_s66 PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_POWERD_SANITIZE})
target_link_options(test_powerd_s66 PRIVATE ${FW89_POWERD_SANITIZE})
add_test(NAME powerd.test_powerd_s66 COMMAND test_powerd_s66)

add_executable(test_powerd_io test_io.c)
set_target_properties(test_powerd_io PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_powerd_io PRIVATE _GNU_SOURCE)
target_include_directories(test_powerd_io PRIVATE "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/services/mediad/include"
	"${FW89_ROOT}/services/powerd/include" "${FW89_ROOT}/services/powerd/src"
	"${FW89_ROOT}/lib/bus/include" "${FW89_ROOT}/lib/settings/include")
target_compile_options(test_powerd_io PRIVATE -g -O1 -Wall -Wextra -Werror ${FW89_POWERD_SANITIZE})
target_link_options(test_powerd_io PRIVATE ${FW89_POWERD_SANITIZE})
target_link_libraries(test_powerd_io PRIVATE pthread)
add_test(NAME powerd.test_powerd_io COMMAND test_powerd_io)

add_executable(test_vibration test_vibration.c "${FW89_ROOT}/services/powerd/src/vibration.c"
	"${FW89_ROOT}/platform/power/vibra_curve.c")
target_include_directories(test_vibration PRIVATE "${FW89_ROOT}/services/powerd/src"
	"${FW89_ROOT}/platform/include")
target_compile_options(test_vibration PRIVATE -Wall -Wextra -Werror -UNDEBUG ${FW89_POWERD_SANITIZE})
target_link_options(test_vibration PRIVATE -Wl,--wrap=clock_gettime ${FW89_POWERD_SANITIZE})
add_test(NAME powerd.test_vibration COMMAND test_vibration)

add_executable(test_sgold_low test_sgold_low.c "${FW89_ROOT}/services/powerd/src/sgold_low.c"
	"${FW89_ROOT}/services/powerd/src/policy.c" "${FW89_ROOT}/services/powerd/src/gauge.c"
	"${FW89_ROOT}/services/powerd/src/charge.c" "${FW89_ROOT}/platform/power/charger_eval.c")
set_target_properties(test_sgold_low PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sgold_low PRIVATE "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/services/powerd/include" "${FW89_ROOT}/services/powerd/src"
	"${FW89_ROOT}/lib/bus/include")
target_compile_options(test_sgold_low PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
	${FW89_POWERD_SANITIZE})
target_link_options(test_sgold_low PRIVATE ${FW89_POWERD_SANITIZE})
add_test(NAME powerd.test_sgold_low COMMAND test_sgold_low)

add_executable(test_off_limit test_off_limit.c "${FW89_ROOT}/services/powerd/src/off_limit.c")
set_target_properties(test_off_limit PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_off_limit PRIVATE _GNU_SOURCE OFF_LIMIT_STEP_MS=20u)
target_include_directories(test_off_limit PRIVATE "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/services/powerd/include" "${FW89_ROOT}/services/powerd/src"
	"${FW89_ROOT}/lib/bus/include")
target_compile_options(test_off_limit PRIVATE -g -O1 -Wall -Wextra -Werror ${FW89_POWERD_SANITIZE})
target_link_options(test_off_limit PRIVATE ${FW89_POWERD_SANITIZE})
target_link_libraries(test_off_limit PRIVATE pthread)
add_test(NAME powerd.test_off_limit COMMAND test_off_limit)
