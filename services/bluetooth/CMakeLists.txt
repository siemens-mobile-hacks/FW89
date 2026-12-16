# SPDX-License-Identifier: MIT
if(NOT FW89_SGOLD_FULL)
	add_library(fw89_bluetooth STATIC src/service.c src/link.c src/pan.c)
	target_include_directories(fw89_bluetooth PUBLIC include)
	target_link_libraries(fw89_bluetooth PUBLIC fw89_platform fw89_safefile)
	target_compile_definitions(fw89_bluetooth PRIVATE _POSIX_C_SOURCE=200809L)
endif()
