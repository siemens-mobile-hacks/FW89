# SPDX-License-Identifier: MIT
#
# services/powerd's pure parts (src/gauge.c, src/policy.c, with src/charge.c and src/amc.c) on simulated values, once per board
# with the board's battery curve from boardgen, with ASan and UBSan.
enable_language(C)

set(FW89_POWERD_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all
	-fno-omit-frame-pointer)

foreach(board el71 s75 s68 c81)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	execute_process(COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py"
		--board ${board} --out "${gen}" COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
		"${FW89_ROOT}/boards/${board}.toml")

	set(name test_powerd_${board})
	add_executable(${name} test_powerd.c "${FW89_ROOT}/services/powerd/src/gauge.c"
		"${FW89_ROOT}/services/powerd/src/sgold_gauge.c"
		"${FW89_ROOT}/services/powerd/src/cutoff.c"
		"${FW89_ROOT}/services/powerd/src/display.c" "${FW89_ROOT}/services/powerd/src/amc.c"
		"${FW89_ROOT}/services/powerd/src/charge.c" "${FW89_ROOT}/platform/power/charger_eval.c"
		"${FW89_ROOT}/services/powerd/src/policy.c" "${FW89_ROOT}/platform/power/battery.c"
		"${FW89_ROOT}/platform/power/light_battery.c"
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
	"${FW89_ROOT}/services/powerd/src/display.c" "${FW89_ROOT}/services/powerd/src/gauge.c"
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
add_executable(test_powerd_s66 test_s66.c "${FW89_ROOT}/services/powerd/src/sgold_gauge.c"
	"${FW89_ROOT}/platform/power/sgold_battery.c"
	"${FW89_ROOT}/platform/power/light_battery.c"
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
	"${FW89_ROOT}/lib/bus/include" "${FW89_ROOT}/lib/settings/include"
	"${FW89_ROOT}/lib/safefile/include")
target_compile_options(test_powerd_io PRIVATE -g -O1 -Wall -Wextra -Werror ${FW89_POWERD_SANITIZE})
target_link_options(test_powerd_io PRIVATE ${FW89_POWERD_SANITIZE})
target_link_libraries(test_powerd_io PRIVATE pthread)
add_test(NAME powerd.test_powerd_io COMMAND test_powerd_io)

foreach(name test_vibration test_vibration_sgold)
	add_executable(${name} test_vibration.c "${FW89_ROOT}/services/powerd/src/vibration.c"
		"${FW89_ROOT}/platform/power/vibra_curve.c")
	target_include_directories(${name} PRIVATE "${FW89_ROOT}/services/powerd/src"
		"${FW89_ROOT}/services/powerd/include" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/lib/bus/include")
	target_compile_options(${name} PRIVATE -Wall -Wextra -Werror -UNDEBUG ${FW89_POWERD_SANITIZE})
	target_link_options(${name} PRIVATE -Wl,--wrap=clock_gettime ${FW89_POWERD_SANITIZE})
	add_test(NAME powerd.${name} COMMAND ${name})
endforeach()
target_compile_definitions(test_vibration_sgold PRIVATE FW89_SGOLD_FULL)

add_executable(test_sgold_low test_sgold_low.c "${FW89_ROOT}/services/powerd/src/sgold_gauge.c"
	"${FW89_ROOT}/services/powerd/src/sgold_low.c"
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
add_executable(test_sleep_hangs test_sleep_hangs.c)
set_target_properties(test_sleep_hangs PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sleep_hangs PRIVATE "${FW89_ROOT}/services/powerd/src")
target_compile_options(test_sleep_hangs PRIVATE -g -O1 -Wall -Wextra -Werror ${FW89_POWERD_SANITIZE})
target_link_options(test_sleep_hangs PRIVATE ${FW89_POWERD_SANITIZE})
add_test(NAME powerd.test_sleep_hangs COMMAND test_sleep_hangs)
foreach(name test_power_use test_power_use_sgold)
	add_executable(${name} test_power_use.c "${FW89_ROOT}/services/powerd/src/power_use.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${FW89_ROOT}/platform/include" "${FW89_ROOT}/services/powerd/src")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Werror ${FW89_POWERD_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_POWERD_SANITIZE})
	add_test(NAME powerd.${name} COMMAND ${name})
endforeach()
target_compile_definitions(test_power_use_sgold PRIVATE FW89_SGOLD_FULL)

# powerd.c itself on a clock of the test's. The parts it never reaches are left out by the linker. Without
# ASan: the switch-off and its limit take turns with swapcontext().
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-el71")
set(services "${FW89_ROOT}/services")
foreach(t test_powerd_off test_powerd_charge)
	add_executable(${t} ${t}.c "${services}/powerd/src/gauge.c"
		"${services}/powerd/src/policy.c" "${services}/powerd/src/cutoff.c" "${services}/powerd/src/charge.c"
		"${services}/powerd/src/amc.c" "${services}/powerd/src/display.c" "${services}/powerd/src/off_limit.c"
		"${services}/powerd/src/fakes.c" "${services}/powerd/src/power_use.c"
		"${FW89_ROOT}/platform/power/charger_eval.c" "${FW89_ROOT}/platform/power/battery.c"
		"${FW89_ROOT}/platform/power/light_battery.c" "${FW89_ROOT}/lib/safefile/src/unfinished.c"
		"${gen}/board.c")
	set_target_properties(${t} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_compile_definitions(${t} PRIVATE _GNU_SOURCE FW89_TELEPHONY)
	target_include_directories(${t} PRIVATE "${gen}" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/platform/power" "${services}/powerd/include" "${services}/powerd/src"
		"${services}/audiod/include" "${services}/bluetooth/include" "${services}/storaged/include"
		"${services}/telephony/include" "${FW89_ROOT}/lib/bus/include" "${FW89_ROOT}/lib/safefile/include"
		"${FW89_ROOT}/lib/settings/include")
	target_compile_options(${t} PRIVATE -g -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections)
	target_link_options(${t} PRIVATE -Wl,--gc-sections -Wl,--wrap=clock_gettime)
	add_test(NAME powerd.${t} COMMAND ${t})
endforeach()
target_link_options(test_powerd_off PRIVATE -Wl,--wrap=usleep,--wrap=sync)

add_executable(test_crystal test_crystal.c)
set_target_properties(test_crystal PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_crystal PRIVATE "${FW89_ROOT}/services/powerd/src"
	"${FW89_ROOT}/services/telephony/include" "${FW89_ROOT}/third_party/siegsm/include"
	"${FW89_ROOT}/third_party/siegsm/platform/gsm-l1/sgold2")
target_compile_options(test_crystal PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
	${FW89_POWERD_SANITIZE})
target_link_options(test_crystal PRIVATE ${FW89_POWERD_SANITIZE})
add_test(NAME powerd.test_crystal COMMAND test_crystal)

add_executable(test_powerd_fakes test_fakes.c "${FW89_ROOT}/services/powerd/src/fakes.c")
set_target_properties(test_powerd_fakes PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_powerd_fakes PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/fakes-paths"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/services/powerd/include"
	"${FW89_ROOT}/services/powerd/src" "${FW89_ROOT}/lib/bus/include")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/fakes-paths/platform/paths.h"
	"#define FW89_VAR \"${CMAKE_CURRENT_BINARY_DIR}/fakes-var\"\n")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fakes-var")
target_compile_options(test_powerd_fakes PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_POWERD_SANITIZE})
target_link_options(test_powerd_fakes PRIVATE ${FW89_POWERD_SANITIZE})
add_test(NAME powerd.test_powerd_fakes COMMAND test_powerd_fakes)
