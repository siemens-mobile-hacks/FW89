# SPDX-License-Identifier: MIT
#
# apps/agave: Agave, the web browser (third_party/fw89-agave, doc/browser.md), as one of the image's
# packages. Its own build runs once for all images (tools/agave/build.py). It is never code in an
# image: where it isn't packaged there is no browser.
if(NOT "agave" IN_LIST FW89_PACKAGED)
	return()
endif()
set_property(GLOBAL APPEND PROPERTY FW89_APPS agave)
set(source "${FW89_ROOT}/third_party/fw89-agave")
if(NOT EXISTS "${source}/src/app.c")
	message(FATAL_ERROR "third_party/fw89-agave is empty: git submodule update --init third_party/fw89-agave")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}/src/app.c")
file(STRINGS "${source}/src/app.c" def REGEX "^FW89_UI_APP\\(\"agave\", \"[^\"]+\"")
if(NOT def MATCHES "\"agave\", \"([^\"]+)\"")
	message(FATAL_ERROR "${source}/src/app.c no longer defines the app as expected")
endif()
set(version "${CMAKE_MATCH_1}")
file(GLOB_RECURSE inputs CONFIGURE_DEPENDS "${source}/src/*" "${source}/tools/*"
	"${FW89_ROOT}/third_party/zlib/*.[ch]" "${FW89_ROOT}/tools/licenses/agave/*")
set(elf "${FW89_OUT}/packages/obj/agave/agave.elf")
add_custom_command(OUTPUT "${elf}"
	COMMAND ${FW89_PYTHON} "${FW89_ROOT}/tools/agave/build.py" --sdk "${FW89_OUT}/sdk" --out "${elf}"
	DEPENDS "${FW89_ROOT}/tools/agave/build.py" ${inputs} "${source}/Makefile" "${FW89_OUT}/sdk/include.stamp"
		"${FW89_OUT}/sdk/exports.txt" "${FW89_ROOT}/tools/sdk/fw89pkg.py" "${FW89_ROOT}/sdk/elf/module.ld"
	COMMENT "Package agave" USES_TERMINAL VERBATIM)
fw89_package_finish(agave "${elf}" ${version} final)
add_custom_target(fw89_package_agave DEPENDS "${final}")
add_dependencies(fw89_package_agave fw89_sdk_dir)
add_dependencies(fw89_packages fw89_package_agave)
