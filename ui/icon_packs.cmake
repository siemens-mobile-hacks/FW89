# SPDX-License-Identifier: MIT
#
#   fw89_icon_packs(<out> <dir> <board>)   the icon packs of a board's density, made into <dir> by
#                       tools/ui/icon_packs.py from assets/icons/packs, and their paths in <out>.
#                       The image carries them in /rom (services/init/CMakeLists.txt).

set(FW89_ICON_PACKS_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

function(fw89_board_density out board)
	# The 132x176 phones and their shared images (boards/images.toml, D84) are compact.
	if(board MATCHES "^(s66|s75|s68|c81|sgold-132x176|sgold2-132x176)$")
		set(${out} compact PARENT_SCOPE)
	else()
		set(${out} regular PARENT_SCOPE)
	endif()
endfunction()

# What tools/ui/large_icons.py reads: the icons that FW89 draws at the hero size follow from it.
function(fw89_large_icon_sources out)
	cmake_path(ABSOLUTE_PATH FW89_ICON_PACKS_ROOT NORMALIZE OUTPUT_VARIABLE root)
	file(GLOB_RECURSE files CONFIGURE_DEPENDS "${root}/ui/*.c" "${root}/apps/*.c")
	set(${out} ${files} "${root}/tools/ui/large_icons.py" "${root}/tools/ui/icon_names.py"
		"${root}/assets/icons/large.toml" "${root}/assets/icons/phosphor/ICONS" PARENT_SCOPE)
endfunction()

function(fw89_icon_packs out dir board)
	cmake_path(ABSOLUTE_PATH FW89_ICON_PACKS_ROOT NORMALIZE OUTPUT_VARIABLE root)
	set(tool "${root}/tools/ui/icon_packs.py")
	set(sets "${root}/assets/icons/packs")
	fw89_board_density(density ${board})
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${tool}" "${sets}/packs.toml")
	execute_process(COMMAND "${FW89_PYTHON}" "${tool}" --density ${density} --list
		OUTPUT_VARIABLE files OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
	list(TRANSFORM files PREPEND "${dir}/")
	fw89_large_icon_sources(large)
	file(GLOB sheets CONFIGURE_DEPENDS "${sets}/*/*.png")
	add_custom_command(OUTPUT ${files}
		COMMAND "${FW89_PYTHON}" "${tool}" --density ${density} --out "${dir}"
		DEPENDS "${tool}" "${root}/tools/image_files.py" "${sets}/packs.toml" ${sheets} ${large}
		COMMENT "Icon packs (${density})" VERBATIM)
	set(${out} ${files} PARENT_SCOPE)
endfunction()
