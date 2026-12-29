# SPDX-License-Identifier: MIT
#
# services/storaged: mounts the memory card at /card (storaged/storaged.h). Firmware build only:
# it calls platform/sd, which the chip's NuttX library provides.
add_library(fw89_storaged STATIC src/storaged.c)
target_include_directories(fw89_storaged PUBLIC include)
target_link_libraries(fw89_storaged PUBLIC fw89_bus fw89_platform PRIVATE fw89_cardfat)
target_compile_definitions(fw89_storaged PRIVATE _POSIX_C_SOURCE=200809L)
if(TARGET fw89_usb)
	set(fatfs "${FW89_ROOT}/third_party/fatfs/source")
	add_library(fw89_usb_fat STATIC "${fatfs}/ff.c" "${fatfs}/ffunicode.c")
	target_include_directories(fw89_usb_fat PUBLIC "${fatfs}")
	target_compile_options(fw89_usb_fat PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/src/usb_fat.h")
	target_sources(fw89_storaged PRIVATE src/usb_worker.c src/msc.c src/usb_files.c)
	target_link_libraries(fw89_storaged PRIVATE fw89_usb fw89_usb_fat fw89_obexd fw89_settings)
	target_compile_definitions(fw89_storaged PRIVATE STORAGED_HAS_USB=1)
endif()
