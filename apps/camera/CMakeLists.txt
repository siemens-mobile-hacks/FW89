# SPDX-License-Identifier: MIT
if(FW89_DIRECT_CAMERA)
	fw89_app(camera camera.c photo.c prefs.c)
elseif(FW89_BOARD MATCHES "^(sgold2-132x176|s75)$")
	fw89_app(camera bridge.c prefs.c)
endif()
