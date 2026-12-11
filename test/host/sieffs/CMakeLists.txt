# SPDX-License-Identifier: MIT
#
# The sieffs driver of /data (third_party/sieffs) on a synthetic volume in RAM: what FW89 relies on
# (test_sieffs.c).
enable_language(C)

set(SIEFFS_DIR "${FW89_ROOT}/third_party/sieffs")
file(GLOB SIEFFS_SRC CONFIGURE_DEPENDS "${SIEFFS_DIR}/src/*.c")
set(SIEFFS_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

add_executable(test_sieffs test_sieffs.c ${SIEFFS_SRC})
set_target_properties(test_sieffs PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sieffs PRIVATE "${SIEFFS_DIR}/include" "${SIEFFS_DIR}/src")
target_compile_options(test_sieffs PRIVATE -g -O1 ${SIEFFS_SANITIZE})
set_source_files_properties(test_sieffs.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
target_link_options(test_sieffs PRIVATE ${SIEFFS_SANITIZE})
add_test(NAME sieffs.test_sieffs COMMAND test_sieffs)
set_tests_properties(sieffs.test_sieffs PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
