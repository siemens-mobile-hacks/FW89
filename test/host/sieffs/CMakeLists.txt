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

# NuttX's binding (os/nuttx/patches), run on stand-ins for NuttX (test_binding.c, stubs/).
file(GLOB NUTTX_PATCHES CONFIGURE_DEPENDS "${FW89_ROOT}/os/nuttx/patches/*.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${NUTTX_PATCHES})
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen")
file(REMOVE_RECURSE "${gen}")
file(MAKE_DIRECTORY "${gen}/nuttx")
foreach(patch ${NUTTX_PATCHES})
	execute_process(COMMAND ${CMAKE_COMMAND} -E env --unset=GIT_DIR --unset=GIT_WORK_TREE
		--unset=GIT_INDEX_FILE "GIT_CEILING_DIRECTORIES=${gen}"
		git apply --include=fs/sieffs/* --include=fs/vfs/fs_raiselock.c
		--include=include/nuttx/fs/raiselock.h "${patch}"
		WORKING_DIRECTORY "${gen}/nuttx" COMMAND_ERROR_IS_FATAL ANY)
endforeach()
file(CREATE_LINK "${SIEFFS_DIR}" "${gen}/nuttx/fs/sieffs/sieffs" SYMBOLIC)
file(CREATE_LINK "${FW89_ROOT}" "${gen}/fw89" SYMBOLIC)

add_executable(test_binding test_binding.c "${gen}/nuttx/fs/sieffs/sieffs_vfs.c"
	"${gen}/nuttx/fs/vfs/fs_raiselock.c" ${SIEFFS_SRC}
	"${FW89_ROOT}/os/nuttx/boards/pmb887x/src/fw89_usb_snapshot.c")
set_target_properties(test_binding PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_binding PRIVATE _GNU_SOURCE)
target_include_directories(test_binding PRIVATE stubs "${gen}/nuttx/include" "${SIEFFS_DIR}/include" "${SIEFFS_DIR}/src"
	"${FW89_ROOT}/platform/include")
target_compile_options(test_binding PRIVATE -g -O2 ${SIEFFS_SANITIZE} -ffunction-sections)
set_source_files_properties(test_binding.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
# The USB disk's entry points ask NuttX for more than the stand-ins have.
target_link_options(test_binding PRIVATE ${SIEFFS_SANITIZE} -Wl,--gc-sections)
foreach(phone el71 s68 s75 s66 sk65)
	set(tests fill small regrow pieces protect erase turns)
	if(phone STREQUAL sk65) # its ids run out first
		set(tests small)
	endif()
	if(phone STREQUAL el71) # the same for all
		list(APPEND tests priority)
	endif()
	foreach(what ${tests})
		add_test(NAME sieffs.binding.${what}.${phone} COMMAND test_binding ${phone} ${what})
		set_tests_properties(sieffs.binding.${what}.${phone} PROPERTIES TIMEOUT 600 ENVIRONMENT
			"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	endforeach()
endforeach()

# The lock of the FAT and sieffs volumes, with threads that wait for several.
add_executable(test_raiselock test_raiselock.c "${gen}/nuttx/fs/vfs/fs_raiselock.c")
set_target_properties(test_raiselock PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_raiselock PRIVATE stubs "${gen}/nuttx/include")
target_compile_options(test_raiselock PRIVATE -g -O1 -Wall -Wextra -Werror ${SIEFFS_SANITIZE})
target_link_options(test_raiselock PRIVATE ${SIEFFS_SANITIZE})
add_test(NAME sieffs.test_raiselock COMMAND test_raiselock)
