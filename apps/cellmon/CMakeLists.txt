# SPDX-License-Identifier: MIT
# apps/cellmon: the cell monitor, the GSM cell and layer 1 live (doc/gsm-cell-monitor.md). It
# reads the stack through the SDK (fw89/cell.h), so it is built only with the telephony service.
if(NOT FW89_TELEPHONY)
	return()
endif()
fw89_app(cellmon cellmon.c)
