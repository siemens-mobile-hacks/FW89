# SPDX-License-Identifier: MIT
#
# ui/: LVGL (third_party/lvgl, configured by ui/port/lv_conf.h), the generated theme, fonts and
# strings for this board (ui/ui.cmake), and the UI itself with its NuttX port. The app table
# (the apps/<name>/ that call fw89_app()) is added by the top-level CMakeLists.txt once every
# app is known.
include(${CMAKE_CURRENT_SOURCE_DIR}/ui.cmake)

fw89_ui_lvgl(fw89_lvgl)

set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen")
# RAM-boot payloads leave the CJK scripts out of the fonts (D66's owner amendment).
if(FW89_RAMBOOT)
	fw89_ui_generate("${gen}" ${FW89_BOARD} RAMBOOT)
else()
	fw89_ui_generate("${gen}" ${FW89_BOARD})
endif()

# The generated fonts are big tables from lv_font_conv; they get the layer's include check but
# not its warnings.
add_library(fw89_ui_assets STATIC ${FW89_UI_ASSETS})
target_compile_definitions(fw89_ui_assets PRIVATE LV_LVGL_H_INCLUDE_SIMPLE)
target_include_directories(fw89_ui_assets PUBLIC "${gen}")
target_link_libraries(fw89_ui_assets PUBLIC fw89_lvgl)
target_compile_options(fw89_ui_assets PRIVATE -w)

if(FW89_SGOLD_SHELL)
	add_library(fw89_ui STATIC ${FW89_UI_SOURCES} port/port_sgold.c appmgr/sgold_apps.c "${gen}/ui_tokens.h")
	target_include_directories(fw89_ui PUBLIC include PRIVATE "${gen}" "${FW89_ROOT}/sdk/src")
	foreach(service audiod mediad powerd telephony storaged)
		target_include_directories(fw89_ui PRIVATE "${FW89_ROOT}/services/${service}/include")
	endforeach()
	foreach(lib bus settings safefile)
		target_include_directories(fw89_ui PRIVATE "${FW89_ROOT}/lib/${lib}/include")
	endforeach()
	target_link_libraries(fw89_ui PUBLIC fw89_sdk PRIVATE fw89_sdk_impl fw89_bus fw89_ui_assets fw89_lvgl
		fw89_text fw89_platform)
	target_compile_definitions(fw89_ui PRIVATE _POSIX_C_SOURCE=200809L _GNU_SOURCE)
	add_dependencies(fw89_ui fw89_build_info_${FW89_BOARD})
	return()
endif()

add_library(fw89_ui STATIC ${FW89_UI_SOURCES} port/port_nuttx.c port/blend.c
	"${gen}/ui_tokens.h")
# A MIDlet's frame under a popup is converted to RGB565 here, a refresh at a time (D88).
set_source_files_properties(port/blend.c PROPERTIES COMPILE_OPTIONS "-marm;-O2")
target_include_directories(fw89_ui PUBLIC include PRIVATE "${gen}"
	"${FW89_ROOT}/services/telephony/include")
target_link_libraries(fw89_ui PUBLIC fw89_sdk fw89_sdk_impl PRIVATE fw89_ui_assets fw89_lvgl
	fw89_text fw89_bus fw89_settings fw89_storaged fw89_powerd fw89_platform fw89_audiod
	fw89_mediad fw89_safefile)
target_compile_definitions(fw89_ui PRIVATE _POSIX_C_SOURCE=200809L _GNU_SOURCE)
add_dependencies(fw89_ui fw89_build_info_${FW89_BOARD})
if(FW89_SGOLD_FULL AND NOT FW89_RAMBOOT)
	target_sources(fw89_ui PRIVATE port/sgold_format.c)
endif()
