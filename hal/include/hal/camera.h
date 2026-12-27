/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct siecamera;

/* EL71/E71 CIF and S75 W2182: third_party/siecamera over this board's port, with the
   sensors' startup tables from the build (tools/re/stock_camera.py). NULL on another phone or
   when the build had no tables. One owner at a time (platform/camera). */
struct siecamera *hal_camera(void);

struct siecamera_geometry;
int hal_camera_bridge_open(struct siecamera *camera);
void hal_camera_bridge_close(void);
int hal_camera_bridge_capture(struct siecamera *camera, const struct siecamera_geometry *g,
        uint8_t *frame, volatile bool *abort);
int hal_camera_bridge_exposure(struct siecamera *camera, int level);
int hal_camera_bridge_i2c(void *ctx, uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n);
