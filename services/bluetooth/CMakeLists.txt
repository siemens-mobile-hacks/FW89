# SPDX-License-Identifier: MIT
if(FW89_BLUETOOTH)
	add_library(fw89_bluetooth STATIC src/audio.c src/avrcp.c src/remote.c src/speaker.c src/bluemoon.c src/service.c src/link.c src/pan.c src/sdp.c src/rfcomm.c
		src/inbox.c src/ssh_library.c)
	target_include_directories(fw89_bluetooth PUBLIC include)
	target_link_libraries(fw89_bluetooth PUBLIC fw89_aacenc fw89_platform fw89_safefile fw89_obex fw89_text PRIVATE fw89_storaged)
	target_compile_definitions(fw89_bluetooth PRIVATE _POSIX_C_SOURCE=200809L)
	include("${FW89_ROOT}/services/bluetooth/sbc.cmake")
	target_sources(fw89_bluetooth PRIVATE src/sbc_encoder.c "${sbc}/src/bits.c")
	target_include_directories(fw89_bluetooth PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${sbc}/include" "${sbc}/src")
	set_source_files_properties(src/audio.c src/speaker.c src/service.c src/link.c PROPERTIES COMPILE_OPTIONS "-O2;-marm")
	set_source_files_properties(src/sbc_encoder.c "${sbc}/src/bits.c"
		PROPERTIES COMPILE_OPTIONS "-O2;-marm;-w")
endif()
