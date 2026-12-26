# SPDX-License-Identifier: MIT
#
# platform/flashmap on the host with a RAM model of hal/cfi, once per board: boardgen writes each
# board's board.h and board.c into the build directory.
enable_language(C)

set(FW89_FLASHMAP_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all
	-fno-omit-frame-pointer)

foreach(board el71 s75 s68)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	add_custom_command(OUTPUT "${gen}/board.h" "${gen}/board.c"
		COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py" --board ${board}
			--out "${gen}"
		DEPENDS "${FW89_ROOT}/boards/${board}.toml" "${FW89_ROOT}/tools/boardgen/boardgen.py"
			"${FW89_ROOT}/tools/boardgen/emit.py" "${FW89_ROOT}/tools/boardgen/overlay.py"
		VERBATIM)
	add_executable(test_flashmap_${board} test_flashmap.c fake_cfi.c
		"${FW89_ROOT}/platform/flashmap/flashmap.c" "${gen}/board.c")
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

# The NOR driver's AMD command set (hal/src/cfi, cfi_bus.c's hal_cfi_put included) with flashmap
# against a bus-level model of the owner's S75 flash, two Spansion S29WS256N dies, under the S75's
# RAM and installed rules (amd/test_cfi_amd.c). amd/pmb887x.h stands in for the EBU registers.
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-s75")
foreach(name cfi_amd cfi_amd_installed)
	add_executable(test_${name} amd/test_cfi_amd.c amd/amd_chip.c
		"${FW89_ROOT}/hal/src/cfi/cfi.c" "${FW89_ROOT}/hal/src/cfi/cfi_amd.c"
		"${FW89_ROOT}/hal/src/cfi/cfi_bus.c" "${FW89_ROOT}/platform/flashmap/flashmap.c"
		"${gen}/board.c")
	set_target_properties(test_${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(test_${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/amd" "${gen}"
		"${FW89_ROOT}/hal/include" "${FW89_ROOT}/platform/include")
	target_compile_definitions(test_${name} PRIVATE "FW89_BOARD_NAME_STR=\"s75\"")
	target_compile_options(test_${name} PRIVATE -g -O1 -Wall -Wextra -Werror
		-include "${CMAKE_CURRENT_SOURCE_DIR}/amd/amd_flashmap.h" ${FW89_FLASHMAP_SANITIZE})
	target_link_options(test_${name} PRIVATE ${FW89_FLASHMAP_SANITIZE})
	add_test(NAME flashmap.${name} COMMAND test_${name})
endforeach()
target_compile_definitions(test_cfi_amd PRIVATE FW89_RAMBOOT)
target_sources(test_cfi_amd_installed PRIVATE "${FW89_ROOT}/hal/src/cfi/cfi_crash.c")

find_package(Threads REQUIRED)
# The same for the Intel/ST command set, the EL71's M58PR512LE (intel/intel_chip.h).
add_executable(test_cfi_intel intel/test_cfi_intel.c intel/intel_chip.c
	"${FW89_ROOT}/hal/src/cfi/cfi.c" "${FW89_ROOT}/hal/src/cfi/cfi_amd.c"
	"${FW89_ROOT}/hal/src/cfi/cfi_bus.c" "${FW89_ROOT}/hal/src/cfi/cfi_crash.c"
	"${FW89_ROOT}/platform/flashmap/flashmap.c" "${CMAKE_CURRENT_BINARY_DIR}/gen-el71/board.c")
set_target_properties(test_cfi_intel PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_cfi_intel PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/intel"
	"${CMAKE_CURRENT_BINARY_DIR}/gen-el71" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_cfi_intel PRIVATE "FW89_BOARD_NAME_STR=\"el71\"")
target_compile_options(test_cfi_intel PRIVATE -g -O1 -Wall -Wextra -Werror
	-include "${CMAKE_CURRENT_SOURCE_DIR}/intel/intel_flashmap.h" ${FW89_FLASHMAP_SANITIZE})
target_link_options(test_cfi_intel PRIVATE ${FW89_FLASHMAP_SANITIZE})
target_link_libraries(test_cfi_intel PRIVATE Threads::Threads)
add_test(NAME flashmap.cfi_intel COMMAND test_cfi_intel)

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
