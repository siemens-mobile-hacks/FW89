# SPDX-License-Identifier: MIT
#
# services/telephony (S8.3, D30): starts OsmocomBB's layer23 app (FW89_TELEPHONY: mobile,
# modem, or both: the mobile app with the modem app's GPRS stack) from third_party/osmocom. Built only with telephony switched on; without it this
# directory adds nothing to the image.
if(NOT FW89_TELEPHONY)
	return()
endif()

add_library(fw89_telephony STATIC src/telephony.c src/l1.c src/status.c)
target_include_directories(fw89_telephony PUBLIC include)
# The headers alone, for the SDK (services must not pull the stack's objects in).
add_library(fw89_telephony_if INTERFACE)
target_include_directories(fw89_telephony_if INTERFACE include)
target_link_libraries(fw89_telephony PRIVATE l23_${FW89_TELEPHONY}_main fw89_platform fw89_bus)
# The Osmocom code's exit() goes to the service's hook instead of ending the firmware
# (third_party/osmocom/port/nuttx/api/osmo_exit.h).
target_link_options(fw89_telephony INTERFACE -Wl,--wrap=exit -Wl,--wrap=_exit)
string(TOUPPER "${FW89_TELEPHONY}" app)
target_compile_definitions(fw89_telephony PRIVATE _POSIX_C_SOURCE=200809L
	FW89_TELEPHONY_${app}=1)
if(FW89_TELEPHONY STREQUAL "both")
	# The app is the mobile one (FW89_TELEPHONY_MOBILE: its main, its calls) with l23_gprs, whose
	# start (third_party/osmocom/port/nuttx/l23_gprs.c) hangs on the mobile app's VTY init, which runs once
	# before the configuration is read.
	target_compile_definitions(fw89_telephony PRIVATE FW89_TELEPHONY_MOBILE=1)
	target_link_libraries(fw89_telephony PRIVATE l23_gprs)
	target_link_options(fw89_telephony INTERFACE -Wl,--wrap=l23_vty_init)
endif()
