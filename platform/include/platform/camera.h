/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>

#define CAMERA_WIDTH 320
#define CAMERA_HEIGHT 240
#define CAMERA_BGR_BYTES (CAMERA_WIDTH * CAMERA_HEIGHT * 3)

/* Single owner, blocking. Close after every successful open, even after a failed frame.
 * The destination holds CAMERA_BGR_BYTES, bottom row first (24-bit BMP pixel order). */
int camera_open(void);
int camera_frame(uint8_t *bgr);
int camera_close(void);
