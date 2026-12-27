# SPDX-License-Identifier: MIT
if(NOT FW89_SGOLD_FULL AND NOT FW89_SGOLD_SHELL)
	fw89_app(market market.c fetch.c url.c)
endif()
