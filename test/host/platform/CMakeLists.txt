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

# The stock EEPROM format (third_party/sieeeprom): eelite.c reads with it, eefull_write.c writes.
set(SIEEEPROM "${FW89_ROOT}/third_party/sieeeprom")
set(EELITE_SRCS "${FW89_ROOT}/platform/power/eelite.c" "${SIEEEPROM}/src/sieeeprom.c")
include_directories("${SIEEEPROM}/include")

foreach(board el71 s75 c81)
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

	if(board STREQUAL "el71")
		add_executable(test_slider test_slider.c "${FW89_ROOT}/platform/input/input.c"
			"${FW89_ROOT}/platform/input/input_core.c")
		set_target_properties(test_slider PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
		target_include_directories(test_slider PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
			"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/input")
		target_compile_options(test_slider PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
			${FW89_PLATFORM_SANITIZE})
		target_link_options(test_slider PRIVATE ${FW89_PLATFORM_SANITIZE})
		add_test(NAME platform.test_slider COMMAND test_slider)
	endif()

	set(name test_dsp_${board})
	add_executable(${name} test_dsp.c "${FW89_ROOT}/platform/dsp/sha256.c"
		"${FW89_ROOT}/platform/dsp/stream.c" "${FW89_ROOT}/platform/dsp/personality.c"
		"${FW89_ROOT}/platform/dsp/manager.c" "${FW89_ROOT}/platform/dsp/hang.c" "${FW89_ROOT}/platform/dsp/pcm.c"
		"${FW89_ROOT}/platform/dsp/flac.c" "${FW89_ROOT}/platform/dsp/mic.c"
		"${FW89_ROOT}/platform/dsp/mic_pcm.c"
		"${FW89_ROOT}/platform/dsp/synth.c" "${FW89_ROOT}/platform/dsp/fir.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/dsp"
		"${CMAKE_CURRENT_SOURCE_DIR}/fake_dsp")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE} -Wl,--wrap=dsp_stream_accepted)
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
	add_executable(${name} test_charger.c fake_charge_tick.c "${FW89_ROOT}/hal/src/pmic/pmic.c" "${FW89_ROOT}/hal/src/pmic/pmic_common.c"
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
	add_test(NAME platform.${name}_start COMMAND ${name} start)
	add_test(NAME platform.${name}_foreign COMMAND ${name} foreign)
	add_test(NAME platform.${name}_no_interrupt COMMAND ${name} no-interrupt)
	add_test(NAME platform.${name}_no_thread COMMAND ${name} no-thread)
	add_test(NAME platform.${name}_alarm COMMAND ${name} alarm)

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
		"${FW89_ROOT}/platform/pmic/turnoff.c"
		"${FW89_ROOT}/hal/src/pmic/pmic_type.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	if(board STREQUAL "el71")
		add_executable(test_pmic_info_sgold test_pmic_info_sgold.c
			"${FW89_ROOT}/platform/pmic/pmic_info.c" "${FW89_ROOT}/platform/pmic/turnoff.c"
			"${FW89_ROOT}/hal/src/pmic/sgold_pmic.c" "${FW89_ROOT}/hal/src/pmic/pmic_common.c"
			"${FW89_ROOT}/platform/power/charger_eval.c" "${gen}/board.c")
		set_target_properties(test_pmic_info_sgold PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
		target_include_directories(test_pmic_info_sgold PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
			"${FW89_ROOT}/platform/include" "${FW89_ROOT}/third_party/bsp/lib/gen"
			"${FW89_ROOT}/third_party/bsp/lib")
		target_compile_options(test_pmic_info_sgold PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow
			-Werror ${FW89_PLATFORM_SANITIZE})
		target_link_options(test_pmic_info_sgold PRIVATE ${FW89_PLATFORM_SANITIZE})
		add_test(NAME platform.test_pmic_info_sgold COMMAND test_pmic_info_sgold)
	endif()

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

	set(name test_power_${board})
	string(TOUPPER ${board} BOARD)
	add_executable(${name} test_power.c ${EELITE_SRCS}
		"${FW89_ROOT}/platform/power/battery.c" "${FW89_ROOT}/platform/dsp/sha256.c" "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/platform/power")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_stock_zone_${board})
	add_executable(${name} test_stock_zone.c ${EELITE_SRCS} "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/power")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_temperature_${board})
	add_executable(${name} test_temperature.c "${FW89_ROOT}/platform/power/temperature.c"
		${EELITE_SRCS} "${FW89_ROOT}/platform/dsp/sha256.c"
		"${SIEGSM}/platform/gsm-l1/l1_txpwr.c"
		"${SIEGSM}/platform/gsm-l1/l1_agc_bands.c" "${SIEGSM}/platform/gsm-l1/sgold2/l1_txpwr_cal.c" "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/power" "${SIEGSM}/platform/gsm-l1"
		"${SIEGSM}/platform/gsm-l1/sgold2"
		"${SIEGSM}/include" "${FW89_ROOT}/test/host/lib")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	# The transceiver from the calibration (platform/gsm/rf_detect.c, D130); the E71 shares the
	# EL71's regions.
	set(name test_rf_detect_${board})
	add_executable(${name} test_rf_detect.c "${FW89_ROOT}/platform/gsm/rf_detect.c"
		${EELITE_SRCS} "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/power"
		"${FW89_ROOT}/platform/gsm" "${FW89_ROOT}/test/host/lib")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	if(board STREQUAL "el71")
		target_compile_definitions(${name} PRIVATE FULLFLASH_BRIGHT_VAR="FW89_FULLFLASH_E71")
	endif()
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_l1_afc_${board})
	add_executable(${name} test_l1_afc.c "${SIEGSM}/platform/gsm-l1/sgold2/l1_afc_cal.c"
		"${SIEGSM}/platform/gsm-l1/sgold2/l1_afc_track.c" "${SIEGSM}/platform/gsm-l1/sgold2/l1_afc_learn.c"
		"${SIEGSM}/platform/gsm-l1/l1_timing.c"
		${EELITE_SRCS} "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/platform/power" "${SIEGSM}/platform/gsm-l1"
		"${SIEGSM}/platform/gsm-l1/sgold2"
		"${SIEGSM}/include" "${FW89_ROOT}/test/host/lib")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	if(board STREQUAL "el71")
		# FW89_AFC_PHONE_EL71: a real EL71's fullflash whose log the test checks (never committed)
		target_compile_definitions(${name} PRIVATE FULLFLASH_BRIGHT_VAR="FW89_FULLFLASH_E71"
			PHONE_VAR="FW89_AFC_PHONE_EL71")
	endif()
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_l1_modu_${board})
	add_executable(${name} test_l1_modu.c
		"${SIEGSM}/platform/gsm-l1/l1_modu_cal.c" ${EELITE_SRCS} "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/platform/power" "${SIEGSM}/platform/gsm-l1"
		"${SIEGSM}/platform/gsm-l1/sgold2"
		"${SIEGSM}/include" "${FW89_ROOT}/test/host/lib")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	fw89_host_board_sources("${gen}" "${before}")
endforeach()

foreach(board el71 s75 c81 s68 e71)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	get_property(before DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
	if(board STREQUAL "s68" OR board STREQUAL "e71")
		execute_process(COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py"
			--board ${board} --out "${gen}" COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
		set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
			"${FW89_ROOT}/boards/${board}.toml")
	endif()
	string(TOUPPER "${board}" BOARD)
	set(name test_rf_power_${board})
	add_executable(${name} test_rf_power.c "${FW89_ROOT}/hal/src/rf/rf.c"
		"${FW89_ROOT}/hal/src/rf/rf_bright.c" "${FW89_ROOT}/hal/src/rf/rf_channels.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})

	set(name test_l1_agc_${board})
	add_executable(${name} test_l1_agc.c "${SIEGSM}/platform/gsm-l1/sgold2/l1_agc_cal.c"
		"${SIEGSM}/platform/gsm-l1/l1_txpwr.c"
		"${SIEGSM}/platform/gsm-l1/l1_agc_bands.c" "${SIEGSM}/platform/gsm-l1/sgold2/l1_txpwr_cal.c"
		${EELITE_SRCS} "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/power" "${SIEGSM}/platform/gsm-l1"
		"${SIEGSM}/platform/gsm-l1/sgold2"
		"${SIEGSM}/include" "${FW89_ROOT}/test/host/lib")
	target_compile_definitions(${name} PRIVATE FULLFLASH_VAR="FW89_FULLFLASH_${BOARD}")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${name} COMMAND ${name})
	fw89_host_board_sources("${gen}" "${before}")
endforeach()

# platform/sd on the display bridge's card host (hal/src/mmci/s1d13716_mmc.c, hal/src/dif/sgold_bridge.c)
# and a fake bridge with a card, for each phone with a slot.
set(sgold_gen "${CMAKE_CURRENT_BINARY_DIR}/gen-image-sgold")
execute_process(COMMAND "${FW89_PYTHON}" -c
	"import sys, pathlib; sys.path.insert(0, '${FW89_ROOT}/tools/boardgen'); import boardgen; boardgen.r65_files(pathlib.Path('${sgold_gen}'), shell=True, full=True)"
	COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
add_executable(test_sd_s66 test_sd_s66.c "${FW89_ROOT}/platform/sd/sd.c"
	"${FW89_ROOT}/platform/sd/sd_regs.c" "${FW89_ROOT}/hal/src/mmci/s1d13716_mmc.c"
	"${FW89_ROOT}/hal/src/dif/sgold_bridge.c" "${sgold_gen}/board.c")
set_target_properties(test_sd_s66 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sd_s66 PRIVATE "${sgold_gen}" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/hal/src/mmci")
target_compile_options(test_sd_s66 PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_compile_definitions(test_sd_s66 PRIVATE FW89_SGOLD_FULL
	SEQUENCES="${CMAKE_CURRENT_SOURCE_DIR}/sgold_card.seq")
target_link_options(test_sd_s66 PRIVATE ${FW89_PLATFORM_SANITIZE})
foreach(board s66 s65 sp65 cx75 m75)
	add_test(NAME platform.test_sd_s66_${board} COMMAND test_sd_s66 ${board})
endforeach()
add_test(NAME platform.test_sd_s66_dead_line COMMAND test_sd_s66 s66 dead-line)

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
target_include_directories(test_route_script PRIVATE "${FW89_ROOT}/platform/audio"
	"${FW89_ROOT}/platform/include")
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
add_executable(test_cpu_sgold_radio test_cpu_sgold_radio.c "${FW89_ROOT}/platform/cpu/cpu_policy.c")
set_target_properties(test_cpu_sgold_radio PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_cpu_sgold_radio PRIVATE FW89_SGOLD_FULL)
target_include_directories(test_cpu_sgold_radio PRIVATE "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/platform/cpu")
target_compile_options(test_cpu_sgold_radio PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_cpu_sgold_radio PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_cpu_sgold_radio COMMAND test_cpu_sgold_radio)
add_executable(test_cpu_start test_cpu_start.c "${FW89_ROOT}/platform/cpu/cpu.c"
	"${FW89_ROOT}/platform/cpu/cpu_policy.c")
set_target_properties(test_cpu_start PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_cpu_start PRIVATE _GNU_SOURCE CPU_SCCU_SLEEP)
target_include_directories(test_cpu_start PRIVATE "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/platform/cpu" "${FW89_ROOT}/hal/include")
target_compile_options(test_cpu_start PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_cpu_start PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_cpu_start COMMAND test_cpu_start)
add_executable(test_cpu_sgold test_cpu_sgold.c "${FW89_ROOT}/platform/cpu/cpu.c"
	"${FW89_ROOT}/platform/cpu/cpu_policy.c")
set_target_properties(test_cpu_sgold PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_cpu_sgold PRIVATE _GNU_SOURCE FW89_SGOLD_FULL)
target_include_directories(test_cpu_sgold PRIVATE "${CMAKE_BINARY_DIR}/flashmap/gen-sgold"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/cpu" "${FW89_ROOT}/hal/include")
target_compile_options(test_cpu_sgold PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_cpu_sgold PRIVATE ${FW89_PLATFORM_SANITIZE})
foreach(way ok abandoned slow long hung step itcm checked)
	add_test(NAME platform.test_cpu_sgold_${way} COMMAND test_cpu_sgold ${way})
endforeach()

# platform/imei's decoding of the OTP bytes (doc/hw/imei.md): no board dependency, built once.
add_executable(test_imei test_imei.c "${FW89_ROOT}/platform/imei/imei_decode.c")
set_target_properties(test_imei PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_imei PRIVATE "${FW89_ROOT}/platform/include")
target_compile_options(test_imei PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_imei PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_imei COMMAND test_imei)

# hal/tpu's timing limits: header-only, built once.
add_executable(test_tpu_late test_tpu_late.c)
set_target_properties(test_tpu_late PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_tpu_late PRIVATE "${FW89_ROOT}/hal/include")
target_compile_options(test_tpu_late PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_tpu_late PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_tpu_late COMMAND test_tpu_late)

# The DSP FLAC decoder's committed header matches dsp/flac/flac.asm (dsp/flac/gen.py); skipped
# without the Teakra tools (dsp/tools/build-teakra.sh).
add_test(NAME dsp.flac_code_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/dsp/flac/gen.py" --check)
set_tests_properties(dsp.flac_code_check PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME dsp.recorder_code_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/dsp/recorder/gen.py" --check)
set_tests_properties(dsp.recorder_code_check PROPERTIES SKIP_RETURN_CODE 77)

add_executable(test_watchdog test_watchdog.c "${FW89_ROOT}/platform/watchdog/watchdog.c")
set_target_properties(test_watchdog PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_watchdog PRIVATE "${FW89_ROOT}/platform/include" "${FW89_ROOT}/hal/include")
target_compile_options(test_watchdog PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_watchdog PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.watchdog_race COMMAND test_watchdog race)
add_test(NAME platform.watchdog_shutdown COMMAND test_watchdog shutdown)
add_test(NAME platform.watchdog_long COMMAND test_watchdog long)
add_test(NAME platform.watchdog_idle COMMAND test_watchdog idle)
add_test(NAME platform.watchdog_event COMMAND test_watchdog event)
add_test(NAME platform.watchdog_ping COMMAND test_watchdog ping)

add_executable(test_ssd1286 test_ssd1286.c "${FW89_ROOT}/platform/display/ssd1286.c")
set_target_properties(test_ssd1286 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_ssd1286 PRIVATE "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/display")
target_compile_options(test_ssd1286 PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_ssd1286 PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_ssd1286 COMMAND test_ssd1286)

add_executable(test_blit test_blit.c "${FW89_ROOT}/platform/display/blit.c")
set_target_properties(test_blit PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_blit PRIVATE "${FW89_ROOT}/platform/include" "${FW89_ROOT}/hal/include")
target_compile_options(test_blit PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_blit PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.blit COMMAND test_blit)

# SieGSM's layer 1 and SIM unit tests (third_party/siegsm/test/host/platform), with FW89's sanitizers.
set(SIEGSM_TEST_SANITIZE ${FW89_PLATFORM_SANITIZE})
add_subdirectory("${SIEGSM}/test/host/platform" siegsm-platform)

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
target_include_directories(test_exitlog PRIVATE "${FW89_ROOT}/platform/include" "${FW89_ROOT}/hal/include"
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
	include("${FW89_ROOT}/services/bluetooth/sbc.cmake")
	add_executable(test_sbc_teakra test_sbc_teakra.c "${sbc}/src/bits.c" "${_teakra}/src/src/teakra_c.cpp")
	target_sources(test_sbc_teakra PRIVATE
		"${FW89_ROOT}/services/audiod/decoder/src/mp3_synth.c"
		"${FW89_ROOT}/services/audiod/decoder/src/aac_synth.c")
	target_include_directories(test_sbc_teakra PRIVATE "${FW89_ROOT}/platform/dsp"
		"${FW89_ROOT}/services/audiod/decoder/include" "${FW89_ROOT}/services/audiod/decoder/src")
	target_compile_definitions(test_sbc_teakra PRIVATE AAC_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/aac-jobs.dump")
	set_target_properties(test_sbc_teakra PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
		CXX_STANDARD 17 LINKER_LANGUAGE CXX)
	target_include_directories(test_sbc_teakra PRIVATE "${FW89_ROOT}/services/bluetooth/src"
		"${FW89_ROOT}/platform/include" "${_teakra}/src/include" "${sbc}/include"
		"${CMAKE_CURRENT_BINARY_DIR}" "${sbc}/src")
	target_compile_options(test_sbc_teakra PRIVATE -O2)
	target_link_libraries(test_sbc_teakra PRIVATE "${_teakra}/cmake/src/libteakra.a")
	add_test(NAME dsp.sbc_teakra COMMAND sh -c
		"\"$1\" \"$2\" --check --container \"$3\" && \"$4\" \"$3\"" sh "${FW89_PYTHON}"
		"${FW89_ROOT}/dsp/sbc/gen.py" "${CMAKE_CURRENT_BINARY_DIR}/sbc-dsp.bin"
		$<TARGET_FILE:test_sbc_teakra>)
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

# The SGOLD board temperature (doc/hw/sgold-s66-charging.md), with the S66's and S65's fullflashes
# when FW89_FULLFLASH_S66/S65 are set.
add_executable(test_sgold_temperature test_sgold_temperature.c
	"${FW89_ROOT}/platform/power/temperature.c" ${EELITE_SRCS}
	"${FW89_ROOT}/platform/dsp/sha256.c")
set_target_properties(test_sgold_temperature PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sgold_temperature PRIVATE "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/platform/power" "${FW89_ROOT}/test/host/lib")
target_compile_options(test_sgold_temperature PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow
	-Werror ${FW89_PLATFORM_SANITIZE})
target_link_options(test_sgold_temperature PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_sgold_temperature COMMAND test_sgold_temperature)

# The SGOLD phones' restart and switch-off, step by step (doc/hw/sgold-s66-power.md "Restart").
# The SGOLD2 phones' (doc/hw/pmic.md "Switching off").
foreach(family sgold sgold2)
	string(REPLACE sgold2_power sgold2_off off ${family}_power)
	add_executable(test_${off} test_${off}.c "${FW89_ROOT}/platform/power/${off}.c"
		"${FW89_ROOT}/platform/power/going_off.c")
	set_target_properties(test_${off} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_compile_definitions(test_${off} PRIVATE _GNU_SOURCE)
	target_include_directories(test_${off} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
		"${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/hal/include" "${SIEGSM}/include" "${FW89_ROOT}/test/host/lib")
	target_compile_options(test_${off} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_PLATFORM_SANITIZE})
	target_link_options(test_${off} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.test_${off} COMMAND test_${off})
endforeach()

# A new EEFULL block copy the stock's way (platform/power/eefull_write.c over sieeeprom, D130): synthetic partitions, and the E71's own when FW89_FULLFLASH_E71 is set.
add_executable(test_eefull_write test_eefull_write.c "${FW89_ROOT}/platform/power/eefull_write.c"
	${EELITE_SRCS} "${SIEEEPROM}/src/sieeeprom_check.c" "${SIEEEPROM}/src/sieeeprom_write.c")
set_target_properties(test_eefull_write PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_eefull_write PRIVATE "${FW89_ROOT}/platform/power"
	"${FW89_ROOT}/test/host/lib")
target_compile_options(test_eefull_write PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_eefull_write PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_eefull_write COMMAND test_eefull_write)

# The readers of the stock EEPROM that hold the flash; the rest of their files is dropped.
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-el71")
add_executable(test_eeprom_hold test_eeprom_hold.c "${FW89_ROOT}/platform/gsm/siegsm_l1hw.c"
	"${FW89_ROOT}/platform/gsm/siegsm_l1hw_sgold2.c" "${FW89_ROOT}/platform/power/power.c" "${gen}/board.c")
set_target_properties(test_eeprom_hold PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_eeprom_hold PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/power" "${FW89_ROOT}/platform/gsm"
	"${SIEGSM}/include" "${FW89_ROOT}/test/host/lib" "${FW89_ROOT}/third_party/bsp/lib/gen"
	"${FW89_ROOT}/third_party/bsp/lib")
target_compile_options(test_eeprom_hold PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	-ffunction-sections -fdata-sections)
target_link_options(test_eeprom_hold PRIVATE -Wl,--gc-sections)
add_test(NAME platform.test_eeprom_hold COMMAND test_eeprom_hold)

# SGOLD's recorder, with the SGOLD image's board description.
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-sgold")
execute_process(COMMAND "${FW89_PYTHON}" -c
	"import boardgen, pathlib, sys; boardgen.r65_files(pathlib.Path(sys.argv[1]), shell=True, full=True)"
	"${gen}" WORKING_DIRECTORY "${FW89_ROOT}/tools/boardgen" COMMAND_ERROR_IS_FATAL ANY)
# Layer 1's EELITE blocks in RAM.
add_executable(test_eelite_copy test_eelite_copy.c "${FW89_ROOT}/platform/gsm/eelite_copy.c")
set_target_properties(test_eelite_copy PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_eelite_copy PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/power" "${FW89_ROOT}/platform/gsm"
	"${FW89_ROOT}/test/host/lib")
target_compile_options(test_eelite_copy PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_eelite_copy PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_eelite_copy COMMAND test_eelite_copy)

add_executable(test_sgold_mic test_sgold_mic.c "${FW89_ROOT}/platform/dsp/mic.c"
	"${FW89_ROOT}/platform/dsp/sgold_mic.c")
set_target_properties(test_sgold_mic PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sgold_mic PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/dsp")
target_compile_options(test_sgold_mic PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_sgold_mic PRIVATE ${FW89_PLATFORM_SANITIZE})
target_link_libraries(test_sgold_mic PRIVATE m)
add_test(NAME platform.test_sgold_mic COMMAND test_sgold_mic)

# The recovery from a hung DSP on SGOLD: fake/fw89_audio.h stands for the stock's data.
add_executable(test_sgold_hang test_sgold_hang.c "${FW89_ROOT}/platform/dsp/hang.c"
	"${FW89_ROOT}/platform/dsp/sgold_dsp.c" "${FW89_ROOT}/platform/dsp/sgold_ima.c"
	"${FW89_ROOT}/platform/dsp/sgold_midi.c" "${FW89_ROOT}/platform/dsp/sgold_l1.c")
set_target_properties(test_sgold_hang PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sgold_hang PRIVATE sgold_hang "${gen}" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/dsp")
target_compile_definitions(test_sgold_hang PRIVATE CONFIG_DEBUG_FEATURES)
target_compile_options(test_sgold_hang PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_sgold_hang PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_sgold_hang COMMAND test_sgold_hang)

# The SGOLD connector's accessories, by the stocks' codes (doc/hw/sgold-accessory.md).
add_executable(test_accessory_sgold test_accessory_sgold.c
	"${FW89_ROOT}/platform/accessory/accessory_sgold.c")
set_target_properties(test_accessory_sgold PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_accessory_sgold PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/include")
target_compile_options(test_accessory_sgold PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_accessory_sgold PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_accessory_sgold COMMAND test_accessory_sgold)

execute_process(COMMAND "${FW89_PYTHON}" -c
	"import sys, test_sgold_routes; test_sgold_routes.call_header(sys.argv[1])"
	"${gen}" WORKING_DIRECTORY "${FW89_ROOT}/test/host/tools" COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_sgold_call test_sgold_call.c)
add_executable(test_sgold_headset test_sgold_headset.c "${FW89_ROOT}/platform/dsp/sgold_headset.c"
	"${FW89_ROOT}/platform/dsp/sgold_tone.c")
target_include_directories(test_sgold_headset PRIVATE sgold_hang)
foreach(test test_sgold_call test_sgold_headset)
	target_sources(${test} PRIVATE "${FW89_ROOT}/platform/dsp/sgold_call.c"
		"${FW89_ROOT}/platform/audio/route_script.c")
	set_target_properties(${test} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${test} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/dsp")
	target_compile_options(${test} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
		${FW89_PLATFORM_SANITIZE})
	target_link_options(${test} PRIVATE ${FW89_PLATFORM_SANITIZE})
	add_test(NAME platform.${test} COMMAND ${test})
endforeach()

# The resolver's one name server between the operator and a gateway link.
add_executable(test_resolver test_resolver.c "${FW89_ROOT}/os/nuttx/adapters/net.c")
set_target_properties(test_resolver PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_resolver PRIVATE resolver "${FW89_ROOT}/platform/include")
target_compile_options(test_resolver PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
	${FW89_PLATFORM_SANITIZE})
target_link_options(test_resolver PRIVATE ${FW89_PLATFORM_SANITIZE})
add_test(NAME platform.test_resolver COMMAND test_resolver)
