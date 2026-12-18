# SPDX-License-Identifier: MIT
if(FW89_SGOLD_SHELL)
	add_library(fw89_lodepng STATIC "${FW89_ROOT}/third_party/lodepng/lodepng.c")
	target_include_directories(fw89_lodepng PUBLIC "${FW89_ROOT}/third_party/lodepng")
	target_compile_definitions(fw89_lodepng PUBLIC LODEPNG_NO_COMPILE_ENCODER
		LODEPNG_NO_COMPILE_DISK LODEPNG_NO_COMPILE_ANCILLARY_CHUNKS LODEPNG_NO_COMPILE_CPP)
	target_compile_options(fw89_lodepng PRIVATE -w)
	add_library(fw89_sdk_impl STATIC src/port.c src/inflate.c src/audio.c src/telephony.c)
	target_include_directories(fw89_sdk_impl PRIVATE "${FW89_ROOT}/services/audiod/include"
		"${FW89_ROOT}/services/telephony/include" "${FW89_ROOT}/platform/include")
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_sdk fw89_lodepng fw89_bus fw89_audiod)
	return()
endif()
#
# sdk/: the SDK's implementation outside ui/ (sdk/README.md). Its public headers are the
# fw89_sdk interface target of the top-level CMakeLists.txt; the UI calls (fw89/ui.h, the
# timers, events and phone settings) are implemented in ui/, which links this library.
# src/tls.c is the TLS client of fw89/tls.h on Mbed TLS (third_party/tls, third_party/mbedtls),
# with the root bundle of assets/tls/cacert.pem as the build generates it. src/inflate.c is
# fw89_inflate on lodepng's inflate (fw89_lodepng, services/mediad).
# The build fails when sdk/fw89_api_table.h no longer matches the headers.
set(stamp "${CMAKE_CURRENT_BINARY_DIR}/api_table.checked")
file(GLOB headers CONFIGURE_DEPENDS "${FW89_ROOT}/sdk/include/fw89/*.h")
add_custom_command(OUTPUT "${stamp}"
	COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/gen_api_table.py" --check
	COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
	DEPENDS "${FW89_ROOT}/tools/sdk/gen_api_table.py" "${FW89_ROOT}/sdk/fw89_api_table.h" ${headers}
	COMMENT "SDK function table check" VERBATIM)
add_custom_target(fw89_sdk_api_check DEPENDS "${stamp}")

fw89_tls_roots(FW89_TLS_ROOTS_C)
add_library(fw89_sdk_impl STATIC
	src/api_table.c
	src/archive.c
	src/audio.c
	src/cell.c
	src/bluetooth.c
	src/fs.c
	src/inflate.c
	src/java.c
	src/picture.c
	src/media.c
	src/port.c
	src/settings.c
	src/surface.c
	src/telephony.c
	src/text.c
	src/tls.c
	src/video.c
	${FW89_TLS_ROOTS_C}
)
add_dependencies(fw89_sdk_impl fw89_sdk_api_check)
target_include_directories(fw89_sdk_impl PUBLIC src PRIVATE . "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(fw89_sdk_impl PUBLIC fw89_sdk PRIVATE fw89_settings fw89_safefile fw89_path
	fw89_text fw89_bus fw89_audiod fw89_mediad fw89_platform fw89_java_core PRIVATE fw89_mbedtls
	fw89_archive fw89_lodepng fw89_picture fw89_video)
if(FW89_TELEPHONY)
	target_compile_definitions(fw89_sdk_impl PRIVATE FW89_SDK_MESSAGING)
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_telephony_if)
else()
	# telephony.c compiles without the stack too: the headers alone
	target_include_directories(fw89_sdk_impl PRIVATE "${FW89_ROOT}/services/telephony/include")
endif()
target_compile_definitions(fw89_sdk_impl PRIVATE _POSIX_C_SOURCE=200809L)
if(TARGET fw89_bluetooth)
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_bluetooth)
	target_compile_definitions(fw89_sdk_impl PRIVATE FW89_SDK_BLUETOOTH)
endif()
