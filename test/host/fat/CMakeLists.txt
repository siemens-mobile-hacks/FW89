# SPDX-License-Identifier: MIT
#
# NuttX's FAT driver with FW89's patches (os/nuttx/patches), on card images that fsck.vfat checks.
enable_language(C)

set(NUTTX_SRC "${FW89_ROOT}/third_party/nuttx")
set(FAT_GEN "${CMAKE_CURRENT_BINARY_DIR}/nuttx")
set(FAT_SRC "${FAT_GEN}/fs/fat/fs_fat32.c" "${FAT_GEN}/fs/fat/fs_fat32dirent.c"
	"${FAT_GEN}/fs/fat/fs_fat32util.c")
file(GLOB FAT_DEPS CONFIGURE_DEPENDS "${NUTTX_SRC}/fs/fat/*.[ch]"
	"${FW89_ROOT}/os/nuttx/patches/*.patch")
add_custom_command(OUTPUT ${FAT_SRC}
	COMMAND "${FW89_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/patched_fat.py" "${NUTTX_SRC}"
		"${FW89_ROOT}/os/nuttx/patches" "${FAT_GEN}"
	DEPENDS patched_fat.py ${FAT_DEPS} VERBATIM)

add_executable(test_fat test_fat.c ${FAT_SRC})
set_target_properties(test_fat PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_fat PRIVATE shim "${FAT_GEN}/include" "${FAT_GEN}/fs/fat")
target_compile_options(test_fat PRIVATE -g -O1)
find_package(Threads REQUIRED)
target_link_libraries(test_fat PRIVATE Threads::Threads)
set_source_files_properties(test_fat.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
# NuttX's own warnings are not FW89's to fix.
set_source_files_properties(${FAT_SRC} PROPERTIES COMPILE_OPTIONS "-w")
foreach(fat 12 16 32)
	add_test(NAME fat.fat${fat} COMMAND "${FW89_PYTHON}"
		"${CMAKE_CURRENT_SOURCE_DIR}/run_fat_test.py" "$<TARGET_FILE:test_fat>" ${fat})
	set_tests_properties(fat.fat${fat} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
endforeach()
add_test(NAME fat.limits COMMAND "${FW89_PYTHON}"
	"${CMAKE_CURRENT_SOURCE_DIR}/run_limits_test.py" "$<TARGET_FILE:test_fat>")
set_tests_properties(fat.limits PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)

# lib/cardfat: what "Format card" writes.
add_executable(test_cardfat test_cardfat.c "${FW89_ROOT}/lib/cardfat/src/cardfat.c")
set_target_properties(test_cardfat PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_cardfat PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
target_include_directories(test_cardfat PRIVATE "${FW89_ROOT}/lib/cardfat/include")
target_compile_options(test_cardfat PRIVATE -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined
	-fno-sanitize-recover=all)
target_link_options(test_cardfat PRIVATE -fsanitize=address,undefined)
add_test(NAME fat.cardfat COMMAND test_cardfat)
add_test(NAME fat.cardfat_images COMMAND "${FW89_PYTHON}"
	"${CMAKE_CURRENT_SOURCE_DIR}/run_cardfat_test.py" "$<TARGET_FILE:test_cardfat>"
	"$<TARGET_FILE:test_fat>")
set_tests_properties(fat.cardfat_images PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
