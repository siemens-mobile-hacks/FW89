# SPDX-License-Identifier: MIT
#
# lib/text: POSIX only. Used by the host tests and the firmware build.
add_library(fw89_text STATIC
	src/collate.c
	src/conv.c
	src/utf8.c
	src/json.c
)
set(text_targets fw89_text)
if("archives" IN_LIST FW89_PACKAGED)
	# Archive Manager needs an ARM copy of the UTF-8 helpers while the firmware uses Thumb.
	add_library(fw89_utf8_package STATIC src/utf8.c)
	list(APPEND text_targets fw89_utf8_package)
endif()
foreach(target IN LISTS text_targets)
	target_include_directories(${target} PUBLIC include)
	set_target_properties(${target} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
	target_compile_definitions(${target} PRIVATE _POSIX_C_SOURCE=200809L)
endforeach()
