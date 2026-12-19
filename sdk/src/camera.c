/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fw89/system/camera.h>
#include <platform/camera.h>

_Static_assert(
        FW89_CAMERA_WIDTH == CAMERA_WIDTH && FW89_CAMERA_HEIGHT == CAMERA_HEIGHT, "geometry");

int fw89_camera_open(void) {
#ifdef FW89_DIRECT_CAMERA
	return camera_open();
#else
	return -ENODEV;
#endif
}
int fw89_camera_frame(uint8_t *bgr) {
#ifdef FW89_DIRECT_CAMERA
	return camera_frame(bgr);
#else
	(void)bgr;
	return -ENODEV;
#endif
}
int fw89_camera_close(void) {
#ifdef FW89_DIRECT_CAMERA
	return camera_close();
#else
	return -ENODEV;
#endif
}
