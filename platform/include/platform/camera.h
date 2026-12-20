/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAMERA_WIDTH     320
#define CAMERA_HEIGHT    240
#define CAMERA_BGR_BYTES (CAMERA_WIDTH * CAMERA_HEIGHT * 3)

/* The still sizes, the stock's CamAE choices (doc/hw/camera-stock.md): 1280x1024, 640x480,
   320x240 and the 240x320 wallpaper. */
#define CAMERA_SIZES 4
struct camera_size {
	uint16_t width, height;
	uint8_t mode; /* siecamera_modes row the CIF runs */
	bool half;
	uint16_t x, y; /* crop in the halved frame */
};
extern const struct camera_size camera_sizes[CAMERA_SIZES];

typedef int (*camera_write_fn)(void *ctx, const void *data, size_t n);
/* Fills rows 2p and 2p + 1 of the picture (width luma samples each) and their chroma (width / 2
   each), full-range BT.601 4:2:0. */
typedef void (*camera_pair_fn)(
        void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr);
/* Reads a captured picture through pair(pair_ctx, ...), any row pair in any order, before it
   returns; its return value is camera_picture's. */
typedef int (*camera_picture_fn)(
        void *ctx, unsigned width, unsigned height, camera_pair_fn pair, void *pair_ctx);

/* Users share one session: the first open powers the camera up, the last close down. Close
 * after every successful open, even after a failed frame. Calls are serialised. */
int camera_open(void);
int camera_close(void);
/* CAMERA_BGR_BYTES of preview, bottom row first (24-bit BMP pixel order). */
int camera_frame(uint8_t *bgr);
/* Captures one picture of camera_sizes[size] and lends it to fn (the SDK encodes it,
   services/encode) while the session is held. */
int camera_picture(unsigned size, camera_picture_fn fn, void *ctx);
/* One raw frame of camera_sizes[size]'s CIF mode with the register state (siecamera's
 * SCAMRAW1); size CAMERA_SIZES: the stock's recording row, 176x144 in the CIF's format 4 (its
 * layout unknown, doc/hw/camera-stock.md). Opens a session of its own if none is open. */
int camera_dump(unsigned size, camera_write_fn write, void *ctx);
/* The preview (camera_frame's BGR rows, bottom up) from CAMERA_WIDTH x CAMERA_HEIGHT row pairs:
   the camera's own conversion, for a picture that does not come from it (a recording's test). */
void camera_bgr(camera_pair_fn pair, void *ctx, uint8_t *bgr);

/* A video frame: one preview frame (320x240, the CIF's format 2), lent to fn at width x height
   (both even, at most 320x240): the centre at 4:3, else the preview's whole height at that
   shape, scaled (176x144: the centre 293x240 at 3/5); then, if bgr is not NULL, converted to the
   preview (as camera_frame). The CIF writes the next preview frame meanwhile. */
int camera_video_frame(
        unsigned width, unsigned height, camera_picture_fn fn, void *ctx, uint8_t *bgr);
/* The last preview or video frame's costs: waiting for the CIF, reading the picture's pairs
   (inside fn's time), converting the preview; and how long before fn got it the CIF had ended
   the frame; the sensor's frame period, measured (the shortest time between two frames of the
   stream so far, 0 before two) and as its registers give it (0: unknown). */
struct camera_video_stats {
	uint32_t capture_us, convert_us, preview_us, age_us;
	uint32_t sensor_us, sensor_expected_us;
};
void camera_video_stats(struct camera_video_stats *out);
/* Inside camera_video_frame's fn: how long before the call the CIF had ended the frame, for the
   picture's time. */
uint32_t camera_frame_age_us(void);
/* Ends the capture in progress and every later one with -ECANCELED until the last close. */
void camera_abort(void);
