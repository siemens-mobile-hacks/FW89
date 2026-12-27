/* SPDX-License-Identifier: MIT */
#include <siecamera.h>
#include <platform/camera.h>

void camera_rgb(camera_pair_fn pair, void *ctx, uint16_t *rgb, unsigned width, unsigned height) {
	uint8_t y[2][CAMERA_WIDTH], cb[CAMERA_WIDTH / 2], cr[CAMERA_WIDTH / 2];
	for (unsigned r = 0; r < height; r++) {
		unsigned row = (2 * r + 1) * CAMERA_HEIGHT / (2 * height);
		pair(ctx, row / 2, y[0], y[1], cb, cr);
		for (unsigned c = 0; c < width; c++) {
			unsigned x = (2 * c + 1) * CAMERA_WIDTH / (2 * width);
			*rgb++ = siecamera_rgb565(y[row & 1][x], cb[x / 2], cr[x / 2]);
		}
	}
}
