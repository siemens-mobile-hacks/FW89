# SPDX-License-Identifier: MIT
#
# The NuttX arch's register-free parts on the host, with ASan and UBSan: the tick's arithmetic.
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
