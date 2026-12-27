/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A video frame, the widest viewfinder. */
#define CAMERA_WIDTH  320
#define CAMERA_HEIGHT 240

/* What this phone's camera has, in the order the calls below count them; -EINVAL past the last,
   -ENODEV without a camera. A still at a zoom step may be bigger or smaller where the camera's chip
   can't scale it (SGOLD). */
int camera_still_size(unsigned size, unsigned *width, unsigned *height);
int camera_video_size(unsigned size, unsigned *width, unsigned *height);
/* The zoom step in tenths, from 10. */
int camera_zoom(unsigned step);

/* --- SGOLD2's camera interface ---------------------------------------------------------------- */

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

/* Zoom steps: how much of the sensor's 1280 columns the widest picture takes; the others take the
   same share of theirs, about the same centre. */
#define CAMERA_ZOOMS 7
extern const uint16_t camera_zooms[CAMERA_ZOOMS];

/* --- Every phone's ----------------------------------------------------------------------------- */

enum camera_flash {
	CAMERA_FLASH_OFF,
	CAMERA_FLASH_ON,
	CAMERA_FLASH_AUTO, /* when the last viewfinder frame was dark */
};

/* Users share one session: the first open powers the camera up, the last close down. Close
 * after every successful open, even after a failed frame. Calls are serialised. */
int camera_open(void);
int camera_close(void);
/* What camera_view shows: the part of the scene that a still of that size takes at the zoom step,
   or a video of width x height (camera_aim_video). -EINVAL. The session starts at size 0, step
   0. */
int camera_aim(unsigned size, unsigned zoom);
int camera_aim_video(unsigned width, unsigned height, unsigned zoom);
/* The next viewfinder frame, width x height of RGB565, top row first; width at most
   CAMERA_WIDTH. A phone whose viewfinder frame is flatter than the picture (S75, 1280x1024)
   leaves out a little on every side, so the shape stays the picture's. */
int camera_view(uint16_t *rgb, unsigned width, unsigned height);
/* The brightness, -3..3 (siecamera_exposure), until the last close. */
int camera_exposure(int level);
/* Whether there is a light camera_picture can use: the steady LED, never the strobe. */
bool camera_has_flash(void);
/* Captures one picture of the size at the zoom step and lends it to fn (the SDK encodes it,
   services/encode) while the session is held. The light is out again before fn runs, unless it was
   on before. -ENOTSUP where the camera's chip gives nothing but its JPEG (SGOLD), as
   camera_lends_pictures says beforehand. */
bool camera_lends_pictures(void);
int camera_picture(
        unsigned size, unsigned zoom, enum camera_flash flash, camera_picture_fn fn, void *ctx);
/* The same with the JPEG made by the camera's own chip, where that is faster: fn gets the
   entropy-coded data up to the EOI marker (hal_camera_bridge_jpeg's), once. -ENOTSUP without a call
   of fn when only camera_picture makes this picture. */
typedef int (*camera_jpeg_fn)(
        void *ctx, unsigned width, unsigned height, const uint8_t *data, size_t n);
int camera_jpeg(unsigned size, unsigned zoom, enum camera_flash flash,
        const uint8_t reciprocals[128], camera_jpeg_fn fn, void *ctx);
/* A whole JPEG file (4:2:2) made by the camera's chip, lent to fn. -ENOTSUP without a call of fn on
   phones where the CPU makes the file. */
typedef int (*camera_file_fn)(void *ctx, const uint8_t *data, size_t n);
int camera_jpeg_file(unsigned size, unsigned zoom, unsigned quality, camera_file_fn fn, void *ctx);
/* One raw frame of camera_sizes[size]'s CIF mode with the register state (siecamera's
 * SCAMRAW1); size CAMERA_SIZES: the stock's recording row, 176x144 in the CIF's format 4 (its
 * layout unknown, doc/hw/camera-stock.md). Opens a session of its own if none is open. -ENOTSUP on
 * the S75 and SGOLD. */
int camera_dump(unsigned size, camera_write_fn write, void *ctx);
/* CAMERA_WIDTH x CAMERA_HEIGHT row pairs as camera_view's pixels, for a picture that does not come
   from the camera (a recording's test). */
void camera_rgb(camera_pair_fn pair, void *ctx, uint16_t *rgb, unsigned width, unsigned height);

/* Where camera_video_frame puts the viewfinder's picture of the same frame; rgb may be NULL. */
struct camera_screen {
	uint16_t *rgb;
	unsigned width, height;
};
/* A video frame at the aim's zoom step, lent to fn at width x height (both even, at most
   320x240): the centre at 4:3, else its whole height at that shape, scaled (176x144: the centre
   293x240 at 3/5); then converted for the screen. The CIF writes the next frame meanwhile. A new
   zoom step costs no frame: the ones already taken still come at the old step. */
int camera_video_frame(unsigned width, unsigned height, camera_picture_fn fn, void *ctx,
        const struct camera_screen *screen);
/* The last preview or video frame's costs: waiting for the CIF, reading the picture's pairs
   (inside fn's time), converting the preview; and how long before fn got it the middle of the
   frame was read from the sensor (a single frame: its end); the sensor's frame period, measured
   (the shortest time between two frames of the stream so far, 0 before two) and as its registers
   give it (0: unknown). */
struct camera_video_stats {
	uint32_t capture_us, convert_us, preview_us, age_us;
	uint32_t sensor_us, sensor_expected_us;
};
void camera_video_stats(struct camera_video_stats *out);
/* Inside camera_video_frame's fn: how long before the call the middle of the frame was read, for
   the picture's time (its end comes earlier the closer the zoom), and the frame's zoom step. */
uint32_t camera_frame_age_us(void);
unsigned camera_frame_zoom(void);
/* Ends the capture in progress and every later one with -ECANCELED until the last close. */
void camera_abort(void);
