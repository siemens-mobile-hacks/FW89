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
/* When the sensor gave the middle of the last viewfinder picture (hal_time_us). */
uint64_t hal_camera_bridge_view_time(void);
/* A still as the bridge's own encoder makes it: the entropy-coded data of a baseline JPEG, 4:2:0,
 * up to its EOI marker, in a buffer for hal_dma_free. All components use the standard's Huffman
 * tables for luma; reciprocals are 256 / the divisors in zigzag order, for luma and chroma.
 * -ENOTSUP when the encoder failed: hal_camera_bridge_capture can still take the picture.
 * -EBADMSG likewise when its data are damaged: they are then in the buffer as they came. */
int hal_camera_bridge_jpeg(struct siecamera *camera, const struct siecamera_geometry *g,
        const uint8_t reciprocals[128], uint8_t **data, size_t *size, volatile bool *abort);
int hal_camera_bridge_exposure(struct siecamera *camera, int level);
int hal_camera_bridge_i2c(void *ctx, uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n);

/*
 * The SGOLD phones' cameras behind the display bridge (doc/hw/sgold-camera-sensors.md): siecamera's
 * Epson driver over the bridge's session. NULL on a phone without one, or when the build had no
 * scripts for it. One owner at a time (platform/camera/platform_camera_epson.c), and every
 * call of the driver inside hal_sgold_camera_begin() and _end(); its waits lend the bridge to the
 * panel and the card.
 */
struct siecamera_epson;
struct siecamera_epson *hal_sgold_camera(void);
/* The sensor's picture; before one was found, that of the first the phone's stock looks for (the
 * others of a phone differ by 64 rows at most). False without a camera. */
bool hal_sgold_camera_size(unsigned *width, unsigned *height);
/* The bridge awake and the sensor found and set up; outside a session. *abort ends a wait for a
 * frame. 0, -ENODEV when no sensor answers, -EIO. */
int hal_sgold_camera_open(volatile bool *abort);
void hal_sgold_camera_close(void);
bool hal_sgold_camera_begin(void);
void hal_sgold_camera_end(void);
/* Arm a single preview frame when the bridge has no usable frame line. */
bool hal_sgold_camera_prepare_frame(void);
/* S66 without a frame interrupt: one stopped frame from the view scaler,
 * two YUYV pixels per pair of words. Caller holds the bridge. */
struct siecamera_epson_window;
bool hal_sgold_camera_raw_view(void);
bool hal_sgold_camera_yuyv(const struct siecamera_epson_window *window, uint16_t *pixels, uint32_t bytes);
/* From here to the close as without a frame interrupt. False where that has no raw view. */
bool hal_sgold_camera_poll(void);
/* Bytes actually transferred by the most recent wide still, even on timeout. */
uint32_t hal_sgold_camera_fifo_bytes(void);
/* The stock waits for a still's frame at the line's other edge on the S1D13732. */
bool hal_sgold_camera_still_edge(bool still);
/* The shortest time between two of the sensor's frames since the open, 0 before two. */
uint32_t hal_sgold_camera_frame_us(void);
