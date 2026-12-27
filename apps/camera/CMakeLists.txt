# SPDX-License-Identifier: MIT
if(FW89_HAS_CAMERA)
	fw89_app(camera camera.c photo.c prefs.c view.c)
endif()
