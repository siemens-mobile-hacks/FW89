# SPDX-License-Identifier: MIT
#
# services/telephony (S8.3, D30, D64): starts OsmocomBB's layer23 app from third_party/osmocom:
# the mobile app with the modem app's GPRS stack in it. Built only with FW89_TELEPHONY (every
# tools/fw89.py image); without it this directory adds nothing.
if(NOT FW89_TELEPHONY)
	return()
endif()

add_library(fw89_telephony STATIC src/telephony.c src/l1.c src/status.c)
target_include_directories(fw89_telephony PUBLIC include)
# The headers alone, for the SDK (services must not pull the stack's objects in).
add_library(fw89_telephony_if INTERFACE)
target_include_directories(fw89_telephony_if INTERFACE include)
target_link_libraries(fw89_telephony PRIVATE l23_both_main l23_gprs fw89_platform fw89_bus fw89_settings
	fw89_safefile)
# The Osmocom code's exit() goes to the service's hook instead of ending the firmware
# (third_party/osmocom/port/nuttx/api/osmo_exit.h).
target_link_options(fw89_telephony INTERFACE -Wl,--wrap=exit -Wl,--wrap=_exit)
target_compile_definitions(fw89_telephony PRIVATE _POSIX_C_SOURCE=200809L)
# l23_gprs's start (third_party/osmocom/port/nuttx/l23_gprs.c) hangs on the mobile app's VTY
# init, which runs once before the configuration is read.
target_link_options(fw89_telephony INTERFACE -Wl,--wrap=l23_vty_init)
