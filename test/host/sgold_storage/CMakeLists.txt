# SPDX-License-Identifier: MIT
#
# The SGOLD phones' stock volumes (os/nuttx/boards/pmb887x/src/fw89_sgold_storage.c) with the sieffs
# driver on a NOR model at the phone's addresses: cuts of power, damage, and what must never be
# written. Without ASan: its shadow memory lies over those addresses.
enable_language(C)
find_package(Threads REQUIRED)

set(SGOLD_SANITIZE -fsanitize=undefined -fno-sanitize-recover=all)
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-sgold")
execute_process(COMMAND "${FW89_PYTHON}" -c
	"import boardgen, pathlib, sys; boardgen.r65_files(pathlib.Path(sys.argv[1]), shell=True, full=True)"
	"${gen}" WORKING_DIRECTORY "${FW89_ROOT}/tools/boardgen" COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
	"${FW89_ROOT}/tools/boardgen/boardgen.py" "${FW89_ROOT}/tools/boardgen/emit.py")

file(GLOB sieffs CONFIGURE_DEPENDS "${FW89_ROOT}/third_party/sieffs/src/*.c")
add_executable(test_sgold_storage test_sgold_storage.c "${gen}/board.c"
	"${FW89_ROOT}/platform/flashmap/flash_ops.c"
	"${FW89_ROOT}/os/nuttx/boards/pmb887x/src/fw89_disk_resize.c" ${sieffs})
set_target_properties(test_sgold_storage PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_sgold_storage PRIVATE _GNU_SOURCE)
target_include_directories(test_sgold_storage PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs" "${gen}"
	"${FW89_ROOT}/os/nuttx/boards/pmb887x/src" "${FW89_ROOT}/hal/include"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/third_party/sieffs/include")
target_compile_options(test_sgold_storage PRIVATE -g -O2 -UNDEBUG ${SGOLD_SANITIZE})
# The phone's addresses are 32 bits wide.
set_source_files_properties(test_sgold_storage.c PROPERTIES COMPILE_OPTIONS
	"-Wall;-Wextra;-Werror;-Wno-int-to-pointer-cast;-Wno-sign-compare;-Wno-unused-function;-Wno-unused-parameter")
target_link_options(test_sgold_storage PRIVATE ${SGOLD_SANITIZE})
target_link_libraries(test_sgold_storage PRIVATE Threads::Threads)
add_test(NAME sgold_storage.power_cuts COMMAND test_sgold_storage)
add_test(NAME sgold_storage.borders COMMAND test_sgold_storage borders)
add_test(NAME sgold_storage.resize COMMAND test_sgold_storage resize)
add_test(NAME sgold_storage.sk65 COMMAND test_sgold_storage sk65)
add_test(NAME sgold_storage.cf75 COMMAND test_sgold_storage cf75)

add_executable(test_disk_resize test_disk_resize.c
	"${FW89_ROOT}/os/nuttx/boards/pmb887x/src/fw89_disk_resize.c")
target_include_directories(test_disk_resize PRIVATE $<TARGET_PROPERTY:test_sgold_storage,INCLUDE_DIRECTORIES>)
target_compile_options(test_disk_resize PRIVATE -Wall -Wextra -Werror -Wno-unused-parameter)
add_test(NAME sgold_storage.disk_resize COMMAND test_disk_resize)
