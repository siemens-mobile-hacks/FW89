# SPDX-License-Identifier: MIT
#
# apps/about: FW89, the phone and the licences, opened from Settings. The licence data,
# fw89_licenses.[ch], comes from tools/licenses/gen_licenses.py for this board's density, with
# NuttX's notices narrowed to the objects the NuttX export links; the build fails when a
# vendored component has no licence file (tools/licenses/README.md).
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen")
if(FW89_BOARD MATCHES "^(s75|s68|c81|sgold-132x176|sgold2-132x176)$")
	set(density compact)
else()
	set(density regular)
endif()
set(args --density ${density} --out "${gen}" --nuttx-libs "${NUTTX_EXPORT}/libs")
if(FW89_TELEPHONY)
	list(APPEND args --telephony --osmocom "${FW89_OSMOCOM_SRC}")
endif()
if(TARGET fw89_helix)
	list(APPEND args --helix)
endif()
if(FW89_SGOLD_FULL)
	list(APPEND args --sgold)
endif()
if(FW89_JAVA)
	list(APPEND args --java)
endif()
# Components in the image's packages: the packages carry their texts (D131).
set(packaged ${FW89_PACKAGED})
if(FW89_VIDEO_FFMPEG_PACKAGE)
	list(APPEND packaged ffmpeg)
endif()
if(TARGET fw89_bluetooth)
	list(APPEND packaged ssh)
endif()
if(FW89_T9_PACKAGES)
	list(APPEND packaged t9en t9ru)
endif()
if(FW89_ICONS_PACKAGE)
	list(APPEND packaged icons)
endif()
if(packaged)
	string(REPLACE ";" "," packaged "${packaged}")
	list(APPEND args --packaged "${packaged}")
endif()
# Check the manifest and vendored directories directly. The generator preserves
# unchanged files, so Ninja can drop their downstream compile and link steps.
add_custom_target(fw89_licenses
	BYPRODUCTS "${gen}/fw89_licenses.c" "${gen}/fw89_licenses.h"
	COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/licenses/gen_licenses.py" ${args}
	COMMENT "Licences (${density})" VERBATIM)
fw89_app(about about.c battery.c "${gen}/fw89_licenses.c")
add_dependencies(fw89_app_about fw89_licenses)
target_include_directories(fw89_app_about PRIVATE "${gen}")
