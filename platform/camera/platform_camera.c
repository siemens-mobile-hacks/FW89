/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <platform/camera.h>
#include <platform/cpu.h>
#include <hal/camera.h>

_Static_assert(CAMERA_WIDTH == HAL_CAMERA_WIDTH && CAMERA_HEIGHT == HAL_CAMERA_HEIGHT, "geometry");

int camera_open(void) {
	int ret = hal_camera_open();
	if (!ret)
		cpu_request(CPU_CLIENT_CAMERA, CPU_LEVEL_52M);
	return ret;
}

int camera_close(void) {
	int ret = hal_camera_close();
	/* A stuck CIF may still have a live SDRAM transaction. */
	if (!ret)
		cpu_request(CPU_CLIENT_CAMERA, CPU_LEVEL_6M5);
	return ret;
}

static uint8_t clamp(int n) {
	return n < 0 ? 0 : n > 255 ? 255 : (uint8_t)n;
}

int camera_frame(uint8_t *bgr) {
	if (!bgr)
		return -EINVAL;
	const uint8_t *y;
	int ret = hal_camera_frame(&y);
	if (ret)
		return ret;
	/* Assumed I420 with studio-range BT.601. Verify with bars on the handset. */
	const uint8_t *cb = y + CAMERA_WIDTH * CAMERA_HEIGHT;
	const uint8_t *cr = cb + CAMERA_WIDTH * CAMERA_HEIGHT / 4;
	for (unsigned row = 0; row < CAMERA_HEIGHT; row++) {
		uint8_t *out = bgr + (CAMERA_HEIGHT - 1 - row) * CAMERA_WIDTH * 3;
		for (unsigned x = 0; x < CAMERA_WIDTH; x++) {
			unsigned i = (row / 2) * (CAMERA_WIDTH / 2) + x / 2;
			int u = cb[i] - 128, v = cr[i] - 128, l = 298 * (*y++ - 16) + 128;
			*out++ = clamp((l + 516 * u) >> 8);
			*out++ = clamp((l - 100 * u - 208 * v) >> 8);
			*out++ = clamp((l + 409 * v) >> 8);
		}
	}
	return 0;
}
