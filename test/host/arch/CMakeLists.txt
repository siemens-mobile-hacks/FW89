# SPDX-License-Identifier: MIT
#
# The NuttX arch's register-free parts on the host, with ASan and UBSan: the tick's arithmetic. The chip's
# memcpy and memset under qemu-arm.
enable_language(C)

set(FW89_ARCH_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all
	-fno-omit-frame-pointer)

add_executable(test_tick test_tick.c)
set_target_properties(test_tick PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_tick PRIVATE "${FW89_ROOT}/os/nuttx/arch/pmb887x")
target_compile_options(test_tick PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_ARCH_SANITIZE})
target_link_options(test_tick PRIVATE ${FW89_ARCH_SANITIZE})
add_test(NAME arch.test_tick COMMAND test_tick)

find_program(FW89_ARM_GCC arm-none-eabi-gcc)
find_program(FW89_QEMU_ARM qemu-arm)
if(FW89_ARM_GCC AND FW89_QEMU_ARM)
	set(_elf "${CMAKE_CURRENT_BINARY_DIR}/test_memcpy.elf")
	set(_sources "${FW89_ROOT}/test/arm/libc/test_memcpy.c"
		"${FW89_ROOT}/os/nuttx/arch/pmb887x/pmb887x_memcpy.S"
		"${FW89_ROOT}/os/nuttx/arch/pmb887x/pmb887x_memset.S")
	add_custom_command(OUTPUT "${_elf}"
		COMMAND "${FW89_ARM_GCC}" -mcpu=arm926ej-s -marm -O1 -fno-builtin --specs=rdimon.specs
			-Wl,-Ttext-segment=0x100000 -Dmemcpy=fw89_memcpy -Dmemset=fw89_memset ${_sources}
			-o "${_elf}"
		DEPENDS ${_sources}
		VERBATIM)
	add_custom_target(arch_arm_memcpy ALL DEPENDS "${_elf}")
	add_test(NAME arch.arm_memcpy COMMAND "${FW89_QEMU_ARM}" -cpu arm926 "${_elf}")
endif()
