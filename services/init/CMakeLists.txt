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
# It starts the UI (ui/include/ui/ui.h) after the bus check and the DSP. Debug builds read
# commands from the console (src/debug_cmd.c; power and time in src/power_cmd.c); the display
# test calls the display and DSP platform APIs (platform/include), which the chip's NuttX library
# provides. The /data tests (src/data_test.c) write through lib/safefile and lib/settings.
# src/svc_test.c is the SVC behaviour test (T4.4, D17). src/net_cmd.c ("fw89 net status") and
# src/httpd.c ("fw89 httpd", the browser's test page on the loopback address) need the network
# stack every FW89 configuration has (configs/common/net.defconfig).
# Builds with Java carry the MIDP classes as the ROMFS image the board mounts on /rom
# (tools/romfs.py, os/nuttx/boards/pmb887x/src/fw89_rom.c; D68): nothing is copied to /data.
add_library(fw89_init OBJECT src/fw89_main.c)
if(NOT FW89_SGOLD_FULL OR CMAKE_BUILD_TYPE STREQUAL "Debug")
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
if(NOT FW89_SGOLD_FULL)
	target_sources(fw89_init PRIVATE src/bt_cmd.c)
	target_link_libraries(fw89_init PUBLIC fw89_bluetooth)
endif()
target_link_libraries(fw89_init PUBLIC fw89_bus fw89_platform fw89_safefile fw89_settings fw89_ui
	fw89_storaged fw89_audiod_dsp fw89_mediad_daemon fw89_powerd fw89_obexd)
target_include_directories(fw89_init PUBLIC src)
target_compile_definitions(fw89_init PRIVATE _POSIX_C_SOURCE=200809L)
# Debug builds (CMAKE_C_FLAGS_DEBUG defines FW89_DEBUG) have the TLS test server: Mbed TLS and
# the SDK's TLS client it shares its random source and the test CA's trust with.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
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
	target_link_libraries(fw89_init PUBLIC fw89_sdk_impl fw89_mbedtls)
endif()
if(FW89_TELEPHONY)
	target_link_libraries(fw89_init PUBLIC fw89_telephony)
	target_compile_definitions(fw89_init PRIVATE FW89_TELEPHONY=1)
endif()
if(FW89_JAVA)
	if(NOT FW89_SGOLD_FULL OR CMAKE_BUILD_TYPE STREQUAL "Debug")
		target_sources(fw89_init PRIVATE src/java_cmd.c)
	endif()
	target_link_libraries(fw89_init PUBLIC fw89_javad)
	target_include_directories(fw89_init PRIVATE "${FW89_ROOT}/services/java/include")
	set(midp_jar "${FW89_ROOT}/build/midp20/midp20.jar")
	set(rom_img "${CMAKE_CURRENT_BINARY_DIR}/rom.img")
	set(rom_asm "${CMAKE_CURRENT_BINARY_DIR}/rom_data.S")
	add_custom_command(OUTPUT "${rom_img}" "${rom_asm}"
		COMMAND "${FW89_PYTHON}" "${PROJECT_SOURCE_DIR}/tools/romfs.py"
		        --img "${rom_img}" --asm "${rom_asm}" "${midp_jar}"
		DEPENDS "${midp_jar}" "${PROJECT_SOURCE_DIR}/tools/romfs.py")
	target_sources(fw89_init PRIVATE "${rom_asm}")
endif()
