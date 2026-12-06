# SPDX-License-Identifier: MIT
#
# tools/mklfs under ASan/UBSan with the littlefs limits tools/fw89.py builds it with, and a Python
# test that round-trips directories through it on both boards' data geometries and checks its
# parameters against the NuttX side (data.defconfig, fw89_data.c).
enable_language(C)

set(FW89_MKLFS_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all
	-fno-omit-frame-pointer)
add_executable(mklfs "${FW89_ROOT}/tools/mklfs/mklfs.c" "${FW89_ROOT}/third_party/littlefs/lfs.c"
	"${FW89_ROOT}/third_party/littlefs/lfs_util.c")
set_target_properties(mklfs PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(mklfs PRIVATE "${FW89_ROOT}/third_party/littlefs")
target_compile_definitions(mklfs PRIVATE _DEFAULT_SOURCE LFS_NAME_MAX=32 LFS_FILE_MAX=2147483647
	LFS_ATTR_MAX=1022 LFS_NO_DEBUG LFS_NO_WARN)
target_compile_options(mklfs PRIVATE -g -O1 -Wall -Wextra -Werror ${FW89_MKLFS_SANITIZE})
target_link_options(mklfs PRIVATE ${FW89_MKLFS_SANITIZE})

add_test(NAME mklfs.test_mklfs
	COMMAND "${FW89_PYTHON}" -B -m unittest -v test_mklfs
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(mklfs.test_mklfs PROPERTIES ENVIRONMENT "MKLFS=$<TARGET_FILE:mklfs>")
