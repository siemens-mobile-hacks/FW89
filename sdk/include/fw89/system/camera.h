/* SPDX-License-Identifier: MIT */
/* FW89's own Camera package only (D131). One worker drives the session; fw89_camera_abort may
 * come from any thread. Always close after open succeeds. */
#pragma once
#include <stdint.h>

/* The preview: FW89_CAMERA_BYTES of bottom-up 24-bit BGR. */
#define FW89_CAMERA_WIDTH  320
#define FW89_CAMERA_HEIGHT 240
#define FW89_CAMERA_BYTES  (FW89_CAMERA_WIDTH * FW89_CAMERA_HEIGHT * 3)

enum fw89_camera_format {
	FW89_CAMERA_JPEG,
	FW89_CAMERA_BMP, /* bottom-up 24-bit, for debugging */
};

int fw89_camera_open(void);
int fw89_camera_frame(uint8_t *bgr);
int fw89_camera_close(void);
/* The still sizes in order, largest first; -EINVAL past the last. */
int fw89_camera_size(unsigned index, unsigned *width, unsigned *height);
/* One still of size index into fd (left open). quality 1..100 for JPEG. */
int fw89_camera_still(unsigned index, enum fw89_camera_format format, unsigned quality, int fd);
/* Ends the frame or still in progress with -ECANCELED, and later ones until the close. */
void fw89_camera_abort(void);
/* A raw frame of size index's CIF mode with the register state (siecamera SCAMRAW1). */
int fw89_camera_dump(unsigned index, int fd);
