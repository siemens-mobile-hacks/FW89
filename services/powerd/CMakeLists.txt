# SPDX-License-Identifier: MIT
#
# services/powerd: the power policy (powerd/powerd.h, doc/powerd.md). Firmware build only: it
# calls platform/power, platform/display and platform/dsp, which the chip's NuttX library
# provides. The pure parts (src/gauge.c, src/policy.c) are also built by test/host/powerd.
if(FW89_SGOLD_FULL)
	add_library(fw89_powerd STATIC src/sgold_powerd.c src/sgold_charge.c src/sgold_low.c src/sgold_gauge.c src/io.c src/policy.c src/gauge.c
		src/charge.c src/amc.c src/display.c src/power_settings.c)
	if(FW89_TELEPHONY)
		target_compile_definitions(fw89_powerd PRIVATE FW89_TELEPHONY)
	endif()
	target_link_libraries(fw89_powerd PRIVATE fw89_storaged)
else()
	add_library(fw89_powerd STATIC src/powerd.c src/io.c src/gauge.c src/cutoff.c src/policy.c src/charge.c src/amc.c
		src/display.c src/power_settings.c)
	target_link_libraries(fw89_powerd PRIVATE fw89_storaged)
	if(FW89_TELEPHONY)
		target_compile_definitions(fw89_powerd PRIVATE FW89_TELEPHONY)
		target_sources(fw89_powerd PRIVATE src/crystal.c)
		target_include_directories(fw89_powerd PRIVATE
			"${FW89_ROOT}/third_party/siegsm/platform/gsm-l1/sgold2")
		target_link_libraries(fw89_powerd PRIVATE siegsm_l1)
	endif()
endif()
if(FW89_BLUETOOTH)
	target_link_libraries(fw89_powerd PRIVATE fw89_bluetooth)
endif()
target_sources(fw89_powerd PRIVATE src/power_use.c src/off_limit.c src/vibration.c src/patterns.c src/fakes.c)
target_include_directories(fw89_powerd PUBLIC include PRIVATE src "${FW89_OUT}/gen"
	"${FW89_ROOT}/services/audiod/include" "${FW89_ROOT}/services/mediad/include"
	"${FW89_ROOT}/services/telephony/include")
target_link_libraries(fw89_powerd PUBLIC fw89_bus fw89_platform fw89_settings
	PRIVATE fw89_safefile)
target_compile_definitions(fw89_powerd PRIVATE _POSIX_C_SOURCE=200809L)
