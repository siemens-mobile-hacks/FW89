# SPDX-License-Identifier: MIT
#
# lib/zones: time zones by region with their summer time (doc/ui/README.md, "Date and time"). Pure;
# test/host/lib/test_zones.c checks it.
set(zones_gen "${CMAKE_CURRENT_BINARY_DIR}/gen")
add_custom_command(OUTPUT "${zones_gen}/zones_table.c"
	COMMAND "${CMAKE_COMMAND}" -E make_directory "${zones_gen}"
	COMMAND "${FW89_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/zones.py" "${zones_gen}/zones_table.c"
	DEPENDS zones.py VERBATIM)
add_library(fw89_zones STATIC src/zones.c "${zones_gen}/zones_table.c")
target_include_directories(fw89_zones PUBLIC include PRIVATE src)
set_target_properties(fw89_zones PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
