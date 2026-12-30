# SPDX-License-Identifier: MIT
if(FW89_SGOLD_SHELL)
	add_library(fw89_init OBJECT src/sgold.c)
	target_link_libraries(fw89_init PRIVATE fw89_ui fw89_platform)
	return()
endif()
#
# services/init: fw89_main, the init task. Firmware build only. An object library, so the image
# links fw89_main even though only NuttX's libraries refer to it.
#
# It starts the UI (ui/include/ui/ui.h) after the bus check, before the DSP. Application builds read
# commands from the console (src/debug_cmd.c; power and time in src/power_cmd.c); the display
# test calls the display and DSP platform APIs (platform/include), which the chip's NuttX library
# provides. The /data tests (src/data_test.c) write through lib/safefile and lib/settings.
# src/svc_test.c is the SVC behaviour test (D17). src/net_cmd.c ("fw89 net status") and
# src/httpd.c ("fw89 httpd", a test page on the loopback address) need the network
# stack every FW89 configuration has (configs/common/net.defconfig).
# The image carries files as the ROMFS image the board mounts on /rom (tools/romfs.py,
# os/nuttx/boards/pmb887x/src/fw89_rom.c; D68), so that nothing is copied to /data: the icon packs
# (D149) and, in builds with Java, the MIDP classes.
add_library(fw89_init OBJECT src/fw89_main.c)
if(NOT FW89_SGOLD_FULL OR FW89_DIAGNOSTICS)
	target_sources(fw89_init PRIVATE
		src/debug_cmd.c
		src/cpu_cmd.c
		src/display_test.c
		src/backlight_stress.c
		src/key_log.c
		src/data_test.c
		src/dsp_cmd.c
		src/card_cmd.c
		src/audio_cmd.c
		src/decode_cmd.c
		src/media_cmd.c
		src/power_cmd.c
		src/svc_test.c
		src/net_cmd.c
		src/httpd.c
		src/httpd_tls.c
		src/ff_bench.c
	)
	target_link_libraries(fw89_init PRIVATE ${FW89_VIDEO_CORE})
endif()
if(FW89_BLUETOOTH)
	if(NOT FW89_SGOLD_FULL OR FW89_DIAGNOSTICS)
		target_sources(fw89_init PRIVATE src/bt_cmd.c)
	endif()
	target_link_libraries(fw89_init PUBLIC fw89_bluetooth fw89_audiod_headset)
endif()
target_link_libraries(fw89_init PUBLIC fw89_bus fw89_platform fw89_safefile fw89_settings fw89_ui
	fw89_storaged fw89_audiod_dsp fw89_mediad_daemon fw89_powerd fw89_obexd fw89_path)
target_include_directories(fw89_init PUBLIC src)
target_compile_definitions(fw89_init PRIVATE _POSIX_C_SOURCE=200809L)
# Application images include the TLS test server: Mbed TLS and
# the SDK's TLS client it shares its random source and the test CA's trust with.
if(FW89_DIAGNOSTICS)
	target_link_libraries(fw89_init PRIVATE fw89_lz4 fw89_miniz)
	target_sources(fw89_init PRIVATE
		src/adb/protocol.c src/adb/service.c src/adb/sync.c src/adb/serial.c
		src/adb/worker.c src/adb/screenshot.c src/adb/control.c src/adb/install.c src/adb/transport.c)
	if(TARGET fw89_usb)
		target_link_libraries(fw89_init PRIVATE fw89_usb)
		target_compile_definitions(fw89_init PRIVATE FW89_ADB_USB=1)
	endif()
	if(FW89_BLUETOOTH)
		target_compile_definitions(fw89_init PRIVATE FW89_ADB_PAN=1)
		target_sources(fw89_init PRIVATE src/adb/signature.c src/adb/internet.c)
	endif()
	if(NOT FW89_SGOLD_FULL)
		target_sources(fw89_init PRIVATE src/dsp_bench.c)
		target_link_libraries(fw89_init PRIVATE ${FW89_VIDEO_CORE})
	endif()
	# fw89 camera-dump and camera-bench: siecamera itself is in the chip's NuttX library.
	if(FW89_DIRECT_CAMERA)
		target_sources(fw89_init PRIVATE src/camera_cmd.c)
		target_compile_definitions(fw89_init PRIVATE FW89_DIRECT_CAMERA=1)
		target_include_directories(fw89_init PRIVATE "${FW89_ROOT}/third_party/siecamera/include")
		target_link_libraries(fw89_init PRIVATE fw89_aacenc fw89_encode)
	endif()
	if(FW89_HAS_CAMERA)
		target_sources(fw89_init PRIVATE src/camera_record_cmd.c)
		target_compile_definitions(fw89_init PRIVATE FW89_HAS_CAMERA=1)
	endif()
	target_link_libraries(fw89_init PUBLIC fw89_sdk_impl fw89_mbedtls)
endif()
if(FW89_TELEPHONY)
	target_link_libraries(fw89_init PUBLIC fw89_telephony)
	target_compile_definitions(fw89_init PRIVATE FW89_TELEPHONY=1)
endif()
if(FW89_JAVA)
	if(NOT FW89_SGOLD_FULL OR FW89_DIAGNOSTICS)
		target_sources(fw89_init PRIVATE src/java_cmd.c)
	endif()
	target_link_libraries(fw89_init PUBLIC fw89_javad)
	target_include_directories(fw89_init PRIVATE "${FW89_ROOT}/services/java/include")
endif()
set(rom_files)
if(FW89_JAVA AND NOT FW89_JAVA_PACKAGE)
	list(APPEND rom_files "${FW89_ROOT}/build/midp20/midp20.jar")
endif()
# The 8 MiB S66 RAM image needs its SDRAM for the heap.
if(NOT FW89_ICONS_PACKAGE AND NOT (FW89_SGOLD_FULL AND FW89_RAMBOOT))
	include("${FW89_ROOT}/ui/icon_packs.cmake")
	fw89_icon_packs(icon_packs "${CMAKE_CURRENT_BINARY_DIR}/icons" ${FW89_BOARD})
	list(APPEND rom_files ${icon_packs})
endif()
if(rom_files)
	set(rom_img "${CMAKE_CURRENT_BINARY_DIR}/rom.img")
	set(rom_asm "${CMAKE_CURRENT_BINARY_DIR}/rom_data.S")
	add_custom_command(OUTPUT "${rom_img}" "${rom_asm}"
		COMMAND "${FW89_PYTHON}" "${PROJECT_SOURCE_DIR}/tools/romfs.py"
		        --img "${rom_img}" --asm "${rom_asm}" ${rom_files}
		DEPENDS ${rom_files} "${PROJECT_SOURCE_DIR}/tools/romfs.py")
	target_sources(fw89_init PRIVATE "${rom_asm}")
endif()
