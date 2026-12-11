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

# The RAM-boot image check (hal/src/boot/imgcheck_core.c, doc/ramboot.md "Image check"); the
# payload mode is used by test/host/tools/test_ramboot.py against mkram's tables.
add_executable(test_imgcheck test_imgcheck.c "${FW89_ROOT}/hal/src/boot/imgcheck_core.c")
set_target_properties(test_imgcheck PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_imgcheck PRIVATE "${FW89_ROOT}/hal/src/boot")
target_compile_options(test_imgcheck PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_HAL_SANITIZE})
target_link_options(test_imgcheck PRIVATE ${FW89_HAL_SANITIZE})
add_test(NAME hal.test_imgcheck COMMAND test_imgcheck)
