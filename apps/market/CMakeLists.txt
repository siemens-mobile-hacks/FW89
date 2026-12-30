# SPDX-License-Identifier: MIT
if(NOT FW89_SGOLD_SHELL AND NOT (FW89_SGOLD_FULL AND FW89_RAMBOOT))
	fw89_app(market market.c endpoint.c fetch.c url.c)
endif()
