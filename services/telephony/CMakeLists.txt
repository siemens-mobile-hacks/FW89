# SPDX-License-Identifier: MIT
#
# services/telephony (D30, D64): starts OsmocomBB's layer23 app from third_party/siegsm:
# the mobile app with the modem app's GPRS stack in it. Built only with FW89_TELEPHONY (every
# tools/fw89.py image); without it this directory adds nothing.
if(NOT FW89_TELEPHONY)
	return()
endif()

add_library(fw89_telephony STATIC src/telephony.c src/status.c src/cell.c src/sms.c
	src/sms_book.c src/sms_dat.c src/sms_sort.c src/ussd.c src/menu.c src/toolkit.c src/broadcast.c src/diag.c src/config.c
	src/network.c src/channels.c src/sim_info.c)
target_include_directories(fw89_telephony PUBLIC include)
# The headers alone, for the SDK (services must not pull the stack's objects in).
add_library(fw89_telephony_if INTERFACE)
target_include_directories(fw89_telephony_if INTERFACE include)
target_link_libraries(fw89_telephony PRIVATE siegsm fw89_platform fw89_bus fw89_settings
	fw89_safefile)
target_compile_definitions(fw89_telephony PRIVATE _POSIX_C_SOURCE=200809L)
