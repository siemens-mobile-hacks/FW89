/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAMERA_WIDTH     320
#define CAMERA_HEIGHT    240
#define CAMERA_BGR_BYTES (CAMERA_WIDTH * CAMERA_HEIGHT * 3)

/* The still sizes, the stock's CamAE choices (doc/hw/camera-stock.md): 1280x1024, 640x480,
   320x240, 160x120 and the 240x320 wallpaper. */
#define CAMERA_SIZES 5
struct camera_size {
	uint16_t width, height;
	uint8_t mode; /* siecamera_modes row the CIF runs */
	bool half;
	uint16_t x, y; /* crop in the halved frame */
};
extern const struct camera_size camera_sizes[CAMERA_SIZES];

enum camera_format {
	CAMERA_JPEG,
	CAMERA_BMP, /* bottom-up 24-bit, for debugging */
};

typedef int (*camera_write_fn)(void *ctx, const void *data, size_t n);

/* Users share one session: the first open powers the camera up, the last close down. Close
 * after every successful open, even after a failed frame. Calls are serialised. */
int camera_open(void);
int camera_close(void);
/* CAMERA_BGR_BYTES of preview, bottom row first (24-bit BMP pixel order). */
int camera_frame(uint8_t *bgr);
/* One still of camera_sizes[size], written through write. quality 1..100 for JPEG. */
int camera_still(unsigned size, enum camera_format format, unsigned quality, camera_write_fn write,
        void *ctx);
/* One raw frame of camera_sizes[size]'s CIF mode with the register state (siecamera's
 * SCAMRAW1). Opens a session of its own if none is open. */
int camera_dump(unsigned size, camera_write_fn write, void *ctx);
/* Ends the capture in progress and every later one with -ECANCELED until the last close. */
void camera_abort(void);
