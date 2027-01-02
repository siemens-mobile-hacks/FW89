# SPDX-License-Identifier: MIT
#
# ui/: LVGL (third_party/lvgl, configured by ui/port/lv_conf.h), the generated theme, fonts and
# strings for this board (ui/ui.cmake), and the UI itself with its NuttX port. The app table
# (the apps/<name>/ that call fw89_app()) is added by the top-level CMakeLists.txt once every
# app is known.
include(${CMAKE_CURRENT_SOURCE_DIR}/ui.cmake)

fw89_ui_lvgl(fw89_lvgl)

set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen")
# RAM-boot payloads leave the CJK scripts out of the fonts (D66).
if(FW89_RAMBOOT)
	fw89_ui_generate("${gen}" ${FW89_BOARD} RAMBOOT)
elseif(FW89_CJK_PACKAGE)
	fw89_ui_generate("${gen}" ${FW89_BOARD} CJK_PACKAGE)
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
target_include_directories(fw89_ui_assets PRIVATE include)

if(FW89_SGOLD_SHELL)
	list(REMOVE_ITEM FW89_UI_SOURCES ${FW89_UI_DIR}/theme/icon_pack.c ${FW89_UI_DIR}/theme/java_icons.c ${FW89_UI_DIR}/theme/fonts.c)
	add_library(fw89_ui STATIC ${FW89_UI_SOURCES} port/port_sgold.c port/no_icon_packs.c port/no_fonts.c port/no_files.c port/no_jars.c appmgr/sgold_apps.c "${gen}/ui_tokens.h")
	target_include_directories(fw89_ui PUBLIC include PRIVATE "${gen}" "${FW89_ROOT}/sdk/src")
	foreach(service audiod mediad powerd telephony storaged)
		target_include_directories(fw89_ui PRIVATE "${FW89_ROOT}/services/${service}/include")
	endforeach()
	foreach(lib bus settings safefile tags)
		target_include_directories(fw89_ui PRIVATE "${FW89_ROOT}/lib/${lib}/include")
	endforeach()
	target_link_libraries(fw89_ui PUBLIC fw89_sdk PRIVATE fw89_sdk_impl fw89_bus fw89_ui_assets fw89_lvgl
		fw89_text fw89_safefile fw89_zones fw89_platform)
	target_compile_definitions(fw89_ui PRIVATE _POSIX_C_SOURCE=200809L _GNU_SOURCE)
	add_dependencies(fw89_ui fw89_build_info_${FW89_BOARD})
	return()
endif()

add_library(fw89_ui STATIC ${FW89_UI_SOURCES} port/port_nuttx.c port/blend.c
	"${gen}/ui_tokens.h")
# A MIDlet's frame under a popup is converted to RGB565 here, a refresh at a time (D88).
set_source_files_properties(port/blend.c PROPERTIES COMPILE_OPTIONS "-marm;-O2")
target_include_directories(fw89_ui PUBLIC include PRIVATE "${gen}"
	"${FW89_ROOT}/services/telephony/include" "${FW89_ROOT}/third_party/siegsm/include") # sdk/sim_info.c
target_link_libraries(fw89_ui PUBLIC fw89_sdk fw89_sdk_impl PRIVATE fw89_freetype fw89_ui_assets fw89_lvgl
	fw89_text fw89_bus fw89_settings fw89_storaged fw89_powerd fw89_platform fw89_audiod
	fw89_mediad fw89_lodepng fw89_safefile fw89_zones)
target_compile_definitions(fw89_ui PRIVATE _POSIX_C_SOURCE=200809L _GNU_SOURCE)
if(FW89_TELEPHONY)
	set_source_files_properties(sdk/sim_info.c PROPERTIES COMPILE_DEFINITIONS FW89_TELEPHONY=1)
endif()
if(NOT FW89_SGOLD_SHELL AND NOT (FW89_SGOLD_FULL AND FW89_RAMBOOT))
	# The updater (os/updater, doc/updates.md), which tools/fw89.py builds before the image.
	set(updater "${FW89_OUT}/updater/updater.z")
	set(updater_asm "${CMAKE_CURRENT_BINARY_DIR}/updater_data.S")
	file(CONFIGURE OUTPUT "${updater_asm}" @ONLY CONTENT [[
	.section .rodata.updater_program, "a"
	.balign	4
	.global	updater_program, updater_program_end
updater_program:
	.incbin	"@updater@"
updater_program_end:
	.section .note.GNU-stack, "", %progbits
]])
	set_source_files_properties("${updater_asm}" PROPERTIES OBJECT_DEPENDS "${updater}")
	target_sources(fw89_ui PRIVATE sdk/update_page.c "${updater_asm}")
	target_link_libraries(fw89_ui PRIVATE fw89_upd89 fw89_miniz)
endif()
if(TARGET fw89_bluetooth)
	target_sources(fw89_ui PRIVATE appmgr/bluetooth.c appmgr/bt_receive.c)
	target_link_libraries(fw89_ui PRIVATE fw89_bluetooth)
	target_compile_definitions(fw89_ui PRIVATE FW89_UI_BLUETOOTH)
endif()
add_dependencies(fw89_ui fw89_build_info_${FW89_BOARD})
if(FW89_ERASE_DRIVES)
	target_sources(fw89_ui PRIVATE port/sgold_format.c port/erase_eta.c)
endif()
if(FW89_SGOLD_FULL AND NOT FW89_RAMBOOT)
	target_sources(fw89_ui PRIVATE port/start_piece.c)
endif()

# The CJK fallbacks' glyphs as the cjkfont package (FW89_CJK_PACKAGE, D131): a library of the
# generated fonts, which the UI keeps open through the store (theme/cjk_font.c).
if(FW89_CJK_PACKAGE)
	target_sources(fw89_ui PRIVATE theme/cjk_font.c theme/emoji_font.c)
	target_compile_definitions(fw89_ui PRIVATE FW89_CJK_PACKAGE)
	set(dir "${FW89_OUT}/packages")
	set(elf "${dir}/cjkfont.so")
	set(pkg "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/fw89pkg.py")
	fw89_package_title(cjkfont title "Chinese, Japanese and Korean font")
	add_library(fw89_cjkfont STATIC ${FW89_UI_CJK_FONTS})
	target_compile_definitions(fw89_cjkfont PRIVATE LV_LVGL_H_INCLUDE_SIMPLE)
	target_include_directories(fw89_cjkfont PRIVATE "${gen}")
	target_link_libraries(fw89_cjkfont PRIVATE fw89_lvgl)
	target_compile_options(fw89_cjkfont PRIVATE -w -marm)
	set(names)
	set(exports)
	foreach(f IN LISTS FW89_UI_CJK_FONTS)
		get_filename_component(n "${f}" NAME_WE)
		list(APPEND names ${n})
		string(APPEND exports "FW89_EXPORT(${n});\n")
	endforeach()
	file(GENERATE OUTPUT "${dir}/obj/cjkfont/package.c" CONTENT
		"/* The cjkfont package's fonts (ui/CMakeLists.txt). */\n#include <fw89/package.h>\n\nFW89_LIBRARY(\"cjkfont\", \"1.0\");\n\n${exports}")
	add_custom_command(OUTPUT "${elf}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/cjkfont"
		COMMAND "${CMAKE_COMMAND}" -E rm -f "${dir}/cjkfont.elf"
		COMMAND ${pkg} cc --sdk "${FW89_OUT}/sdk" -Wall -Werror -c "${dir}/obj/cjkfont/package.c"
			-o "${dir}/obj/cjkfont/package.o"
		COMMAND ${pkg} elf --sdk "${FW89_OUT}/sdk" --firmware ${title} -o "${elf}"
			"${dir}/obj/cjkfont/package.o"
			"$<TARGET_FILE:fw89_cjkfont>"
		DEPENDS fw89_cjkfont "${dir}/obj/cjkfont/package.c" "${FW89_OUT}/sdk/include.stamp"
			"${FW89_OUT}/sdk/exports.txt" "${FW89_OUT}/sdk/exports-firmware.txt"
			"${FW89_ROOT}/tools/sdk/fw89pkg.py" "${FW89_ROOT}/sdk/elf/module.ld"
		COMMENT "Package cjkfont: ${names}" VERBATIM)
	fw89_package_finish(cjkfont "${elf}" 1.0 final)
	add_custom_target(fw89_package_cjkfont DEPENDS "${final}")
	add_dependencies(fw89_package_cjkfont fw89_sdk_dir)
	add_dependencies(fw89_packages fw89_package_cjkfont)
endif()

# The icon packs as the icons package's files; its library only tells the UI when they are there.
if(FW89_ICONS_PACKAGE)
	target_compile_definitions(fw89_ui PRIVATE FW89_ICONS_PACKAGE ICONS_ROM_DIR="/app/share/icons")
	set(dir "${FW89_OUT}/packages")
	set(elf "${dir}/obj/icons/icons.so")
	set(pkg "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/fw89pkg.py")
	fw89_package_title(icons title "Icon packs")
	fw89_icon_packs(icon_packs "${dir}/obj/icons" ${FW89_BOARD})
	fw89_ui_large_icons("${dir}/obj/icons/large.icons" "${gen}" ${FW89_BOARD})
	set_property(GLOBAL PROPERTY FW89_PACKAGE_RES_icons ${icon_packs} "${dir}/obj/icons/large.icons")
	add_custom_command(OUTPUT "${elf}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/icons"
		COMMAND ${pkg} cc --sdk "${FW89_OUT}/sdk" -Wall -Werror
			-c "${CMAKE_CURRENT_SOURCE_DIR}/theme/icons_package.c" -o "${dir}/obj/icons/package.o"
		COMMAND ${pkg} elf --sdk "${FW89_OUT}/sdk" --firmware ${title} -o "${elf}"
			"${dir}/obj/icons/package.o"
		DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/theme/icons_package.c" "${FW89_OUT}/sdk/include.stamp"
			"${FW89_OUT}/sdk/exports.txt" "${FW89_OUT}/sdk/exports-firmware.txt"
			"${FW89_ROOT}/tools/sdk/fw89pkg.py" "${FW89_ROOT}/sdk/elf/module.ld"
		COMMENT "Package icons: icons.so" VERBATIM)
	fw89_package_finish(icons "${elf}" 1.0 final)
	add_custom_target(fw89_package_icons DEPENDS "${final}")
	add_dependencies(fw89_package_icons fw89_sdk_dir)
	add_dependencies(fw89_packages fw89_package_icons)
endif()

# Data-only libraries, independently removable. RAM boot links the same tables directly.
if(FW89_T9_PACKAGES)
	target_compile_definitions(fw89_ui PRIVATE FW89_T9_PACKAGES)
	set(pkg "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/fw89pkg.py")
	set(sdk "${FW89_OUT}/sdk")
	foreach(lang en ru)
		set(name t9${lang})
		file(READ "${FW89_ROOT}/packages/${name}/fw89.json" dictionary_manifest)
		string(JSON dictionary_version GET "${dictionary_manifest}" version)
		set(language English)
		if(lang STREQUAL "ru")
			set(language Russian)
		endif()
		set(dir "${FW89_OUT}/packages/obj/${name}")
		set(elf "${dir}/${name}.so")
		fw89_t9_generate("${dir}" ${lang})
		fw89_package_title(${name} title "${language} T9 dictionary")
		file(GENERATE OUTPUT "${dir}/package.c" CONTENT
			"/* Generated dictionary library. */\n#include <fw89/package.h>\n#include \"t9_dictionary.h\"\n#include \"${name}.inc\"\nFW89_LIBRARY(\"${name}\", \"${dictionary_version}\");\nFW89_REQUIRES(\"core\", \"1.0\");\nFW89_EXPORT(${name}_v3);\n")
		add_custom_command(OUTPUT "${elf}"
			COMMAND ${pkg} cc --sdk "${sdk}" -Wall -Werror "-I${FW89_UI_DIR}/textinput"
				-c "${dir}/package.c" -o "${dir}/package.o"
			COMMAND ${pkg} elf --sdk "${sdk}" --firmware ${title} -o "${elf}" "${dir}/package.o"
			DEPENDS "${dir}/package.c" "${dir}/${name}.inc" textinput/t9_dictionary.h
				"${sdk}/include.stamp" "${sdk}/exports.txt" "${sdk}/exports-firmware.txt"
				"${FW89_ROOT}/tools/sdk/fw89pkg.py" "${FW89_ROOT}/sdk/elf/module.ld"
			COMMENT "Package ${name}" VERBATIM)
		fw89_package_finish(${name} "${elf}" "${dictionary_version}" final)
		add_custom_target(fw89_package_${name} DEPENDS "${final}")
		add_dependencies(fw89_package_${name} fw89_sdk_dir)
		add_dependencies(fw89_packages fw89_package_${name})
	endforeach()
endif()
