# SPDX-License-Identifier: MIT
#
# The SGOLD phones' radio (doc/hw/gsm-l1-sgold.md): the transceivers' telegrams and pins
# (hal/src/rf/rf_sgold.c), layer 1's command pipe (platform/dsp/sgold_l1.c), and the calibration of
# every SGOLD fullflash in FW89_SGOLD_DUMPS (never committed) through SieGSM's parsers.
enable_language(C)

set(SGOLD_GSM_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-sgold")
execute_process(COMMAND "${FW89_PYTHON}" -c
	"import boardgen, pathlib, sys; boardgen.r65_files(pathlib.Path(sys.argv[1]), shell=True, full=True)"
	"${gen}" WORKING_DIRECTORY "${FW89_ROOT}/tools/boardgen" COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
	"${FW89_ROOT}/tools/boardgen/boardgen.py" "${FW89_ROOT}/tools/boardgen/emit.py"
	"${FW89_ROOT}/tools/boardgen/r65_stock.py")
set(l1 "${FW89_ROOT}/third_party/siegsm/platform/gsm-l1")

function(sgold_gsm_test name)
	add_executable(${name} ${name}.c ${ARGN})
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include" "${FW89_ROOT}/hal/src/rf"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/dsp" "${FW89_ROOT}/platform/power"
		"${l1}" "${l1}/sgold" "${FW89_ROOT}/third_party/siegsm/include" "${FW89_ROOT}/test/host/lib")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
		${SGOLD_GSM_SANITIZE})
	target_link_options(${name} PRIVATE ${SGOLD_GSM_SANITIZE})
	add_test(NAME sgold_gsm.${name} COMMAND ${name})
endfunction()

sgold_gsm_test(test_rf_sgold "${FW89_ROOT}/hal/src/rf/rf_sgold.c" "${FW89_ROOT}/hal/src/rf/rf_channels.c")
sgold_gsm_test(test_sgold_l1 "${FW89_ROOT}/platform/dsp/sgold_l1.c" "${FW89_ROOT}/platform/dsp/hang.c")
sgold_gsm_test(test_l1_sgold_dumps "${l1}/sgold/l1_agc_cal.c" "${l1}/sgold/l1_txpwr_cal.c"
	"${l1}/sgold/l1_afc_track.c" "${l1}/l1_agc_bands.c" "${l1}/l1_txpwr.c" "${l1}/l1_modu_cal.c"
	"${FW89_ROOT}/platform/power/eelite.c" "${FW89_ROOT}/third_party/sieeeprom/src/sieeeprom.c")
target_include_directories(test_l1_sgold_dumps PRIVATE "${FW89_ROOT}/third_party/sieeeprom/include")

add_test(NAME sgold_gsm.test_l1_programs COMMAND "${FW89_PYTHON}" -B
	"${CMAKE_CURRENT_SOURCE_DIR}/test_l1_programs.py" $<TARGET_FILE:test_l1_sgold_radio>)
set_tests_properties(sgold_gsm.test_l1_programs PROPERTIES SKIP_RETURN_CODE 77)
