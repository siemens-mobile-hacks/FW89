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
/* A still as the bridge's own encoder makes it: the entropy-coded data of a baseline JPEG, 4:2:0,
 * up to its EOI marker, in a buffer for hal_dma_free. All components use the standard's Huffman
 * tables for luma; reciprocals are 256 / the divisors in zigzag order, for luma and chroma.
 * -ENOTSUP when the encoder failed: hal_camera_bridge_capture can still take the picture. */
int hal_camera_bridge_jpeg(struct siecamera *camera, const struct siecamera_geometry *g,
        const uint8_t reciprocals[128], uint8_t **data, size_t *size, volatile bool *abort);
int hal_camera_bridge_exposure(struct siecamera *camera, int level);
int hal_camera_bridge_i2c(void *ctx, uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n);
