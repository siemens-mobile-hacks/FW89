# SPDX-License-Identifier: MIT
enable_language(C)
set(storage "${FW89_ROOT}/services/storaged/src")
set(fat "${FW89_ROOT}/third_party/fatfs/source")
add_executable(test_usb test_usb.c "${storage}/usb_files.c" "${storage}/msc.c"
	"${fat}/ff.c" "${fat}/ffunicode.c")
target_include_directories(test_usb PRIVATE "${storage}" "${fat}" "${FW89_ROOT}/platform/include")
target_compile_options(test_usb PRIVATE -include "${storage}/usb_fat.h" -UNDEBUG)
target_link_options(test_usb PRIVATE -Wl,--wrap=statfs,--wrap=rename)
add_test(NAME usb.storage COMMAND test_usb)
