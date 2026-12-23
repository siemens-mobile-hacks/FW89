# SPDX-License-Identifier: MIT
enable_language(C)
set(storage "${FW89_ROOT}/services/storaged/src")
set(fat "${FW89_ROOT}/third_party/fatfs/source")
# The second one keeps next to nothing in RAM.
foreach(name test_usb test_usb_spill)
	add_executable(${name} test_usb.c "${storage}/usb_files.c" "${storage}/msc.c"
		"${fat}/ff.c" "${fat}/ffunicode.c")
	target_include_directories(${name} PRIVATE "${storage}" "${fat}" "${FW89_ROOT}/platform/include")
	target_compile_options(${name} PRIVATE -include "${storage}/usb_fat.h" -UNDEBUG)
	target_link_options(${name} PRIVATE -Wl,--wrap=statfs,--wrap=rename,--wrap=write,--wrap=fsync)
endforeach()
target_compile_definitions(test_usb_spill PRIVATE RAM_SECTORS=64)
add_test(NAME usb.storage COMMAND test_usb)
add_test(NAME usb.spill COMMAND test_usb_spill)
