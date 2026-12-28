# SPDX-License-Identifier: MIT
# The 8 MiB SGOLD RAM boot and the shell have no room for it in a release.
if(FW89_TELEPHONY OR CMAKE_BUILD_TYPE STREQUAL "Debug" OR (FW89_SGOLD_FULL AND NOT FW89_RAMBOOT))
	fw89_app(developer developer.c dense.c sim.c sim_text.c sim_decode.c)
endif()
