# SPDX-License-Identifier: MIT
#
# apps/about: FW89, the phone and the licences, opened from Settings. The licence data,
# fw89_licenses.[ch], comes from tools/licenses/gen_licenses.py for this board's density, with
# NuttX's notices narrowed to the objects the NuttX export links; the build fails when a
# vendored component has no licence file (tools/licenses/README.md).
set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen")
if(FW89_BOARD MATCHES "^(s75|s68|sgold-132x176|sgold2-132x176)$")
	set(density compact)
else()
	set(density regular)
endif()
file(GLOB nuttx_libs "${NUTTX_EXPORT}/libs/*.a")
set(args --density ${density} --out "${gen}" --nuttx-libs "${NUTTX_EXPORT}/libs")
if(FW89_TELEPHONY)
	list(APPEND args --telephony --osmocom "${FW89_OSMOCOM_SRC}")
endif()
if(FW89_JAVA)
	list(APPEND args --java)
endif()
file(GLOB_RECURSE licence_files CONFIGURE_DEPENDS
	"${FW89_ROOT}/third_party/*/LICEN*" "${FW89_ROOT}/third_party/codecs/*/LICEN*"
	"${FW89_ROOT}/third_party/phoneme/legal/*" "${FW89_ROOT}/third_party/phoneme/www/license_mr4.txt"
	"${FW89_ROOT}/assets/fonts/*.txt" "${FW89_ROOT}/assets/icons/phosphor/LICENSE")
add_custom_command(OUTPUT "${gen}/fw89_licenses.c" "${gen}/fw89_licenses.h"
	COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/licenses/gen_licenses.py" ${args}
	DEPENDS "${FW89_ROOT}/tools/licenses/gen_licenses.py"
		"${FW89_ROOT}/tools/licenses/licenses.toml" "${FW89_ROOT}/THIRD_PARTY.md"
		${nuttx_libs} ${licence_files}
	COMMENT "Licences (${density})" VERBATIM)
fw89_app(about about.c "${gen}/fw89_licenses.c")
target_include_directories(fw89_app_about PRIVATE "${gen}")
