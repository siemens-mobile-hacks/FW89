# SPDX-License-Identifier: MIT
#
# Building the UI, shared by the firmware (ui/CMakeLists.txt) and the host tests
# (test/host/ui/CMakeLists.txt).
#
#   fw89_ui_generate(<dir> <board> [RAMBOOT])   the generated sources of a board's density, into
#                       <dir>; RAMBOOT leaves the fonts' flash_only ranges out (kana, kanji,
#                       Hangul: tools/fonts/fonts.toml):
#       t9en.inc, t9ru.inc  assets/t9/build.py packs the predictive dictionaries (D139)
#       ui_tokens.h     tools/ui/gen_theme.py, from doc/ui/tokens.json and doc/ui/themes
#       ui_fonts.h, ui_font_*.c  the fonts and icon fonts, by the density's fontSource in
#                       doc/ui/tokens.json (--list names the files at configure time):
#         noto (regular, EL71): tools/ui/gen_icons.py makes icons.ttf from
#                       assets/icons/phosphor, tools/fonts/build_fonts.py converts it and the
#                       Noto subsets of assets/fonts
#         pixel (compact, S75, D35): tools/fonts/build_pixel_fonts.py converts the bitmap fonts
#                       of tools/fonts/pixel.toml (assets/fonts/pixel), tools/ui/gen_pixel_icons.py
#                       the pixel-art icons of assets/icons/pixel, both at 1 bpp
#       ui_font_icon_app_*.c, ui_app_icons.h  tools/ui/gen_app_icons.py: the apps' pictures of
#                       assets/icons/vinyl, both densities
#       large_icons.txt tools/ui/large_icons.py: the icons that ui/ and apps/ draw at the hero
#                       size, the only ones in ui_font_icon_hero.c
#       ui_strings.[ch] tools/i18n/gen_strings.py, from assets/strings
#       ui_images.[ch]  tools/ui/gen_images.py: wallpaper and boot image, from doc/ui/tokens.json
#                       and assets/images/boot
#       fw89_build.h    tools/buildinfo.py: the phone and the build for fw89_device_info(), by
#                       target fw89_build_info_<board>, which runs on every build (the git commit)
#     and sets FW89_UI_ASSETS (the fonts, strings and images, C files compiled without warnings)
#     in the caller.
#   fw89_ui_large_icons(<file> <dir> <board>)  the other icons at the hero size, for the package.
#   fw89_icon_packs()       the icon packs the image carries (ui/icon_packs.cmake).
#   fw89_ui_lvgl(<target>)  LVGL as a static library with ui/port/lv_conf.h.
#   FW89_UI_SOURCES         ui/'s portable sources (not the port).
#   fw89_ui_apps_table(<file> <app>...)  writes the app table for the named apps.
#
# The generators run with the project's venv (tools/requirements.txt: fontTools) and node
# (tools/fonts/node_modules: lv_font_conv); scripts/setup-toolchain.sh installs both.

include("${CMAKE_CURRENT_LIST_DIR}/icon_packs.cmake")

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
	${FW89_UI_DIR}/appmgr/idle.c
	${FW89_UI_DIR}/appmgr/call.c
	${FW89_UI_DIR}/appmgr/lock.c
	${FW89_UI_DIR}/sdk/call_log.c
	${FW89_UI_DIR}/appmgr/screenshot.c
	${FW89_UI_DIR}/appmgr/target.c
	${FW89_UI_DIR}/appmgr/keys.c
	${FW89_UI_DIR}/appmgr/switcher.c
	${FW89_UI_DIR}/sdk/speed.c
	${FW89_UI_DIR}/sdk/sim_info.c
	${FW89_UI_DIR}/sdk/menu_store.c
	${FW89_UI_DIR}/sdk/target_file.c
	${FW89_UI_DIR}/sdk/sounds.c
	${FW89_UI_DIR}/sdk/alarm.c
	${FW89_UI_DIR}/sdk/target_pick.c
	${FW89_UI_DIR}/sdk/reminder.c
	${FW89_UI_DIR}/sdk/missed.c
	${FW89_UI_DIR}/sdk/stock_clock.c
	${FW89_UI_DIR}/sdk/file_zone.c
	${FW89_UI_DIR}/sdk/ringtone_pick.c
	${FW89_UI_DIR}/sdk/vibration_pick.c
	${FW89_UI_DIR}/sdk/build.c
	${FW89_UI_DIR}/sdk/clock.c
	${FW89_UI_DIR}/sdk/card.c
	${FW89_UI_DIR}/sdk/space.c
	${FW89_UI_DIR}/sdk/sntp.c
	${FW89_UI_DIR}/appmgr/simcode.c
	${FW89_UI_DIR}/appmgr/network.c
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
	${FW89_UI_DIR}/textinput/qwerty.c
	${FW89_UI_DIR}/textinput/t9.c
	${FW89_UI_DIR}/textinput/t9word.c
	${FW89_UI_DIR}/theme/icon_pack.c
	${FW89_UI_DIR}/theme/icons.c
	${FW89_UI_DIR}/theme/java_icons.c
	${FW89_UI_DIR}/theme/marquee.c
	${FW89_UI_DIR}/theme/scheme.c
	${FW89_UI_DIR}/theme/schemes.c
	${FW89_UI_DIR}/theme/store.c
	${FW89_UI_DIR}/theme/theme.c
	${FW89_UI_DIR}/theme/fonts.c
	${FW89_UI_DIR}/widgets/editor.c
	${FW89_UI_DIR}/widgets/list.c
	${FW89_UI_DIR}/widgets/mtline.c
	${FW89_UI_DIR}/widgets/terminal.c
	${FW89_UI_DIR}/sdk/contact_pick.c
	${FW89_UI_DIR}/sdk/folder_pick.c
	${FW89_UI_DIR}/sdk/open_file.c
	${FW89_UI_DIR}/sdk/sdk_ui.c
	${FW89_UI_DIR}/sdk/work.c
	${FW89_UI_DIR}/sdk/history.c
	${FW89_UI_DIR}/sdk/update.c
	${FW89_UI_DIR}/sdk/catalog.c
	${FW89_UI_DIR}/sdk/usb.c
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
	# CJK_PACKAGE (D131): the CJK fallbacks' glyphs go into the cjkfont package; the image gets
	# ui_font_cjk_<n>_base.c (the arrows) and tools/fonts/cjk_proxy.py's fonts of the same names.
	set(cjk_base)
	if("CJK_PACKAGE" IN_LIST ARGN)
		set(cjk_base --cjk-base)
	endif()
	fw89_board_density(density ${board})
	file(GLOB strings CONFIGURE_DEPENDS "${root}/assets/strings/*.toml")
	# Ninja leaves what depends on the file alone when it stays the same.
	fw89_large_icon_sources(large_sources)
	add_custom_command(OUTPUT "${dir}/large_icons.txt"
		COMMAND "${py}" "${root}/tools/ui/large_icons.py" --out "${dir}/large_icons.txt"
		DEPENDS ${large_sources}
		COMMENT "UI hero icons (${board})" VERBATIM)
	add_custom_command(OUTPUT "${dir}/ui_tokens.h"
		COMMAND "${py}" "${root}/tools/ui/gen_theme.py" --density ${density} --out "${dir}"
		DEPENDS "${root}/tools/ui/gen_theme.py" "${root}/tools/ui/theme_model.py"
			"${root}/doc/ui/tokens.json" "${root}/tools/ui/icon_names.py"
			"${root}/assets/icons/phosphor/ICONS"
			"${root}/doc/ui/themes/tokens.json"
			"${root}/doc/ui/themes/palettes.json" "${root}/doc/ui/themes/mint.json"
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
		fw89_ui_cjk_outputs(cjk_extra)
		add_custom_command(OUTPUT ${font_files} "${dir}/ui_fonts.h" ${cjk_extra}
			COMMAND "${py}" "${root}/tools/fonts/build_pixel_fonts.py" --out "${dir}" ${ram_boot}
				${cjk_base}
			${cjk_proxy}
			DEPENDS ${bdfs} "${root}/tools/fonts/build_pixel_fonts.py" "${root}/tools/fonts/bdf.py"
				"${root}/tools/fonts/cjk_proxy.py"
				"${root}/tools/fonts/lvgl_bitmap_font.py" "${root}/tools/fonts/fontcfg.py"
				"${root}/tools/fonts/fonts.toml" "${root}/tools/fonts/pixel.toml"
				"${root}/doc/ui/tokens.json"
			COMMENT "UI pixel fonts (${density})" VERBATIM)
		add_custom_command(OUTPUT ${icon_files}
			COMMAND "${py}" "${root}/tools/ui/gen_pixel_icons.py" --out "${dir}"
				--large "${dir}/large_icons.txt"
			DEPENDS ${grids} "${dir}/large_icons.txt" "${root}/tools/ui/gen_pixel_icons.py" "${root}/tools/fonts/bdf.py"
				"${root}/tools/fonts/lvgl_bitmap_font.py" "${root}/assets/icons/phosphor/ICONS"
				"${root}/doc/ui/tokens.json"
			COMMENT "UI pixel icons (${density})" VERBATIM)
		list(APPEND font_files ${icon_files})
	else()
		file(GLOB svgs CONFIGURE_DEPENDS "${root}/assets/icons/phosphor/*/*.svg")
		file(GLOB ttfs CONFIGURE_DEPENDS "${root}/assets/fonts/*.ttf")
		add_custom_command(OUTPUT "${dir}/icons.ttf"
			COMMAND "${py}" "${root}/tools/ui/gen_icons.py" --out "${dir}"
			DEPENDS "${root}/tools/ui/gen_icons.py" "${root}/tools/ui/icon_names.py"
				"${root}/assets/icons/phosphor/ICONS" ${svgs}
			COMMENT "UI icon font" VERBATIM)
		execute_process(COMMAND "${py}" "${root}/tools/fonts/build_fonts.py" --density ${density} --list
			OUTPUT_VARIABLE font_files OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
		list(TRANSFORM font_files PREPEND "${dir}/")
		fw89_ui_cjk_outputs(cjk_extra)
		add_custom_command(OUTPUT ${font_files} "${dir}/ui_fonts.h" ${cjk_extra}
			COMMAND "${py}" "${root}/tools/fonts/build_fonts.py" --density ${density}
				--icons "${dir}/icons.ttf" --large "${dir}/large_icons.txt" --out "${dir}"
				${ram_boot} ${cjk_base}
			${cjk_proxy}
			DEPENDS "${dir}/icons.ttf" "${dir}/large_icons.txt" ${ttfs} "${root}/tools/fonts/build_fonts.py"
				"${root}/tools/fonts/cjk_proxy.py"
				"${root}/tools/fonts/fontcfg.py" "${root}/tools/fonts/fonts.toml"
				"${root}/tools/fonts/sources.toml" "${root}/doc/ui/tokens.json"
			COMMENT "UI fonts (${density})" VERBATIM)
	endif()
	file(GLOB app_grids CONFIGURE_DEPENDS "${root}/assets/icons/vinyl/apps/*.txt")
	execute_process(COMMAND "${py}" "${root}/tools/ui/gen_app_icons.py" --density ${density} --list
		OUTPUT_VARIABLE app_icon_files OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
	list(TRANSFORM app_icon_files PREPEND "${dir}/")
	add_custom_command(OUTPUT ${app_icon_files} "${dir}/ui_app_icons.h"
		COMMAND "${py}" "${root}/tools/ui/gen_app_icons.py" --density ${density} --out "${dir}"
		DEPENDS ${app_grids} "${root}/tools/ui/gen_app_icons.py" "${root}/tools/fonts/bdf.py"
			"${root}/tools/fonts/lvgl_bitmap_font.py"
		COMMENT "UI app pictures (${density})" VERBATIM)
	# The S66's RAM image has no GSM and no room for the texts of screens it lacks.
	# Only SGOLD phones have a Start piece (doc/sgold-start.md).
	set(no_strings --without start)
	if(FW89_SGOLD_FULL AND NOT FW89_TELEPHONY)
		set(no_strings --without calls,phone)
	elseif(FW89_SGOLD_FULL)
		set(no_strings)
	endif()
	add_custom_command(OUTPUT "${dir}/ui_strings.c" "${dir}/ui_strings.h"
		COMMAND "${py}" "${root}/tools/i18n/gen_strings.py" --out "${dir}" ${no_strings}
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
	if(cjk_base)
		# The image's fonts without the package's (FW89_UI_CJK_FONTS).
		set(cjk_full ${font_files})
		list(FILTER cjk_full INCLUDE REGEX "/ui_font_cjk_[0-9]+\\.c$")
		list(REMOVE_ITEM font_files ${cjk_full})
		list(APPEND font_files ${cjk_extra})
		set(FW89_UI_CJK_FONTS ${cjk_full} PARENT_SCOPE)
	endif()
	set(t9_tables)
	if(NOT FW89_T9_PACKAGES)
		foreach(lang en ru)
			fw89_t9_generate("${dir}" ${lang})
			list(APPEND t9_tables "${dir}/t9${lang}.inc")
		endforeach()
	endif()
	set(FW89_UI_ASSETS ${t9_tables} ${font_files} ${app_icon_files} "${dir}/ui_app_icons.h"
		"${dir}/ui_strings.c" "${dir}/ui_images.c" PARENT_SCOPE)
endfunction()

function(fw89_t9_generate dir lang)
	set(t9 "${FW89_UI_ROOT}/assets/t9")
	set(forms)
	if(lang STREQUAL "ru")
		set(forms "${t9}/ru.forms")
	endif()
	add_custom_command(OUTPUT "${dir}/t9${lang}.inc"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}"
		COMMAND "${FW89_UI_PYTHON}" "${t9}/build.py" ${lang} "${dir}/t9${lang}.inc"
		DEPENDS "${t9}/build.py" "${t9}/${lang}.txt" "${t9}/chat.txt" "${t9}/next.txt"
			"${t9}/${lang}.pairs" ${forms}
		COMMENT "T9 dictionary (${lang})" VERBATIM)
endfunction()

# The icons package's file of the hero icons that the image lacks, made into <file>, after
# fw89_ui_generate(<dir> <board>) in the same directory.
function(fw89_ui_large_icons file dir board)
	set(root "${FW89_UI_ROOT}")
	fw89_board_density(density ${board})
	set(icons)
	if(density STREQUAL "regular")
		set(icons "${dir}/icons.ttf")
		set(icons_arg --icons "${icons}")
	endif()
	file(GLOB grids CONFIGURE_DEPENDS "${root}/assets/icons/pixel/*.txt")
	add_custom_command(OUTPUT "${file}"
		COMMAND "${FW89_UI_PYTHON}" "${root}/tools/ui/gen_large_icons.py" --density ${density}
			--large "${dir}/large_icons.txt" ${icons_arg} --out "${file}"
		DEPENDS "${dir}/large_icons.txt" ${icons} ${grids} "${root}/tools/ui/gen_large_icons.py"
			"${root}/tools/ui/large_icons.py" "${root}/tools/ui/icon_names.py"
			"${root}/tools/ui/gen_pixel_icons.py" "${root}/tools/fonts/build_fonts.py"
			"${root}/assets/icons/phosphor/ICONS" "${root}/doc/ui/tokens.json"
		COMMENT "Hero icons for the icons package (${density})" VERBATIM)
endfunction()

# Inside fw89_ui_generate: the base fonts and the proxy file CJK_PACKAGE adds (none without it),
# and in cjk_proxy the command that writes the proxy.
macro(fw89_ui_cjk_outputs out)
	set(${out})
	set(cjk_proxy)
	if(cjk_base)
		set(_cjk ${font_files})
		list(FILTER _cjk INCLUDE REGEX "ui_font_cjk_[0-9]+\\.c$")
		set(_names)
		foreach(_f IN LISTS _cjk)
			get_filename_component(_n "${_f}" NAME_WE)
			list(APPEND _names ${_n})
			list(APPEND ${out} "${dir}/${_n}_base.c")
		endforeach()
		list(APPEND ${out} "${dir}/ui_font_cjk_proxy.c")
		set(cjk_proxy COMMAND "${py}" "${root}/tools/fonts/cjk_proxy.py" --out "${dir}" ${_names})
	endif()
endmacro()

function(fw89_ui_lvgl target)
	file(GLOB_RECURSE srcs CONFIGURE_DEPENDS "${FW89_UI_ROOT}/third_party/lvgl/src/*.c")
	list(SORT srcs)
	# LVGL changes not yet upstream: port/patches/*.patch, each file they name as a patched copy in
	# the build tree. Drop a patch once the pin contains it.
	set(copy "${CMAKE_BINARY_DIR}/lvgl-patched")
	file(GLOB patches CONFIGURE_DEPENDS "${FW89_UI_DIR}/port/patches/*.patch")
	list(SORT patches)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${patches})
	file(REMOVE_RECURSE "${copy}.new")
	set(patched)
	foreach(p IN LISTS patches)
		file(STRINGS "${p}" names REGEX "^--- a/")
		foreach(n IN LISTS names)
			string(SUBSTRING "${n}" 6 -1 n)
			if(NOT n IN_LIST patched)
				list(APPEND patched "${n}")
				set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
					"${FW89_UI_ROOT}/third_party/lvgl/${n}")
				get_filename_component(dir "${copy}.new/${n}" DIRECTORY)
				file(COPY "${FW89_UI_ROOT}/third_party/lvgl/${n}" DESTINATION "${dir}")
			endif()
		endforeach()
		execute_process(COMMAND ${CMAKE_COMMAND} -E env --unset=GIT_DIR --unset=GIT_WORK_TREE
				--unset=GIT_INDEX_FILE GIT_CEILING_DIRECTORIES=${CMAKE_BINARY_DIR}
				git apply "${p}"
			WORKING_DIRECTORY "${copy}.new" RESULT_VARIABLE rc ERROR_VARIABLE err)
		if(NOT rc EQUAL 0)
			message(FATAL_ERROR "${p} does not apply to third_party/lvgl: rebase it\n${err}")
		endif()
	endforeach()
	foreach(n IN LISTS patched)
		get_filename_component(dir "${copy}/${n}" DIRECTORY)
		file(MAKE_DIRECTORY "${dir}")
		file(COPY_FILE "${copy}.new/${n}" "${copy}/${n}" ONLY_IF_DIFFERENT)
		list(TRANSFORM srcs REPLACE "^.*/third_party/lvgl/${n}$" "${copy}/${n}")
	endforeach()
	add_library(${target} STATIC ${srcs} "${FW89_UI_DIR}/port/text_ap.c")
	foreach(n IN LISTS patched)
		get_filename_component(dir "${FW89_UI_ROOT}/third_party/lvgl/${n}" DIRECTORY)
		set_source_files_properties("${copy}/${n}" TARGET_DIRECTORY ${target}
			PROPERTIES INCLUDE_DIRECTORIES "${dir}")
	endforeach()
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

# The apps of FILE's table; those after PACKAGED are packages (D131): their stubs fw89_pkg_<name>.
function(fw89_ui_apps_table file)
	cmake_parse_arguments(T "" "" "PACKAGED" ${ARGN})
	set(text "/* Generated by ui/ui.cmake: the apps of this build. */\n#include <fw89/app.h>\n#include <ui/core.h>\n\n")
	set(entries)
	foreach(app IN LISTS T_UNPARSED_ARGUMENTS)
		if(app IN_LIST T_PACKAGED)
			set(sym fw89_pkg_${app})
		else()
			set(sym fw89_app_${app})
		endif()
		string(APPEND text "extern const struct fw89_app_definition ${sym};\n")
		string(APPEND entries "\t&${sym},\n")
	endforeach()
	string(APPEND text "\nconst struct fw89_app_definition *const fw89_app_table[] = {\n${entries}\tNULL,\n};\nUI_APP_TABLE_FITS;\n")
	file(CONFIGURE OUTPUT "${file}" CONTENT "${text}" @ONLY)
endfunction()

if(NOT TARGET fw89_freetype)
	set(ft "${FW89_UI_ROOT}/third_party/freetype")
	add_library(fw89_freetype STATIC
		${ft}/src/base/ftbase.c ${ft}/src/base/ftinit.c ${ft}/src/base/ftsystem.c
		${ft}/src/base/ftdebug.c ${ft}/src/base/ftsynth.c ${ft}/src/base/ftbitmap.c
		${ft}/src/sfnt/sfnt.c ${ft}/src/truetype/truetype.c ${ft}/src/smooth/smooth.c)
	target_compile_definitions(fw89_freetype PRIVATE FT2_BUILD_LIBRARY)
	target_include_directories(fw89_freetype SYSTEM PUBLIC "${ft}/include")
	target_compile_options(fw89_freetype PRIVATE -w -Os -ffunction-sections -fdata-sections)
endif()
