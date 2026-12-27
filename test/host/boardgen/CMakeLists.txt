# SPDX-License-Identifier: MIT
# boardgen's golden tests (the EL71, E71, S75 and S68 against the bsp and architecture section 4)
# its schema tests (broken overlays are refused) and the keys of Settings, Keys on every phone.
foreach(test test_golden test_schema test_keys)
	add_test(NAME boardgen.${test}
		COMMAND "${FW89_PYTHON}" -B -m unittest -v ${test}
		WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endforeach()
