# SPDX-License-Identifier: MIT
fw89_app(calculator calculator.c engine.c)
fw89_app(calendar calendar.c)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/zones.inc"
	COMMAND "${FW89_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/zones.py"
		"${CMAKE_CURRENT_BINARY_DIR}/zones.inc" DEPENDS zones.py VERBATIM)
set_source_files_properties(world_time.c PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/zones.inc")
fw89_app(converter converter.c)
fw89_app(date_calc date_calc.c)
fw89_app(stopwatch stopwatch.c)
fw89_app(countdown countdown.c)
fw89_app(world_time world_time.c)
if(TARGET fw89_app_world_time)
	target_include_directories(fw89_app_world_time PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
endif()
