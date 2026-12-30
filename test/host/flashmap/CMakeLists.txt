# SPDX-License-Identifier: MIT
#
# platform/flashmap on the host with a RAM model of hal/cfi, once per board: boardgen writes each
# board's board.h and board.c into the build directory.
enable_language(C)

set(nor_prepare "${FW89_ROOT}/tools/prepare_libnor.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${nor_prepare}"
	"${FW89_ROOT}/hal/src/cfi/libnor.patch")
file(GLOB nor_sources CONFIGURE_DEPENDS "${FW89_ROOT}/third_party/libnor/src/*")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${nor_sources})
execute_process(COMMAND "${FW89_PYTHON}" "${nor_prepare}" "${CMAKE_CURRENT_BINARY_DIR}"
	COMMAND_ERROR_IS_FATAL ANY)
include_directories("${CMAKE_CURRENT_BINARY_DIR}")

set(FW89_FLASHMAP_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all
	-fno-omit-frame-pointer)

foreach(board el71 s75 s68 c81)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	add_custom_command(OUTPUT "${gen}/board.h" "${gen}/board.c"
		COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py" --board ${board}
			--out "${gen}"
		DEPENDS "${FW89_ROOT}/boards/${board}.toml" "${FW89_ROOT}/tools/boardgen/boardgen.py"
			"${FW89_ROOT}/tools/boardgen/emit.py" "${FW89_ROOT}/tools/boardgen/overlay.py"
		VERBATIM)
	add_executable(test_flashmap_${board} test_flashmap.c fake_cfi.c
		"${FW89_ROOT}/platform/flashmap/flashmap.c" "${FW89_ROOT}/platform/flashmap/flash_ops.c" "${gen}/board.c")
	set_target_properties(test_flashmap_${board} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(test_flashmap_${board} PRIVATE "${gen}"
		"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include")
	target_compile_definitions(test_flashmap_${board} PRIVATE
		"FW89_BOARD_NAME_STR=\"${board}\"")
	if(board STREQUAL "c81") # two Intel dies, the emulator's and every known one's
		target_compile_definitions(test_flashmap_${board} PRIVATE FAKE_INTEL_PAIR)
	endif()
	target_compile_options(test_flashmap_${board} PRIVATE -g -O1 -Wall -Wextra -Werror
		-include "${CMAKE_CURRENT_SOURCE_DIR}/fake_cfi.h" ${FW89_FLASHMAP_SANITIZE})
	target_link_options(test_flashmap_${board} PRIVATE ${FW89_FLASHMAP_SANITIZE})
	add_test(NAME flashmap.${board} COMMAND test_flashmap_${board})
endforeach()

# An S68 with two Intel dies: two or more erase blocks in each block of the board.
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-s68")
add_executable(test_flashmap_s68_pair test_flashmap.c fake_cfi.c
	"${FW89_ROOT}/platform/flashmap/flashmap.c" "${FW89_ROOT}/platform/flashmap/flash_ops.c" "${gen}/board.c")
set_target_properties(test_flashmap_s68_pair PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_flashmap_s68_pair PRIVATE "${gen}"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include")
target_compile_definitions(test_flashmap_s68_pair PRIVATE FW89_BOARD_NAME_STR="s68" FAKE_INTEL_PAIR)
target_compile_options(test_flashmap_s68_pair PRIVATE -g -O1 -Wall -Wextra -Werror
	-include "${CMAKE_CURRENT_SOURCE_DIR}/fake_cfi.h" ${FW89_FLASHMAP_SANITIZE})
target_link_options(test_flashmap_s68_pair PRIVATE ${FW89_FLASHMAP_SANITIZE})
add_dependencies(test_flashmap_s68_pair test_flashmap_s68)
add_test(NAME flashmap.s68_pair COMMAND test_flashmap_s68_pair)

# The NOR driver's AMD command set (hal/src/cfi, cfi_bus.c's hal_cfi_put included) with flashmap
# against a bus-level model of the owner's S75 flash, two Spansion S29WS256N dies, under the S75's
# and the C81's RAM and installed rules (amd/test_cfi_amd.c). amd/pmb887x.h stands in for the EBU
# registers.
foreach(name cfi_amd cfi_amd_installed cfi_amd_c81 cfi_amd_c81_installed)
	set(board s75)
	if(name MATCHES c81)
		set(board c81)
	endif()
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	add_executable(test_${name} amd/test_cfi_amd.c amd/amd_chip.c
		"${FW89_ROOT}/hal/src/cfi/cfi.c" "${FW89_ROOT}/hal/src/cfi/cfi_amd.c"
		"${FW89_ROOT}/hal/src/cfi/cfi_bus.c" "${FW89_ROOT}/platform/flashmap/flashmap.c" "${FW89_ROOT}/platform/flashmap/flash_ops.c"
		"${gen}/board.c")
	set_target_properties(test_${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(test_${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/amd" "${gen}"
		"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include")
	target_compile_definitions(test_${name} PRIVATE "FW89_BOARD_NAME_STR=\"${board}\"")
	if(name MATCHES installed)
		target_sources(test_${name} PRIVATE "${FW89_ROOT}/hal/src/cfi/cfi_crash.c")
	else()
		target_compile_definitions(test_${name} PRIVATE FW89_RAMBOOT)
	endif()
	target_compile_options(test_${name} PRIVATE -g -O1 -Wall -Wextra -Werror
		-include "${CMAKE_CURRENT_SOURCE_DIR}/amd/amd_flashmap.h" ${FW89_FLASHMAP_SANITIZE})
	target_link_options(test_${name} PRIVATE ${FW89_FLASHMAP_SANITIZE})
	add_test(NAME flashmap.${name} COMMAND test_${name})
endforeach()
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-s75")

find_package(Threads REQUIRED)
# The same for the Intel/ST command set, the EL71's M58PR512LE (intel/intel_chip.h).
add_executable(test_cfi_intel intel/test_cfi_intel.c intel/intel_chip.c
	"${FW89_ROOT}/hal/src/cfi/cfi.c" "${FW89_ROOT}/hal/src/cfi/cfi_amd.c"
	"${FW89_ROOT}/hal/src/cfi/cfi_bus.c" "${FW89_ROOT}/hal/src/cfi/cfi_crash.c"
	"${FW89_ROOT}/platform/flashmap/flashmap.c" "${FW89_ROOT}/platform/flashmap/flash_ops.c" "${CMAKE_CURRENT_BINARY_DIR}/gen-el71/board.c")
set_target_properties(test_cfi_intel PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_cfi_intel PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/intel"
	"${CMAKE_CURRENT_BINARY_DIR}/gen-el71" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_cfi_intel PRIVATE "FW89_BOARD_NAME_STR=\"el71\"")
target_compile_options(test_cfi_intel PRIVATE -g -O1 -Wall -Wextra -Werror
	-include "${CMAKE_CURRENT_SOURCE_DIR}/intel/intel_flashmap.h" ${FW89_FLASHMAP_SANITIZE})
target_link_options(test_cfi_intel PRIVATE ${FW89_FLASHMAP_SANITIZE})
target_link_options(test_cfi_intel PRIVATE
	-Wl,--wrap=cfi_irq_mask,--wrap=cfi_irq_restore,--wrap=cfi_irq_waiting,--wrap=cfi_time_us)
target_link_libraries(test_cfi_intel PRIVATE Threads::Threads)
add_test(NAME flashmap.cfi_intel COMMAND test_cfi_intel)
add_test(NAME flashmap.load_restarts COMMAND test_cfi_intel load-restarts)
# A panic ends the process with the interrupted writer still on its stack.
add_test(NAME flashmap.program_panic COMMAND test_cfi_intel panic 0)
add_test(NAME flashmap.program_panic_pending COMMAND test_cfi_intel panic 1)
add_test(NAME flashmap.nested_panic COMMAND test_cfi_intel panic 2)
add_test(NAME flashmap.nested_panic_pending COMMAND test_cfi_intel panic 3)
add_test(NAME flashmap.nested_timeout COMMAND test_cfi_intel nested-timeout)

# S66 uses fixed Intel NOR bounds rather than board-generated data regions.
add_executable(test_cfi_s66 test_cfi_s66.c "${gen}/board.h"
	"${FW89_ROOT}/hal/src/cfi/cfi.c" "${FW89_ROOT}/hal/src/cfi/cfi_amd.c")
set_target_properties(test_cfi_s66 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_cfi_s66 PRIVATE "${gen}"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/hal/src/cfi")
target_compile_definitions(test_cfi_s66 PRIVATE CFI_S66)
target_compile_options(test_cfi_s66 PRIVATE -g -O1 -Wall -Wextra -Werror -UNDEBUG
	${FW89_FLASHMAP_SANITIZE})
target_link_options(test_cfi_s66 PRIVATE ${FW89_FLASHMAP_SANITIZE})
add_test(NAME flashmap.cfi_s66 COMMAND test_cfi_s66)
add_executable(test_cfi_s66_ram test_cfi_s66.c "${gen}/board.h"
	"${FW89_ROOT}/hal/src/cfi/cfi.c" "${FW89_ROOT}/hal/src/cfi/cfi_amd.c")
set_target_properties(test_cfi_s66_ram PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_cfi_s66_ram PRIVATE "${gen}"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/hal/src/cfi")
target_compile_definitions(test_cfi_s66_ram PRIVATE CFI_S66 FW89_RAMBOOT=1)
target_compile_options(test_cfi_s66_ram PRIVATE -g -O1 -Wall -Wextra -Werror -UNDEBUG
	${FW89_FLASHMAP_SANITIZE})
target_link_options(test_cfi_s66_ram PRIVATE ${FW89_FLASHMAP_SANITIZE})
add_test(NAME flashmap.cfi_s66_ram COMMAND test_cfi_s66_ram)

# What the updater may write on an SGOLD phone: the board data's maps against cfi.c's list.
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-sgold")
execute_process(COMMAND "${FW89_PYTHON}" -c
	"import boardgen, pathlib, sys; boardgen.r65_files(pathlib.Path(sys.argv[1]), shell=True, full=True)"
	"${gen}" WORKING_DIRECTORY "${FW89_ROOT}/tools/boardgen" COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
	"${FW89_ROOT}/tools/boardgen/boardgen.py" "${FW89_ROOT}/tools/boardgen/emit.py")
add_executable(test_updater_sgold test_updater_sgold.c "${gen}/board.c"
	"${FW89_ROOT}/hal/src/cfi/cfi.c" "${FW89_ROOT}/hal/src/cfi/cfi_amd.c"
	"${FW89_ROOT}/platform/power/updater_runs.c")
set_target_properties(test_updater_sgold PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_updater_sgold PRIVATE "${gen}" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/hal/src/cfi" "${FW89_ROOT}/platform/include")
target_compile_definitions(test_updater_sgold PRIVATE CFI_S66 FW89_UPDATER)
target_compile_options(test_updater_sgold PRIVATE -g -O1 -Wall -Wextra -Werror -UNDEBUG
	${FW89_FLASHMAP_SANITIZE})
target_link_options(test_updater_sgold PRIVATE ${FW89_FLASHMAP_SANITIZE})
add_test(NAME flashmap.updater_sgold COMMAND test_updater_sgold)

# The CF75's Spansion flash under the SGOLD rules, on the same model of the chip.
add_executable(test_cfi_cf75 amd/test_cfi_cf75.c amd/amd_chip.c "${FW89_ROOT}/hal/src/cfi/cfi.c"
	"${FW89_ROOT}/hal/src/cfi/cfi_amd.c" "${FW89_ROOT}/hal/src/cfi/cfi_bus.c"
	"${FW89_ROOT}/hal/src/cfi/cfi_crash.c")
set_target_properties(test_cfi_cf75 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_cfi_cf75 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/amd" "${gen}"
	"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include")
target_compile_definitions(test_cfi_cf75 PRIVATE CFI_S66)
target_compile_options(test_cfi_cf75 PRIVATE -g -O1 -Wall -Wextra -Werror ${FW89_FLASHMAP_SANITIZE})
target_link_options(test_cfi_cf75 PRIVATE ${FW89_FLASHMAP_SANITIZE})
add_test(NAME flashmap.cfi_cf75 COMMAND test_cfi_cf75)
