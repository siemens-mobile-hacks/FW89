# SPDX-License-Identifier: MIT
#
# Building the UI, shared by the firmware (ui/CMakeLists.txt) and the host tests
# (test/host/ui/CMakeLists.txt).
#
#   fw89_ui_generate(<dir> <board> [RAMBOOT])   the generated sources of a board's density, into
#                       <dir>; RAMBOOT leaves the fonts' flash_only ranges out (kana, kanji,
#                       Hangul: tools/fonts/fonts.toml):
#       ui_tokens.h     tools/ui/gen_theme.py, from doc/ui/tokens.json
#       ui_fonts.h, ui_font_*.c  the fonts and icon fonts, by the density's fontSource in
#                       doc/ui/tokens.json (--list names the files at configure time):
#         noto (regular, EL71): tools/ui/gen_icons.py makes icons.ttf from
#                       assets/icons/phosphor, tools/fonts/build_fonts.py converts it and the
#                       Noto subsets of assets/fonts
#         pixel (compact, S75, D35): tools/fonts/build_pixel_fonts.py converts the bitmap fonts
#                       of tools/fonts/pixel.toml (assets/fonts/pixel), tools/ui/gen_pixel_icons.py
#                       the pixel-art icons of assets/icons/pixel, both at 1 bpp
#       ui_strings.[ch] tools/i18n/gen_strings.py, from assets/strings
#       ui_images.[ch]  tools/ui/gen_images.py: wallpaper and boot image, from doc/ui/tokens.json
#                       and assets/images/boot
#       fw89_build.h    tools/buildinfo.py: the phone and the build for fw89_device_info(), by
#                       target fw89_build_info_<board>, which runs on every build (the git commit)
#     and sets FW89_UI_ASSETS (the fonts, strings and images, C files compiled without warnings)
#     in the caller.
#   fw89_ui_lvgl(<target>)  LVGL as a static library with ui/port/lv_conf.h.
#   FW89_UI_SOURCES         ui/'s portable sources (not the port).
#   fw89_ui_apps_table(<file> <app>...)  writes the app table for the named apps.
#
# The generators run with the project's venv (tools/requirements.txt: fontTools) and node
# (tools/fonts/node_modules: lv_font_conv); scripts/setup-toolchain.sh installs both.

set(FW89_UI_DIR "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(FW89_UI_ROOT "${FW89_UI_DIR}/.." ABSOLUTE)
# The venv is per tree (each worktree runs scripts/setup-toolchain.sh). Without one, CMake's
# Python is taken only when it has fontTools itself.
set(FW89_UI_PYTHON "")
if(EXISTS "${FW89_UI_ROOT}/.venv/bin/python")
	set(FW89_UI_PYTHON "${FW89_UI_ROOT}/.venv/bin/python")
else()
	execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import fontTools.ttLib"
		RESULT_VARIABLE _fw89_no_fonttools OUTPUT_QUIET ERROR_QUIET)
	if(NOT _fw89_no_fonttools)
		set(FW89_UI_PYTHON "${Python3_EXECUTABLE}")
	endif()
endif()
if(NOT FW89_UI_PYTHON)
	message(FATAL_ERROR "no Python with fontTools for the UI generators: ${FW89_UI_ROOT}/.venv does "
		"not exist and ${Python3_EXECUTABLE} has no fontTools. Run scripts/setup-toolchain.sh in "
		"this tree (doc/development.md, Setup)")
endif()

set(FW89_UI_SOURCES
	${FW89_UI_DIR}/appmgr/appmgr.c
	${FW89_UI_DIR}/appmgr/call.c
	${FW89_UI_DIR}/appmgr/ussd.c
	${FW89_UI_DIR}/appmgr/core.c
	${FW89_UI_DIR}/appmgr/packaged.c
	${FW89_UI_DIR}/appmgr/screen.c
	${FW89_UI_DIR}/appmgr/state.c
	${FW89_UI_DIR}/appmgr/wallpaper.c
	${FW89_UI_DIR}/chrome/chrome.c
	${FW89_UI_DIR}/chrome/layer.c
	${FW89_UI_DIR}/i18n/i18n.c
	${FW89_UI_DIR}/textinput/multitap.c
	${FW89_UI_DIR}/theme/theme.c
	${FW89_UI_DIR}/widgets/editor.c
	${FW89_UI_DIR}/widgets/list.c
	${FW89_UI_DIR}/widgets/mtline.c
	${FW89_UI_DIR}/widgets/terminal.c
	${FW89_UI_DIR}/sdk/sdk_ui.c
	${FW89_UI_DIR}/widgets/overlay.c
	${FW89_UI_DIR}/widgets/panel.c
	${FW89_UI_DIR}/widgets/row.c
	${FW89_UI_DIR}/widgets/text.c
)

function(fw89_ui_generate dir board)
	set(root "${FW89_UI_ROOT}")
	set(py "${FW89_UI_PYTHON}")
	set(ram_boot)
	if("RAMBOOT" IN_LIST ARGN)
		set(ram_boot --ram-boot)
	endif()
	# The 132x176 phones and their shared image (boards/images.toml, D84) are compact.
	if(board MATCHES "^(s66|s75|s68|sgold-132x176|sgold2-132x176)$")
		set(density compact)
	else()
		set(density regular)
	endif()
	file(GLOB strings CONFIGURE_DEPENDS "${root}/assets/strings/*.toml")
	add_custom_command(OUTPUT "${dir}/ui_tokens.h"
		COMMAND "${py}" "${root}/tools/ui/gen_theme.py" --density ${density} --out "${dir}"
		DEPENDS "${root}/tools/ui/gen_theme.py" "${root}/doc/ui/tokens.json"
		COMMENT "UI theme (${board})" VERBATIM)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
		"${root}/tools/fonts/build_fonts.py" "${root}/tools/fonts/build_pixel_fonts.py"
		"${root}/tools/fonts/fontcfg.py"
		"${root}/tools/fonts/fonts.toml" "${root}/tools/fonts/pixel.toml" "${root}/doc/ui/tokens.json")
	execute_process(COMMAND "${py}" "${root}/tools/fonts/build_fonts.py" --density ${density} --source
		OUTPUT_VARIABLE font_source OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
	if(font_source STREQUAL "pixel")
		execute_process(COMMAND "${py}" "${root}/tools/fonts/build_pixel_fonts.py" --list
			OUTPUT_VARIABLE font_files OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
		set(icon_files ${font_files})
		list(FILTER icon_files INCLUDE REGEX "^ui_font_icon_")
		list(FILTER font_files EXCLUDE REGEX "^ui_font_icon_")
		list(TRANSFORM icon_files PREPEND "${dir}/")
		list(TRANSFORM font_files PREPEND "${dir}/")
		file(GLOB bdfs CONFIGURE_DEPENDS "${root}/assets/fonts/pixel/*.bdf")
		file(GLOB grids CONFIGURE_DEPENDS "${root}/assets/icons/pixel/*.txt")
		add_custom_command(OUTPUT ${font_files} "${dir}/ui_fonts.h"
			COMMAND "${py}" "${root}/tools/fonts/build_pixel_fonts.py" --out "${dir}" ${ram_boot}
			DEPENDS ${bdfs} "${root}/tools/fonts/build_pixel_fonts.py" "${root}/tools/fonts/bdf.py"
				"${root}/tools/fonts/lvgl_bitmap_font.py" "${root}/tools/fonts/fontcfg.py"
				"${root}/tools/fonts/fonts.toml" "${root}/tools/fonts/pixel.toml"
				"${root}/doc/ui/tokens.json"
			COMMENT "UI pixel fonts (${density})" VERBATIM)
		add_custom_command(OUTPUT ${icon_files}
			COMMAND "${py}" "${root}/tools/ui/gen_pixel_icons.py" --out "${dir}"
			DEPENDS ${grids} "${root}/tools/ui/gen_pixel_icons.py" "${root}/tools/fonts/bdf.py"
				"${root}/tools/fonts/lvgl_bitmap_font.py" "${root}/assets/icons/phosphor/ICONS"
				"${root}/doc/ui/tokens.json"
			COMMENT "UI pixel icons (${density})" VERBATIM)
		list(APPEND font_files ${icon_files})
	else()
		file(GLOB svgs CONFIGURE_DEPENDS "${root}/assets/icons/phosphor/*/*.svg")
		file(GLOB ttfs CONFIGURE_DEPENDS "${root}/assets/fonts/*.ttf")
		add_custom_command(OUTPUT "${dir}/icons.ttf"
			COMMAND "${py}" "${root}/tools/ui/gen_icons.py" --out "${dir}"
			DEPENDS "${root}/tools/ui/gen_icons.py" "${root}/assets/icons/phosphor/ICONS" ${svgs}
			COMMENT "UI icon font" VERBATIM)
		execute_process(COMMAND "${py}" "${root}/tools/fonts/build_fonts.py" --density ${density} --list
			OUTPUT_VARIABLE font_files OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
		list(TRANSFORM font_files PREPEND "${dir}/")
		add_custom_command(OUTPUT ${font_files} "${dir}/ui_fonts.h"
			COMMAND "${py}" "${root}/tools/fonts/build_fonts.py" --density ${density}
				--icons "${dir}/icons.ttf" --out "${dir}" ${ram_boot}
			DEPENDS "${dir}/icons.ttf" ${ttfs} "${root}/tools/fonts/build_fonts.py"
				"${root}/tools/fonts/fontcfg.py" "${root}/tools/fonts/fonts.toml"
				"${root}/tools/fonts/sources.toml" "${root}/doc/ui/tokens.json"
			COMMENT "UI fonts (${density})" VERBATIM)
	endif()
	add_custom_command(OUTPUT "${dir}/ui_strings.c" "${dir}/ui_strings.h"
		COMMAND "${py}" "${root}/tools/i18n/gen_strings.py" --out "${dir}"
		DEPENDS "${root}/tools/i18n/gen_strings.py" ${strings}
		COMMENT "UI strings" VERBATIM)
	add_custom_command(OUTPUT "${dir}/ui_images.c" "${dir}/ui_images.h"
		COMMAND "${py}" "${root}/tools/ui/gen_images.py" --density ${density} --out "${dir}"
		DEPENDS "${root}/tools/ui/gen_images.py" "${root}/doc/ui/tokens.json"
			"${root}/assets/images/boot/boot-source.webp"
		COMMENT "UI images (${board})" VERBATIM)
	add_custom_target(fw89_build_info_${board}
		COMMAND "${py}" "${root}/tools/buildinfo.py" --out "${dir}/fw89_build.h"
		BYPRODUCTS "${dir}/fw89_build.h"
		COMMENT "Build info (${board})" VERBATIM)
	set(FW89_UI_ASSETS ${font_files} "${dir}/ui_strings.c" "${dir}/ui_images.c" PARENT_SCOPE)
endfunction()

function(fw89_ui_lvgl target)
	file(GLOB_RECURSE srcs CONFIGURE_DEPENDS "${FW89_UI_ROOT}/third_party/lvgl/src/*.c")
	list(SORT srcs)
	add_library(${target} STATIC ${srcs} "${FW89_UI_DIR}/port/text_ap.c")
	# ui/port/text_ap.c calls these only for text the shaping could change.
	set_source_files_properties("${FW89_UI_ROOT}/third_party/lvgl/src/misc/lv_text_ap.c"
		TARGET_DIRECTORY ${target} PROPERTIES COMPILE_DEFINITIONS
		"lv_text_ap_strlen=lv_text_ap_strlen_lvgl;lv_text_ap_proc=lv_text_ap_proc_lvgl")
	target_include_directories(${target} PUBLIC "${FW89_UI_ROOT}/third_party/lvgl"
		"${FW89_UI_DIR}/port")
	# LVGL would read NuttX's Kconfig (nuttx/config.h) because __NuttX__ is set; lv_conf.h is
	# the whole configuration.
	target_compile_definitions(${target} PUBLIC LV_CONF_INCLUDE_SIMPLE LV_LVGL_H_INCLUDE_SIMPLE
		LV_KCONFIG_IGNORE "LV_CONF_KCONFIG_EXTERNAL_INCLUDE=\"lv_conf.h\"")
	target_compile_options(${target} PRIVATE -w)
endfunction()

# The apps of FILE's table; those after PACKAGED are packages (D127): their stubs fw89_pkg_<name>.
function(fw89_ui_apps_table file)
	cmake_parse_arguments(T "" "" "PACKAGED" ${ARGN})
	set(text "/* Generated by ui/ui.cmake: the apps of this build. */\n#include <fw89/app.h>\n\n")
	set(entries)
	foreach(app IN LISTS T_UNPARSED_ARGUMENTS)
		if(app IN_LIST T_PACKAGED)
			set(sym fw89_pkg_${app})
		else()
			set(sym fw89_app_${app})
		endif()
		string(APPEND text "extern const struct fw89_app_def ${sym};\n")
		string(APPEND entries "\t&${sym},\n")
	endforeach()
	string(APPEND text "\nconst struct fw89_app_def *const fw89_app_table[] = {\n${entries}\tNULL,\n};\n")
	file(CONFIGURE OUTPUT "${file}" CONTENT "${text}" @ONLY)
endfunction()
