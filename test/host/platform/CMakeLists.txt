# SPDX-License-Identifier: MIT
#
# platform/input's state machine and names, the pure parts of platform/dsp and its manager's hang
# recovery over a fake DSP, platform/power's pure parts,
# platform/power's charger with hal/pmic on simulated registers, platform/sd's register
# decoding and its SD/MMC protocol on a scripted card, and platform/accessory's line codes, on the host, with ASan and UBSan, once per
# board against boardgen's board.h (generated here at configure time).
enable_language(C)

set(FW89_PLATFORM_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all
	-fno-omit-frame-pointer)

foreach(board el71 s75)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	get_property(before DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
	execute_process(COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py"
		--board ${board} --out "${gen}" COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
		"${FW89_ROOT}/boards/${board}.toml")

	set(name test_input_${board})
	add_executable(${name} test_input.c
		"${FW89_ROOT}/platform/input/input_core.c" "${FW89_ROOT}/platform/input/names.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/input")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_dsp_${board})
	add_executable(${name} test_dsp.c "${FW89_ROOT}/platform/dsp/sha256.c"
		"${FW89_ROOT}/platform/dsp/stream.c" "${FW89_ROOT}/platform/dsp/personality.c"
		"${FW89_ROOT}/platform/dsp/manager.c" "${FW89_ROOT}/platform/dsp/flac.c"
		"${FW89_ROOT}/platform/dsp/synth.c" "${FW89_ROOT}/platform/dsp/fir.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/dsp"
		"${CMAKE_CURRENT_SOURCE_DIR}/fake_dsp")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE} -Wl,--wrap=dsp_stream_accepted)
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_rf_power_${board})
	add_executable(${name} "${FW89_ROOT}/third_party/siegsm/test/host/platform/test_rf_power.c"
		"${FW89_ROOT}/third_party/siegsm/hal/src/rf/rf.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/third_party/siegsm/hal/include")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_accessory_${board})
	add_executable(${name} test_accessory.c "${FW89_ROOT}/platform/accessory/accessory.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	# hal/pmic and the charger on simulated PMIC registers and a hand-stepped charge tick
	# (doc/hw/charging.md).
	set(name test_charger_${board})
	add_executable(${name} test_charger.c fake_charge_tick.c "${FW89_ROOT}/hal/src/pmic/pmic.c"
		"${FW89_ROOT}/hal/src/pmic/pmic_type.c"
		"${FW89_ROOT}/platform/power/charger.c" "${FW89_ROOT}/platform/power/charger_eval.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/third_party/bsp/lib/gen"
		"${FW89_ROOT}/third_party/bsp/lib")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_panel_detect_${board})
	add_executable(${name} test_panel_detect.c "${FW89_ROOT}/platform/display/panel_detect.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/display")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_display_${board})
	add_executable(${name} test_display.c "${FW89_ROOT}/platform/display/display.c"
		"${FW89_ROOT}/platform/display/s75_panels.c"
		"${FW89_ROOT}/platform/display/panel_detect.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/display")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})
	if(board STREQUAL "s75")
		add_test(NAME platform.${name}_pcf8882 COMMAND ${name} pcf8882)
		add_test(NAME platform.${name}_lr38826a COMMAND ${name} lr38826a)
	endif()
	if(board STREQUAL "el71")
		add_test(NAME platform.${name}_pd161971a COMMAND ${name} pd161971a)
		set(name test_pd161971a)
		add_executable(${name} test_pd161971a.c "${FW89_ROOT}/platform/display/pd161971a.c")
		set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
		target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
			"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/display")
		target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
			${FW89_PLATFORM_SANITIZE})
		target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
		add_test(NAME platform.${name} COMMAND ${name})
	endif()

	set(name test_pmic_info_${board})
	add_executable(${name} test_pmic_info.c "${FW89_ROOT}/platform/pmic/pmic_info.c"
		"${FW89_ROOT}/hal/src/pmic/pmic_type.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	# platform/sd on a scripted SD or MMC card (fake_card.c).
	set(name test_sd_card_${board})
	add_executable(${name} test_sd_card.c fake_card.c "${FW89_ROOT}/platform/sd/sd.c"
		"${FW89_ROOT}/platform/sd/sd_regs.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	# platform/sd on the S66 host (hal/src/mmci/s1d13716_mmc.c) and a fake S1D13716 with a card.
	set(name test_sd_s66_${board})
	add_executable(${name} test_sd_s66.c "${FW89_ROOT}/platform/sd/sd.c"
		"${FW89_ROOT}/platform/sd/sd_regs.c" "${FW89_ROOT}/hal/src/mmci/s1d13716_mmc.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/hal/src/mmci")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_power_${board})
	string(TOUPPER ${board} BOARD)
	add_executable(${name} test_power.c "${FW89_ROOT}/platform/power/eelite.c"
		"${FW89_ROOT}/platform/power/battery.c" "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/platform/power")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_temperature_${board})
	add_executable(${name} test_temperature.c "${FW89_ROOT}/platform/power/temperature.c"
		"${FW89_ROOT}/platform/power/eelite.c" "${FW89_ROOT}/platform/dsp/sha256.c"
		"${SIEGSM}/platform/gsm-l1/l1_txpwr.c" "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/power" "${SIEGSM}/platform/gsm-l1"
		"${SIEGSM}/hal/include" "${FW89_ROOT}/test/host/lib")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_l1_afc_${board})
	add_executable(${name} "${SIEGSM}/test/host/platform/test_l1_afc.c" "${SIEGSM}/platform/gsm-l1/l1_afc_cal.c"
		"${FW89_ROOT}/platform/power/eelite.c" "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/platform/power" "${SIEGSM}/platform/gsm-l1"
		"${SIEGSM}/hal/include" "${FW89_ROOT}/test/host/lib")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_l1_modu_${board})
	add_executable(${name} "${SIEGSM}/test/host/platform/test_l1_modu.c"
		"${SIEGSM}/platform/gsm-l1/l1_modu_cal.c" "${FW89_ROOT}/platform/power/eelite.c" "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/platform/power" "${SIEGSM}/platform/gsm-l1"
		"${SIEGSM}/hal/include" "${FW89_ROOT}/test/host/lib")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_l1_agc_${board})
	add_executable(${name} "${SIEGSM}/test/host/platform/test_l1_agc.c" "${SIEGSM}/platform/gsm-l1/l1_agc_cal.c"
		"${SIEGSM}/platform/gsm-l1/l1_txpwr.c"
		"${FW89_ROOT}/platform/power/eelite.c" "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/power" "${SIEGSM}/platform/gsm-l1"
		"${SIEGSM}/hal/include" "${FW89_ROOT}/test/host/lib")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})
	fw89_host_board_sources("${gen}" "${before}")
endforeach()

# platform/sd's register decoding has no board dependency: built once.
add_executable(test_sd test_sd.c "${FW89_ROOT}/platform/sd/sd_regs.c")
set_target_properties(test_sd PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sd PRIVATE "${FW89_ROOT}/platform/include")
target_compile_options(test_sd PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_sd PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_sd COMMAND test_sd)

# platform/audio's script interpreter on synthetic scripts (doc/hw/audio-scripts.md): its limits;
# test/host/tools/test_route_script.py compares it with tools/audio_scripts.py.
add_executable(test_route_script test_route_script.c "${FW89_ROOT}/platform/audio/route_script.c")
set_target_properties(test_route_script PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_route_script PRIVATE "${FW89_ROOT}/platform/audio")
target_compile_options(test_route_script PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_route_script PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_route_script COMMAND test_route_script)

# platform/cpu's governor policy (D70): no board dependency, built once.
add_executable(test_cpu test_cpu.c "${FW89_ROOT}/platform/cpu/cpu_policy.c")
set_target_properties(test_cpu PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_cpu PRIVATE "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/platform/cpu")
target_compile_options(test_cpu PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_cpu PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_cpu COMMAND test_cpu)

# platform/imei's decoding of the OTP bytes (doc/hw/imei.md): no board dependency, built once.
add_executable(test_imei test_imei.c "${FW89_ROOT}/platform/imei/imei_decode.c")
set_target_properties(test_imei PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_imei PRIVATE "${FW89_ROOT}/platform/include")
target_compile_options(test_imei PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_imei PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_imei COMMAND test_imei)

# platform/sim's PPS rules, the stock's (doc/hw/sim.md fact 24): no board dependency, built once.
add_executable(test_sim_pps "${SIEGSM}/test/host/platform/test_sim_pps.c" "${SIEGSM}/platform/sim/pps.c")
set_target_properties(test_sim_pps PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sim_pps PRIVATE "${SIEGSM}/hal/include"
	"${SIEGSM}/platform/sim")
target_compile_options(test_sim_pps PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_sim_pps PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_sim_pps COMMAND test_sim_pps)

# The DSP FLAC decoder's committed header matches dsp/flac/flac.asm (dsp/flac/gen.py); skipped
# without the Teakra tools (dsp/tools/build-teakra.sh).
add_test(NAME dsp.flac_code_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/dsp/flac/gen.py" --check)
set_tests_properties(dsp.flac_code_check PROPERTIES SKIP_RETURN_CODE 77)

add_executable(test_watchdog test_watchdog.c "${FW89_ROOT}/platform/watchdog/watchdog.c")
set_target_properties(test_watchdog PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_watchdog PRIVATE "${FW89_ROOT}/platform/include" "${FW89_ROOT}/hal/include")
target_compile_options(test_watchdog PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_watchdog PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.watchdog_race COMMAND test_watchdog race)
add_test(NAME platform.watchdog_shutdown COMMAND test_watchdog shutdown)
add_test(NAME platform.watchdog_long COMMAND test_watchdog long)

add_executable(test_blit test_blit.c "${FW89_ROOT}/platform/display/blit.c")
set_target_properties(test_blit PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_blit PRIVATE "${FW89_ROOT}/platform/include" "${FW89_ROOT}/hal/include")
target_compile_options(test_blit PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_blit PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.blit COMMAND test_blit)

# Link the production transmit step with a recording DSP. Drop the unrelated receive paths.
add_executable(test_l1_camp_tx "${SIEGSM}/test/host/platform/test_l1_camp_tx.c"
	"${SIEGSM}/platform/gsm-l1/l1_camp.c" "${SIEGSM}/platform/gsm-l1/l1_tch.c"
	"${SIEGSM}/platform/gsm-l1/l1_txpower.c"
	"${SIEGSM}/platform/gsm-l1/l1_txpwr.c")
set_target_properties(test_l1_camp_tx PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_l1_camp_tx PRIVATE "${FW89_ROOT}/platform/power"
	"${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include"
	"${SIEGSM}/platform/gsm-l1" "${SIEGSM}/platform/include" "${SIEGSM}/hal/include")
target_compile_options(test_l1_camp_tx PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	-ffunction-sections ${FW89_PLATFORM_SANITIZE})
target_link_options(test_l1_camp_tx PRIVATE -Wl,--gc-sections ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_l1_camp_tx COMMAND test_l1_camp_tx)

add_executable(test_l1_scan "${SIEGSM}/test/host/platform/test_l1_scan.c"
	"${SIEGSM}/platform/gsm-l1/l1_sync.c")
target_compile_features(test_l1_scan PRIVATE c_std_17)
target_include_directories(test_l1_scan PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include" "${SIEGSM}/platform/gsm-l1"
	"${SIEGSM}/platform/include" "${SIEGSM}/hal/include")
target_compile_options(test_l1_scan PRIVATE -g -O1 -Wall -Wextra -Werror -UNDEBUG
	-ffunction-sections -fdata-sections ${FW89_PLATFORM_SANITIZE})
target_link_options(test_l1_scan PRIVATE -Wl,--gc-sections ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_l1_scan COMMAND test_l1_scan)

add_executable(test_l1_pdch "${SIEGSM}/test/host/platform/test_l1_pdch.c"
	"${SIEGSM}/platform/gsm-l1/l1_dsp.c")
add_executable(test_l1_pdch_switch "${SIEGSM}/test/host/platform/test_l1_pdch_switch.c"
	"${SIEGSM}/platform/gsm-l1/l1_pdch.c")
foreach(test IN ITEMS test_l1_pdch test_l1_pdch_switch)
	target_compile_features(${test} PRIVATE c_std_17)
	target_include_directories(${test} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
		"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include" "${SIEGSM}/platform/gsm-l1"
		"${SIEGSM}/platform/include" "${SIEGSM}/hal/include")
	target_compile_options(${test} PRIVATE -g -O1 -Wall -Wextra -Werror -UNDEBUG
		-ffunction-sections -fdata-sections ${FW89_PLATFORM_SANITIZE})
	target_link_options(${test} PRIVATE -Wl,--gc-sections ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${test} COMMAND ${test})
endforeach()

add_executable(test_l1_tch "${SIEGSM}/test/host/platform/test_l1_tch.c"
	"${SIEGSM}/platform/gsm-l1/l1_tch.c" "${SIEGSM}/platform/gsm-l1/l1_sched.c"
	"${SIEGSM}/platform/gsm-l1/l1_txpower.c" "${SIEGSM}/platform/gsm-l1/l1_txpwr.c")
target_compile_features(test_l1_tch PRIVATE c_std_17)
target_include_directories(test_l1_tch PRIVATE "${FW89_ROOT}/platform/power"
	"${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include" "${SIEGSM}/platform/gsm-l1"
	"${SIEGSM}/platform/include" "${SIEGSM}/hal/include")
target_compile_options(test_l1_tch PRIVATE -g -O1 -Wall -Wextra -Werror -UNDEBUG
	-ffunction-sections -fdata-sections ${FW89_PLATFORM_SANITIZE})
target_link_options(test_l1_tch PRIVATE -Wl,--gc-sections ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_l1_tch COMMAND test_l1_tch)

# platform/logs's ring and its text (D101): stamps, loss after an overrun, resync, the CRC.
add_executable(test_logring test_logring.c "${FW89_ROOT}/platform/logs/logring.c")
set_target_properties(test_logring PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_logring PRIVATE "${FW89_ROOT}/platform/include")
target_compile_options(test_logring PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_logring PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_logring COMMAND test_logring)

# The crash log in EXIT (platform/exitlog.h, D101) over siesexit, checked by its stock model.
set(SIESEXIT "${FW89_ROOT}/third_party/siesexit")
add_executable(test_exitlog test_exitlog.c "${FW89_ROOT}/platform/logs/exitlog.c"
	"${SIESEXIT}/src/siesexit.c" "${SIESEXIT}/tests/stock_model.c")
set_target_properties(test_exitlog PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_exitlog PRIVATE "${FW89_ROOT}/platform/include"
	"${SIESEXIT}/include" "${SIESEXIT}/tests")
target_compile_options(test_exitlog PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_exitlog PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_exitlog COMMAND test_exitlog)

add_test(NAME dsp.mp3_code_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/dsp/mp3/gen.py" --check)
set_tests_properties(dsp.mp3_code_check PROPERTIES SKIP_RETURN_CODE 77)
# The MP3 synthesis program in Teakra against its C model, with the Teakra library that
# dsp/tools/build-teakra.sh builds; left out without it.
set(_teakra "${FW89_ROOT}/build/teakra")
if(EXISTS "${_teakra}/cmake/src/libteakra.a" AND EXISTS "${_teakra}/src/src/teakra_c.cpp")
	enable_language(CXX)
	add_executable(test_mp3_teakra test_mp3_teakra.c
		"${FW89_ROOT}/services/audiod/decoder/src/mp3_synth.c" "${_teakra}/src/src/teakra_c.cpp")
	set_target_properties(test_mp3_teakra PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
		CXX_STANDARD 17 LINKER_LANGUAGE CXX)
	set_source_files_properties(test_mp3_teakra.c
		"${FW89_ROOT}/services/audiod/decoder/src/mp3_synth.c" PROPERTIES
		COMPILE_OPTIONS "-Wall;-Wextra;-Wpedantic;-Wshadow;-Werror")
	target_include_directories(test_mp3_teakra PRIVATE "${_teakra}/src/include"
		"${FW89_ROOT}/services/audiod/decoder/include" "${FW89_ROOT}/platform/dsp")
	target_compile_options(test_mp3_teakra PRIVATE -O2)
	target_link_libraries(test_mp3_teakra PRIVATE "${_teakra}/cmake/src/libteakra.a")
	add_test(NAME dsp.mp3_teakra COMMAND sh -c
		"\"$1\" \"$2\" --check --container \"$3\" && \"$4\" \"$3\" 400" sh "${FW89_PYTHON}"
		"${FW89_ROOT}/dsp/mp3/gen.py" "${CMAKE_CURRENT_BINARY_DIR}/mp3-dsp.bin"
		$<TARGET_FILE:test_mp3_teakra>)
	set_tests_properties(dsp.mp3_teakra PROPERTIES TIMEOUT 600)
	# The AAC program the same way, on MP3's worker, with the jobs of real streams too
	# (aac-jobs.dump, written by aac_jobs.py from test/fixtures/audio's AAC fixtures).
	add_executable(test_aac_teakra test_aac_teakra.c
		"${FW89_ROOT}/services/audiod/decoder/src/aac_synth.c" "${_teakra}/src/src/teakra_c.cpp")
	set_target_properties(test_aac_teakra PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
		CXX_STANDARD 17 LINKER_LANGUAGE CXX)
	set_source_files_properties(test_aac_teakra.c
		"${FW89_ROOT}/services/audiod/decoder/src/aac_synth.c" PROPERTIES
		COMPILE_OPTIONS "-Wall;-Wextra;-Wpedantic;-Wshadow;-Werror")
	target_include_directories(test_aac_teakra PRIVATE "${_teakra}/src/include"
		"${FW89_ROOT}/services/audiod/decoder/include" "${FW89_ROOT}/services/audiod/decoder/src"
		"${FW89_ROOT}/platform/dsp")
	target_compile_options(test_aac_teakra PRIVATE -O2)
	target_link_libraries(test_aac_teakra PRIVATE "${_teakra}/cmake/src/libteakra.a")
	add_test(NAME dsp.aac_teakra COMMAND sh -c
		"\"$1\" \"$2\" --check --container \"$3\" && \"$4\" \"$3\" 300 \"$5\"" sh "${FW89_PYTHON}"
		"${FW89_ROOT}/dsp/aac/gen.py" "${CMAKE_CURRENT_BINARY_DIR}/aac-dsp.bin"
		$<TARGET_FILE:test_aac_teakra> "${CMAKE_CURRENT_SOURCE_DIR}/aac-jobs.dump")
	set_tests_properties(dsp.aac_teakra PROPERTIES TIMEOUT 900)
endif()
add_test(NAME dsp.aac_code_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/dsp/aac/gen.py" --check)
set_tests_properties(dsp.aac_code_check PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME dsp.fir_code_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/dsp/fir/gen.py" --check)
set_tests_properties(dsp.fir_code_check PROPERTIES SKIP_RETURN_CODE 77)
