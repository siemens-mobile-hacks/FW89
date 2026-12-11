# SPDX-License-Identifier: MIT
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
# stack every FW89 configuration has (configs/common/net.defconfig). RAM builds with --samples add
# src/ram_samples.c and the samples it writes to /data/music/samples (tools/ramboot/samples_asm.py).
# RAM builds with Java carry the MIDP classes the same way (src/ram_java.c): their /data is the
# phone's own FFS, which has no /data/java/lib/midp20.jar.
add_library(fw89_init OBJECT
	src/fw89_main.c
	src/debug_cmd.c
	src/cpu_cmd.c
	src/display_test.c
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
)
target_link_libraries(fw89_init PUBLIC fw89_bus fw89_platform fw89_safefile fw89_settings fw89_ui
	fw89_storaged fw89_audiod_dsp fw89_mediad_daemon fw89_powerd fw89_obexd)
target_include_directories(fw89_init PUBLIC src)
target_compile_definitions(fw89_init PRIVATE _POSIX_C_SOURCE=200809L FW89_BOARD_NAME="${FW89_BOARD}")
# Debug builds (CMAKE_C_FLAGS_DEBUG defines FW89_DEBUG) have the TLS test server: Mbed TLS and
# the SDK's TLS client it shares its random source and the test CA's trust with.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
	target_link_libraries(fw89_init PUBLIC fw89_sdk_impl fw89_mbedtls)
endif()
if(FW89_RAMBOOT_SAMPLES)
	file(GLOB samples LIST_DIRECTORIES false CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/assets/samples/*.*")
	set(samples_asm "${CMAKE_CURRENT_BINARY_DIR}/ram_samples_data.S")
	add_custom_command(OUTPUT "${samples_asm}"
		COMMAND "${FW89_PYTHON}" "${PROJECT_SOURCE_DIR}/tools/ramboot/samples_asm.py" --out "${samples_asm}" ${samples}
		DEPENDS ${samples} "${PROJECT_SOURCE_DIR}/tools/ramboot/samples_asm.py")
	target_sources(fw89_init PRIVATE src/ram_samples.c "${samples_asm}")
	target_compile_definitions(fw89_init PRIVATE FW89_RAMBOOT_SAMPLES=1)
endif()
if(FW89_TELEPHONY)
	target_link_libraries(fw89_init PUBLIC fw89_telephony)
	target_compile_definitions(fw89_init PRIVATE FW89_TELEPHONY=1)
endif()
if(FW89_JAVA)
	target_sources(fw89_init PRIVATE src/java_cmd.c)
	target_link_libraries(fw89_init PUBLIC fw89_javad)
	target_include_directories(fw89_init PRIVATE "${FW89_ROOT}/services/java/include")
	if(FW89_RAMBOOT)
		set(midp_jar "${FW89_ROOT}/build/midp20/midp20.jar")
		set(java_asm "${CMAKE_CURRENT_BINARY_DIR}/ram_java_data.S")
		add_custom_command(OUTPUT "${java_asm}"
			COMMAND "${FW89_PYTHON}" "${PROJECT_SOURCE_DIR}/tools/ramboot/samples_asm.py"
			        --symbol ram_java_lib --out "${java_asm}" "${midp_jar}"
			DEPENDS "${midp_jar}" "${PROJECT_SOURCE_DIR}/tools/ramboot/samples_asm.py")
		target_sources(fw89_init PRIVATE src/ram_java.c "${java_asm}")
		target_compile_definitions(fw89_init PRIVATE FW89_RAMBOOT_JAVA=1)
	endif()
endif()
