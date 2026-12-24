# SPDX-License-Identifier: MIT
if(NOT FW89_SGOLD_FULL AND NOT FW89_SGOLD_SHELL)
	fw89_app(market market.c ../browser/fetch.c ../browser/url.c)
	target_compile_definitions(fw89_app_apps PRIVATE FW89_MARKET)
endif()
