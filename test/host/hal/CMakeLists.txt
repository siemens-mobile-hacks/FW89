# SPDX-License-Identifier: MIT
#
# hal/ code that runs on recorded accessors on the host, with ASan and UBSan: the W2182's stock
# sequences (hal/src/w2182/w2182_seq.c) against doc/hw/w2182.md.
enable_language(C)

set(FW89_HAL_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all
	-fno-omit-frame-pointer)

add_executable(test_w2182 test_w2182.c "${FW89_ROOT}/hal/src/w2182/w2182_seq.c")
set_target_properties(test_w2182 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_w2182 PRIVATE "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/hal/src/w2182")
target_compile_options(test_w2182 PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_w2182 PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_w2182 COMMAND test_w2182)

# The camera path of the same chip (hal/src/w2182/w2182_capture.c, doc/hw/s75-camera.md).
add_executable(test_w2182_capture test_w2182_capture.c
	"${FW89_ROOT}/hal/src/w2182/w2182_seq.c" "${FW89_ROOT}/hal/src/w2182/w2182_capture.c"
	"${FW89_ROOT}/hal/src/w2182/w2182_jpeg.c")
set_target_properties(test_w2182_capture PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_w2182_capture PRIVATE "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/hal/src/w2182")
target_compile_options(test_w2182_capture PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_w2182_capture PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_w2182_capture COMMAND test_w2182_capture)

# The RAM-boot image check (hal/src/boot/imgcheck_core.c, doc/ramboot.md "Image check"); the
# payload mode is used by test/host/tools/test_ramboot.py against mkram's tables.
add_executable(test_imgcheck test_imgcheck.c "${FW89_ROOT}/hal/src/boot/imgcheck_core.c")
set_target_properties(test_imgcheck PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_imgcheck PRIVATE "${FW89_ROOT}/hal/src/boot")
target_compile_options(test_imgcheck PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_imgcheck PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_imgcheck COMMAND test_imgcheck)

# hal/adc (hal/src/adc/adc.c) on fake/pmb887x.h's register file: the conversion wait.
add_executable(test_adc fake/test_adc.c fake/fake_adc.c "${FW89_ROOT}/hal/src/adc/adc.c")
set_target_properties(test_adc PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_adc PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/fake"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_adc PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_adc PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_adc COMMAND test_adc)

# The board detection's matcher (hal/src/board/board_match.c, D84) against each image's
# descriptors from boardgen, on synthetic facts.
foreach(image sgold2-240x320 sgold2-132x176)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-image-${image}")
	execute_process(COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py"
		--image ${image} --out "${gen}" COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
		"${FW89_ROOT}/boards/images.toml" "${FW89_ROOT}/boards/el71.toml" "${FW89_ROOT}/boards/e71.toml"
		"${FW89_ROOT}/boards/s75.toml" "${FW89_ROOT}/boards/s68.toml" "${FW89_ROOT}/boards/c81.toml")
	set(name test_board_match_${image})
	add_executable(${name} test_board_match.c "${FW89_ROOT}/hal/src/board/board_match.c"
		"${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include")
	if(image STREQUAL "sgold2-132x176")
		target_compile_definitions(${name} PRIVATE FW89_TEST_IMAGE_SGOLD2)
	endif()
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_HAL_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_HAL_SANITIZE})
	add_test(NAME hal.${name} COMMAND ${name})
endforeach()

# hal/light (hal/src/light/light.c) on a fake PMIC whose writes fail: every "on" lights the
# backlight with the stock's sequence (doc/hw/display.md facts 33-35), once per board. fake/ holds
# a pmb887x.h that puts the register macros on the test's own register file.
foreach(board el71 e71 s75 s68 c81)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	get_property(before DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
	execute_process(COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py"
		--board ${board} --out "${gen}" COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
		"${FW89_ROOT}/boards/${board}.toml")

	set(name test_light_${board})
	add_executable(${name} test_light.c "${FW89_ROOT}/hal/src/light/light.c"
		"${FW89_ROOT}/hal/src/pmic/pmic_type.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${CMAKE_CURRENT_SOURCE_DIR}/fake"
		"${FW89_ROOT}/hal/regs" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/third_party/bsp/lib/gen")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_HAL_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_HAL_SANITIZE})
	add_test(NAME hal.${name} COMMAND ${name})
	fw89_host_board_sources("${gen}" "${before}")
endforeach()

# hal/mmci on fake registers: phase 4 settles before the MMCI clock mux selects it.
add_executable(test_mmci_clock fake/test_mmci_clock.c "${FW89_ROOT}/hal/src/mmci/mmci.c")
set_target_properties(test_mmci_clock PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_mmci_clock PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
	"${CMAKE_CURRENT_SOURCE_DIR}/fake" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_mmci_clock PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
	-ffunction-sections ${FW89_HAL_SANITIZE})
target_link_options(test_mmci_clock PRIVATE -Wl,--gc-sections ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_mmci_clock COMMAND test_mmci_clock)

# hal/pmic on a fake PMIC for every identification: the stock's PMIC types, each type's writes and
# the RAM-boot allow-list for it (doc/hw/pmic.md facts 16, 24-36), per board.
foreach(board el71 e71 s75 s68 c81)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	execute_process(COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py"
		--board ${board} --out "${gen}" COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
		"${FW89_ROOT}/boards/${board}.toml")
	set(name test_pmic_types_${board})
	add_executable(${name} test_pmic_types.c "${FW89_ROOT}/hal/src/pmic/pmic.c" "${FW89_ROOT}/hal/src/pmic/pmic_common.c"
		"${FW89_ROOT}/hal/src/pmic/pmic_type.c" "${FW89_ROOT}/hal/src/pmic/pmic_audio.c"
		"${FW89_ROOT}/hal/src/pmic/pmic_allow.c" "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_compile_definitions(${name} PRIVATE FW89_RAMBOOT=1)
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/hal/src/pmic" "${FW89_ROOT}/third_party/bsp/lib/gen"
		"${FW89_ROOT}/third_party/bsp/lib")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_HAL_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_HAL_SANITIZE})
	add_test(NAME hal.${name} COMMAND ${name})
endforeach()

# hal/usb with the bsp's control endpoint on fake/pmb887x.h's register file, for both connectors.
foreach(board el71 s75)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	set(name test_usb_bus_${board})
	add_executable(${name} test_usb_bus.c "${gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${gen}" "${CMAKE_CURRENT_SOURCE_DIR}/fake"
		"${FW89_ROOT}/hal/include" "${FW89_ROOT}/lib/usb/include" "${FW89_ROOT}/hal/regs"
		"${FW89_ROOT}/third_party/bsp" "${FW89_ROOT}/third_party/bsp/lib/gen")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Werror ${FW89_HAL_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_HAL_SANITIZE})
	add_test(NAME hal.${name} COMMAND ${name})
endforeach()

# The ringer's PWM on fake/pmb887x.h's register file.
add_executable(test_pmic_ringin fake/test_pmic_ringin.c "${FW89_ROOT}/hal/src/pmic/pmic_ringin.c")
set_target_properties(test_pmic_ringin PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_pmic_ringin PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
	"${CMAKE_CURRENT_SOURCE_DIR}/fake" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_pmic_ringin PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_pmic_ringin PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_pmic_ringin COMMAND test_pmic_ringin)

# FW89's crash sound on a fake bus (doc/hw/pmic.md "Crash sound"): flash image and RAM boot.
foreach(variant flash ramboot)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-el71")
	set(name test_pmic_crash_beep_${variant})
	add_executable(${name} test_pmic_crash_beep.c "${FW89_ROOT}/hal/src/pmic/pmic_crash_beep.c"
		"${FW89_ROOT}/hal/src/pmic/pmic_crash_melody.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	if(variant STREQUAL "ramboot")
		target_compile_definitions(${name} PRIVATE FW89_RAMBOOT=1)
	endif()
	target_include_directories(${name} PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/third_party/bsp/lib/gen" "${FW89_ROOT}/third_party/bsp/lib")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_HAL_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_HAL_SANITIZE})
	add_test(NAME hal.${name} COMMAND ${name})
endforeach()

# hal/src/boot/wdt.c: the PMIC watchdog's toggle gaps with the OS tick, the watchdog thread's check and
# deep sleeps, with each family's shortest gap. The restart's ARM code is left out (tools.test_stock_restart).
foreach(family sgold sgold2)
	set(name test_wdt_${family})
	add_executable(${name} fake/test_wdt.c "${FW89_ROOT}/hal/src/boot/wdt.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	if(family STREQUAL "sgold")
		target_compile_definitions(${name} PRIVATE FW89_SGOLD_ONLY WADOG_MIN_US=600000)
	else()
		target_compile_definitions(${name} PRIVATE WADOG_MIN_US=450000)
	endif()
	target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/fake"
		"${CMAKE_CURRENT_BINARY_DIR}/gen-image-sgold2-132x176" "${FW89_ROOT}/hal/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/third_party/bsp/lib/gen")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		-Wno-attributes ${FW89_HAL_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_HAL_SANITIZE})
	add_test(NAME hal.${name} COMMAND ${name})
endforeach()

# hal/rtc and platform/rtc on a fake RTC that keeps its registers across a restart, as with the
# battery in (doc/hw/rtc.md): the set time survives, a power loss costs it once. Both chips.
foreach(chip pmb8875 pmb8876)
	set(name test_rtc_${chip})
	add_executable(${name} test_rtc.c fake/fake_rtc.c "${FW89_ROOT}/hal/src/rtc/rtc.c"
		"${FW89_ROOT}/platform/rtc/rtc_time.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	if(chip STREQUAL "pmb8875")
		target_compile_definitions(${name} PRIVATE FW89_REGS_PMB8875)
	endif()
	target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/fake"
		"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/third_party/bsp/lib/gen")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		${FW89_HAL_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_HAL_SANITIZE})
	add_test(NAME hal.${name} COMMAND ${name})
endforeach()

# What a panic switches off first (hal/src/crash): the TPU, the SIM and the charge gate, with their
# drivers, on fake/pmb887x.h's register file.
add_executable(test_crash_stop fake/test_crash_stop.c "${FW89_ROOT}/hal/src/crash/crash.c"
	"${FW89_ROOT}/hal/src/tpu/tpu.c" "${FW89_ROOT}/hal/src/sim/sim.c"
	"${FW89_ROOT}/hal/src/pmic/pmic_charge_tick.c" "${FW89_ROOT}/hal/src/pmic/pmic_charger.c")
set_target_properties(test_crash_stop PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_crash_stop PRIVATE _GNU_SOURCE)
target_include_directories(test_crash_stop PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
	"${CMAKE_CURRENT_SOURCE_DIR}/fake" "${FW89_ROOT}/hal/regs" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_crash_stop PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_crash_stop PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_crash_stop COMMAND test_crash_stop)

# The charging tick's samples in transmit bursts: the tick and the TPU driver on the same register file.
add_executable(test_charge_tick fake/test_charge_tick.c "${FW89_ROOT}/hal/src/adc/adc_burst.c"
	"${FW89_ROOT}/hal/src/tpu/tpu.c" "${FW89_ROOT}/hal/src/pmic/pmic_charge_tick.c")
set_target_properties(test_charge_tick PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_charge_tick PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
	"${CMAKE_CURRENT_SOURCE_DIR}/fake" "${FW89_ROOT}/hal/regs" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_charge_tick PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_charge_tick PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_charge_tick COMMAND test_charge_tick)

# The SGOLD ADC's bandgap is shared with other analog users (doc/hw/sgold-s66-power.md).
add_executable(test_sgold_adc fake/test_sgold_adc.c fake/fake_adc.c
	"${FW89_ROOT}/hal/src/adc/sgold_adc.c")
set_target_properties(test_sgold_adc PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sgold_adc PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
	"${CMAKE_CURRENT_SOURCE_DIR}/fake" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_sgold_adc PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_sgold_adc PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_sgold_adc COMMAND test_sgold_adc)

add_executable(test_sgold_stop test_sgold_stop.c)
set_target_properties(test_sgold_stop PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_sgold_stop PRIVATE FW89_REGS_PMB8875)
target_include_directories(test_sgold_stop PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/fake"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/hal/src/i2c" "${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_sgold_stop PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_sgold_stop PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_sgold_stop COMMAND test_sgold_stop)

add_executable(test_s66_sdram test_s66_sdram.c)
target_include_directories(test_s66_sdram PRIVATE "${FW89_ROOT}/hal/src/boot")
target_compile_options(test_s66_sdram PRIVATE -Wall -Wextra -Werror ${FW89_HAL_SANITIZE})
target_link_options(test_s66_sdram PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_s66_sdram COMMAND test_s66_sdram)

add_executable(test_sgold_flash test_sgold_flash.c)
set_target_properties(test_sgold_flash PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sgold_flash PRIVATE "${FW89_ROOT}/hal/src/boot")
target_compile_options(test_sgold_flash PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_sgold_flash PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_sgold_flash COMMAND test_sgold_flash)

# The BRF6150 transport on each image's boards: the EL71 and E71, then the S75 and S68.
foreach(image sgold2-240x320 sgold2-132x176)
	set(bt_gen "${CMAKE_CURRENT_BINARY_DIR}/gen-image-${image}")
	set(name test_bluetooth_uart_${image})
	add_executable(${name} fake/test_bluetooth.c "${FW89_ROOT}/hal/src/usart/bt_uart.c" "${FW89_ROOT}/hal/src/gpio/clk32.c"
		"${FW89_ROOT}/platform/board/platform_bt.c" "${bt_gen}/board.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${bt_gen}" "${CMAKE_CURRENT_SOURCE_DIR}/fake"
		"${FW89_ROOT}/hal/regs" "${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/third_party/bsp/lib/gen")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		-UNDEBUG ${FW89_HAL_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_HAL_SANITIZE})
	add_test(NAME hal.${name} COMMAND ${name})
endforeach()

# The SGOLD phones' BlueMoon transport: the stocks' writes in their order.
set(sgold_gen "${CMAKE_CURRENT_BINARY_DIR}/gen-image-sgold")
execute_process(COMMAND "${FW89_PYTHON}" -c
	"import sys, pathlib; sys.path.insert(0, '${FW89_ROOT}/tools/boardgen'); import boardgen; boardgen.r65_files(pathlib.Path('${sgold_gen}'), shell=True, full=True)"
	COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
add_executable(test_bluetooth_sgold fake/test_bluetooth_sgold.c "${FW89_ROOT}/hal/src/usart/bt_uart.c"
	"${FW89_ROOT}/hal/src/usart/bluemoon_sleep.c" "${FW89_ROOT}/hal/src/gpio/clk32.c")
set_target_properties(test_bluetooth_sgold PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_bluetooth_sgold PRIVATE "${sgold_gen}" "${CMAKE_CURRENT_SOURCE_DIR}/fake"
	"${FW89_ROOT}/hal/regs" "${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_bluetooth_sgold PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	-UNDEBUG ${FW89_HAL_SANITIZE})
target_link_options(test_bluetooth_sgold PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_bluetooth_sgold COMMAND test_bluetooth_sgold)

# hal/usb's PMB8875 values and the SGOLD stocks' order.
add_executable(test_usb_bus_sgold test_usb_bus.c "${sgold_gen}/board.c")
set_target_properties(test_usb_bus_sgold PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_usb_bus_sgold PRIVATE "${sgold_gen}" "${CMAKE_CURRENT_SOURCE_DIR}/fake"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/lib/usb/include" "${FW89_ROOT}/hal/regs"
	"${FW89_ROOT}/third_party/bsp" "${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_usb_bus_sgold PRIVATE -g -O1 -Wall -Wextra -Werror ${FW89_HAL_SANITIZE})
target_link_options(test_usb_bus_sgold PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_usb_bus_sgold COMMAND test_usb_bus_sgold)

# The BlueMoon transport's DMA transmitter and the request line it shares with the card, on a model of the line.
add_executable(test_bluetooth_dma fake/test_bluetooth_dma.c "${FW89_ROOT}/hal/src/usart/bt_uart.c" "${FW89_ROOT}/hal/src/gpio/clk32.c"
	"${FW89_ROOT}/hal/src/dma/dma.c"
	"${CMAKE_CURRENT_BINARY_DIR}/gen-image-sgold2-132x176/board.c")
set_target_properties(test_bluetooth_dma PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_bluetooth_dma PRIVATE
	"${CMAKE_CURRENT_BINARY_DIR}/gen-image-sgold2-132x176" "${CMAKE_CURRENT_SOURCE_DIR}/fake"
	"${FW89_ROOT}/hal/regs" "${FW89_ROOT}/hal/include" "${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_bluetooth_dma PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	-UNDEBUG ${FW89_HAL_SANITIZE})
target_link_options(test_bluetooth_dma PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_bluetooth_dma COMMAND test_bluetooth_dma)

add_executable(test_dma_error fake/test_dma_error.c "${FW89_ROOT}/hal/src/dma/dma.c")
set_target_properties(test_dma_error PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_dma_error PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/fake"
	"${CMAKE_CURRENT_BINARY_DIR}/gen-image-sgold2-132x176"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_dma_error PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	-UNDEBUG ${FW89_HAL_SANITIZE})
target_link_options(test_dma_error PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_dma_error COMMAND test_dma_error)

# The same driver on the PMB8875, and the display's pixels on its channel 1. The pixels are at the
# SDRAM's address, where the address sanitizer keeps its shadow.
set(sgold_gen "${CMAKE_CURRENT_BINARY_DIR}/gen-sgold")
execute_process(COMMAND "${FW89_PYTHON}" -c
	"import boardgen, pathlib, sys; boardgen.r65_files(pathlib.Path(sys.argv[1]), shell=True, full=True)"
	"${sgold_gen}" WORKING_DIRECTORY "${FW89_ROOT}/tools/boardgen" COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_dma_error_sgold fake/test_dma_error.c "${FW89_ROOT}/hal/src/dma/dma.c")
add_executable(test_sgold_pixels fake/test_sgold_pixels.c)
add_executable(test_sgold_panel_lists fake/test_sgold_panel_lists.c)
foreach(name test_dma_error_sgold test_sgold_pixels test_sgold_panel_lists)
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/fake" "${sgold_gen}"
		"${FW89_ROOT}/hal/include" "${FW89_ROOT}/third_party/bsp/lib/gen")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
		-fsanitize=undefined -fno-sanitize-recover=all)
	target_link_options(${name} PRIVATE -fsanitize=undefined)
	add_test(NAME hal.${name} COMMAND ${name})
endforeach()

set(siecamera "${FW89_ROOT}/third_party/siecamera")
add_executable(test_camera fake/test_camera.c "${FW89_ROOT}/hal/src/camera/camera_port.c"
	"${FW89_ROOT}/platform/camera/platform_camera.c" "${FW89_ROOT}/platform/camera/camera_rgb.c"
	"${siecamera}/src/siecamera_cif.c"
	"${siecamera}/src/siecamera_sensor.c" "${siecamera}/src/siecamera_frame.c")
target_link_libraries(test_camera PRIVATE fw89_encode)
set_target_properties(test_camera PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_camera PRIVATE camera fake "${CMAKE_CURRENT_BINARY_DIR}/gen-image-sgold2-240x320"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/hal/src/camera" "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/third_party/bsp/lib/gen" "${siecamera}/include")
target_compile_options(test_camera PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
	${FW89_HAL_SANITIZE})
target_link_options(test_camera PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_camera COMMAND test_camera)

# The SGOLD phones' camera from platform/camera.h down to the DIF's words, on both display bridges.
add_executable(test_sgold_camera fake/test_sgold_camera.c
	"${FW89_ROOT}/platform/camera/platform_camera_epson.c" "${FW89_ROOT}/hal/src/dif/sgold_bridge.c"
	"${siecamera}/src/siecamera_epson.c" "${siecamera}/src/siecamera_light.c"
	"${siecamera}/src/siecamera_script.c" "${sgold_gen}/board.c")
set_target_properties(test_sgold_camera PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sgold_camera PRIVATE fake sgold_camera "${sgold_gen}"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/third_party/bsp/lib/gen" "${siecamera}/include")
target_compile_options(test_sgold_camera PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
	${FW89_HAL_SANITIZE})
target_link_options(test_sgold_camera PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_sgold_camera COMMAND test_sgold_camera)

add_executable(test_camera_i2c fake/test_camera_i2c.c "${FW89_ROOT}/hal/src/i2c/i2c.c")
set_target_properties(test_camera_i2c PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_camera_i2c PRIVATE fake "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/hal/src/camera" "${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_camera_i2c PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
	${FW89_HAL_SANITIZE})
target_link_options(test_camera_i2c PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_camera_i2c COMMAND test_camera_i2c)

# third_party/siecamera's own tests: the stock sequences on a fake port and the frame layout, the
# raw renderer (D138). Its encoders' tests moved with them to test/host/encode.
add_executable(test_siecamera "${siecamera}/tests/test_siecamera.c" "${siecamera}/src/siecamera_cif.c"
	"${siecamera}/src/siecamera_sensor.c" "${siecamera}/src/siecamera_frame.c")
set_target_properties(test_siecamera PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_siecamera PRIVATE "${siecamera}/include" "${siecamera}/src")
target_compile_options(test_siecamera PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror -UNDEBUG
	${FW89_HAL_SANITIZE})
target_link_options(test_siecamera PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.siecamera COMMAND test_siecamera)
add_test(NAME hal.siecamera_raw_tool COMMAND "${FW89_PYTHON}" -I "${siecamera}/tests/test_raw_tool.py")

# The installed image's light, and the cable images' (FW89_S66_RAM_LIGHT).
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-sgold")
execute_process(COMMAND "${FW89_PYTHON}" -c
	"import boardgen, pathlib, sys; boardgen.r65_files(pathlib.Path(sys.argv[1]), shell=True, full=True)"
	"${gen}" WORKING_DIRECTORY "${FW89_ROOT}/tools/boardgen" COMMAND_ERROR_IS_FATAL ANY)
# The SL65's slider and the SK65's keypad controller: platform/input on hal/gpio.
add_executable(test_slider_lines fake/test_slider_lines.c "${gen}/board.c"
	"${FW89_ROOT}/hal/src/gpio/gpio.c" "${FW89_ROOT}/hal/src/gpio/capcom_edge.c"
	"${FW89_ROOT}/platform/input/input.c" "${FW89_ROOT}/platform/input/input_core.c" "${FW89_ROOT}/platform/input/names.c")
set_target_properties(test_slider_lines PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_slider_lines PRIVATE "${gen}" "${CMAKE_CURRENT_SOURCE_DIR}/fake"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include" "${FW89_ROOT}/platform/input"
	"${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_slider_lines PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_slider_lines PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_slider_lines COMMAND test_slider_lines)
add_executable(test_keypad_ground fake/test_keypad_ground.c "${gen}/board.c" "${FW89_ROOT}/hal/src/keypad/keypad.c")
set_target_properties(test_keypad_ground PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_keypad_ground PRIVATE "${gen}" "${CMAKE_CURRENT_SOURCE_DIR}/fake"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/third_party/bsp/lib/gen")
target_compile_options(test_keypad_ground PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_keypad_ground PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_keypad_ground COMMAND test_keypad_ground)
add_test(NAME hal.test_slider_lines_sk65 COMMAND test_slider_lines sk65)
foreach(kind installed ram)
	set(name test_sgold_light_${kind})
	add_executable(${name} fake/test_sgold_light.c "${FW89_ROOT}/hal/src/i2c/sgold_light.c"
		"${FW89_ROOT}/hal/src/pmic/pmic_crash_melody.c")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	if(kind STREQUAL ram)
		target_compile_definitions(${name} PRIVATE FW89_S66_RAM_LIGHT=1)
	endif()
	target_include_directories(${name} PRIVATE "${gen}" "${CMAKE_CURRENT_SOURCE_DIR}/fake"
		"${FW89_ROOT}/hal/include" "${FW89_ROOT}/hal/src/i2c" "${FW89_ROOT}/third_party/bsp/lib/gen")
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wshadow -Wno-unused-function -Werror
		-UNDEBUG ${FW89_HAL_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_HAL_SANITIZE})
	add_test(NAME hal.${name} COMMAND ${name})
endforeach()
