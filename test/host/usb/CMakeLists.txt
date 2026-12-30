# SPDX-License-Identifier: MIT
enable_language(C)
set(storage "${FW89_ROOT}/services/storaged/src")
set(fat "${FW89_ROOT}/third_party/fatfs/source")
# The second one keeps next to nothing in RAM.
foreach(name test_usb test_usb_spill)
	add_executable(${name} test_usb.c "${storage}/usb_files.c" "${storage}/msc.c"
		"${fat}/ff.c" "${fat}/ffunicode.c")
	target_include_directories(${name} PRIVATE "${storage}" "${fat}" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/lib/usb/include")
	target_compile_options(${name} PRIVATE -include "${storage}/usb_fat.h" -UNDEBUG)
	target_link_options(${name} PRIVATE -Wl,--wrap=statfs,--wrap=rename,--wrap=write,--wrap=fsync)
endforeach()
target_compile_definitions(test_usb_spill PRIVATE RAM_SECTORS=64)
add_test(NAME usb.storage COMMAND test_usb)
add_test(NAME usb.spill COMMAND test_usb_spill)
# The phone changes files meanwhile: the snapshot on the sieffs driver, with a volume in RAM.
set(sieffs "${FW89_ROOT}/third_party/sieffs")
set(board "${FW89_ROOT}/os/nuttx/boards/pmb887x/src")
file(GLOB sieffs_src CONFIGURE_DEPENDS "${sieffs}/src/*.c")
add_executable(test_usb_both test_usb_both.c volume.c "${board}/fw89_usb_snapshot.c"
	usb_files_volume.c "${fat}/ff.c" "${fat}/ffunicode.c" ${sieffs_src})
target_include_directories(test_usb_both PRIVATE "${storage}" "${fat}" "${board}"
	"${FW89_ROOT}/platform/include" "${sieffs}/include" "${sieffs}/src")
target_compile_options(test_usb_both PRIVATE -g -O1 -UNDEBUG -fsanitize=address,undefined
	-fno-sanitize-recover=all)
target_link_options(test_usb_both PRIVATE -fsanitize=address,undefined)
target_compile_definitions(test_usb_both PRIVATE RAM_SECTORS=256)
target_compile_options(test_usb_both PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/usb_fat_chmod.h")
add_test(NAME usb.both COMMAND test_usb_both)
set_tests_properties(usb.both PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
