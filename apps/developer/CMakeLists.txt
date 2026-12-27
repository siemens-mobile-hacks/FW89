# SPDX-License-Identifier: MIT
if(FW89_TELEPHONY OR CMAKE_BUILD_TYPE STREQUAL "Debug")
	fw89_app(developer developer.c dense.c sim.c sim_text.c sim_decode.c)
endif()
