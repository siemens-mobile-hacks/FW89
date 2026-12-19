/* SPDX-License-Identifier: MIT */
/* FW89's own Camera package only (D131). One worker owns the session.
 * Read into FW89_CAMERA_BYTES of bottom-up 24-bit BGR. Always close after open succeeds. */
#pragma once
#include <stdint.h>

#define FW89_CAMERA_WIDTH  320
#define FW89_CAMERA_HEIGHT 240
#define FW89_CAMERA_BYTES  (FW89_CAMERA_WIDTH * FW89_CAMERA_HEIGHT * 3)

int fw89_camera_open(void);
int fw89_camera_frame(uint8_t *bgr);
int fw89_camera_close(void);
