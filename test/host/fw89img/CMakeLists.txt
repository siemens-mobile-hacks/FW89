# SPDX-License-Identifier: MIT
# fw89img's tests (tools/fw89img/test/*.test.ts) and its typecheck. The real-fullflash tests run
# when FW89_FULLFLASH_EL71 / FW89_FULLFLASH_S75 are set and are skipped otherwise.
set(FW89IMG "${FW89_ROOT}/tools/fw89img")
find_program(FW89_NODE node REQUIRED)

add_test(NAME fw89img.typecheck
	COMMAND "${FW89IMG}/node_modules/.bin/tsc" -p "${FW89IMG}" --noEmit)

file(GLOB FW89IMG_TESTS CONFIGURE_DEPENDS "${FW89IMG}/test/*.test.ts")
foreach(file ${FW89IMG_TESTS})
	get_filename_component(name "${file}" NAME_WE)
	add_test(NAME fw89img.${name}
		COMMAND "${FW89_NODE}" --import "${FW89IMG}/node_modules/tsx/dist/loader.mjs" --test "${file}"
		WORKING_DIRECTORY "${FW89IMG}")
endforeach()
