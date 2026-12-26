/* SPDX-License-Identifier: MIT */
/* The camera session over third_party/siecamera (D138): preview, stills, raw dumps. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <siecamera.h>
#include <platform/camera.h>
#include <platform/cpu.h>
#include <board.h>
#if FW89_IMAGE_HAS_S75
#include <platform/display.h>
#endif
#include <hal/camera.h>
#include <hal/os.h>

/* Halved sizes come from the 1280x960 frame (row 1). */
const struct camera_size camera_sizes[CAMERA_SIZES] = {
        {1280, 1024, 0, false, 0, 0},
        {640, 480, 1, true, 0, 0},
        {320, 240, 2, false, 0, 0},
        {240, 320, 1, true, 200, 80},
};

static hal_mutex_t lock;
static bool lock_ready;
static unsigned users;
static volatile bool aborted;
static struct siecamera *camera;
/* The preview frame, kept between sessions, and while the session streams two more: the CIF
   writes one while another is read (siecamera's stream; without interrupts it alternates
   single frames between preview and the first of them). */
static uint8_t *preview, *preview_more[2];
static struct siecamera_stream stream;
static struct camera_video_stats stats;

static void enter(void) {
	hal_irqstate_t irq = hal_irq_save();
	if (!lock_ready) {
		hal_mutex_init(&lock);
		lock_ready = true;
	}
	hal_irq_restore(irq);
	hal_mutex_lock(&lock);
}

static int session_up(void) {
	camera = hal_camera();
	if (!camera)
		return -ENODEV;
	int ret;
#if FW89_IMAGE_HAS_S75
	if (fw89_board_is(FW89_PHONE_S75)) {
		ret = display_bus_acquire();
		if (ret)
			return ret;
		ret = hal_camera_bridge_open(camera);
		display_bus_release();
	} else
#endif
	{
		ret = siecamera_detect(camera);
		if (!ret)
			ret = siecamera_power_up(camera);
	}
	if (!ret) {
		aborted = false;
		cpu_request(CPU_CLIENT_CAMERA, CPU_LEVEL_52M);
	}
	return ret;
}

static int session_down(void) {
	int ret = 0;
#if FW89_IMAGE_HAS_S75
	if (fw89_board_is(FW89_PHONE_S75)) {
		ret = display_bus_acquire();
		if (ret)
			return ret;
		hal_camera_bridge_close();
		display_bus_release();
	} else
#endif
		ret = siecamera_power_down(camera);
	for (unsigned i = 0; !ret && i < 2; i++) {
		if (preview_more[i])
			hal_dma_free(preview_more[i]);
		preview_more[i] = NULL;
	}
	/* A stuck CIF may still have a live SDRAM transaction. */
	if (!ret)
		cpu_request(CPU_CLIENT_CAMERA, CPU_LEVEL_6M5);
	return ret;
}

int camera_open(void) {
	enter();
	int ret = users ? 0 : session_up();
	if (!ret)
		users++;
	hal_mutex_unlock(&lock);
	return ret;
}

int camera_close(void) {
	enter();
	int ret = -EINVAL;
	if (users && !--users)
		ret = session_down();
	else if (users)
		ret = 0;
	hal_mutex_unlock(&lock);
	return ret;
}

void camera_abort(void) {
	aborted = true;
}

static void mode_geometry(unsigned mode, struct siecamera_geometry *g) {
	siecamera_geometry(&siecamera_modes[mode], camera->sensor->width, camera->sensor->height, g);
}

/* Captures into a DMA buffer of its own (freed by release), or preview's. */
static int capture(const struct siecamera_geometry *g, uint8_t **frame, bool skip) {
	/* Only the buffer in use when the CIF stalled may still be written. */
	if (camera->stalled)
		return -ETIMEDOUT;
	size_t size = siecamera_frame_bytes(g);
	uint8_t *buf = *frame;
	if (!buf)
		buf = hal_dma_alloc(size);
	if (!buf || !hal_dma_reachable(buf, size)) {
		hal_log(HAL_LOG_ERR, "camera: no %lu bytes for a %ux%u frame", (unsigned long)size,
		        g->width, g->height);
		if (buf && buf != *frame)
			hal_dma_free(buf);
		return -ENOMEM;
	}
#if FW89_IMAGE_HAS_S75
	if (fw89_board_is(FW89_PHONE_S75)) {
		*frame = buf;
		int rc = display_bus_acquire();
		if (rc)
			return rc;
		rc = hal_camera_bridge_capture(camera, g, buf, &aborted);
		display_bus_release();
		return rc;
	}
#endif
	int ret = skip ? siecamera_capture(camera, g, buf, &aborted) : 0;
	if (!ret)
		ret = siecamera_capture(camera, g, buf, &aborted);
	/* A CIF that would not stop may still write the buffer: it is never freed. */
	if (camera->stalled) {
		*frame = NULL;
		return ret ? ret : -ETIMEDOUT;
	}
	*frame = buf;
	return ret;
}

/* Stills and dumps at the stock's sensor timing (siecamera_video_timing): 1 when it changed, so
   the next frame, partly in the old timing, is skipped. */
static int still_timing(void) {
#if FW89_IMAGE_HAS_S75
	if (fw89_board_is(FW89_PHONE_S75))
		return 0;
#endif
	int ret = siecamera_capture_cancel(camera);
	if (!ret)
		ret = siecamera_stream_stop(camera);
	if (ret)
		return ret;
	int changed = siecamera_video_timing(camera, false);
	if (changed < 0)
		hal_log(HAL_LOG_WARN, "camera: stock timing failed %d", changed);
	return changed > 0;
}

static void release(uint8_t *frame) {
	if (frame && frame != preview)
		hal_dma_free(frame);
}

struct reader {
	struct siecamera_image im;
	uint8_t *work;
};

static void read_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	struct reader *r = ctx;
	siecamera_image_pair(&r->im, p, y0, y1, cb, cr, r->work);
}

/* A video picture's pairs, timed: the preview whole, its 4:3 centre, or another shape
   (176x144, 11:9) as the preview's whole height at that shape, scaled (siecamera_scale), so it
   shows what the preview shows less the sides. */
struct timed {
	camera_pair_fn fn;
	void *ctx;
	uint64_t us;
};

static void timed_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	struct timed *t = ctx;
	uint64_t start = hal_time_us();
	t->fn(t->ctx, p, y0, y1, cb, cr);
	t->us += hal_time_us() - start;
}

static void scale_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	siecamera_scale_pair(ctx, p, y0, y1, cb, cr);
}

static void frame_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	siecamera_frame_pair(ctx, p, y0, y1, cb, cr);
}

void camera_bgr(camera_pair_fn pair, void *ctx, uint8_t *bgr) {
	uint8_t y0[CAMERA_WIDTH], y1[CAMERA_WIDTH], cb[CAMERA_WIDTH / 2], cr[CAMERA_WIDTH / 2];
	for (unsigned p = 0; p < CAMERA_HEIGHT / 2; p++) {
		pair(ctx, p, y0, y1, cb, cr);
		uint8_t *out = bgr + (CAMERA_HEIGHT - 1 - 2 * p) * CAMERA_WIDTH * 3;
		siecamera_bgr_row(y0, cb, cr, CAMERA_WIDTH, out);
		siecamera_bgr_row(y1, cb, cr, CAMERA_WIDTH, out - CAMERA_WIDTH * 3);
	}
}

/* The next preview frame and when the CIF ended it: from the stream, or the single frame the CIF
   has been writing since the last call (then the next one starts in the other buffer). */
static int preview_capture(const struct siecamera_geometry *g, uint8_t **frame, uint64_t *ended) {
#if FW89_IMAGE_HAS_S75
	if (fw89_board_is(FW89_PHONE_S75)) {
		*frame = preview;
		int rc = capture(g, frame, false);
		*ended = hal_time_us();
		return rc;
	}
#endif
	/* The preview and video at the sensor's video timing; the frame after the change is mixed. */
	int changed = siecamera_video_timing(camera, true);
	if (changed < 0)
		hal_log(HAL_LOG_WARN, "camera: video timing failed %d", changed);
	bool mixed = changed > 0;
	if (!camera->stream && preview_more[1]) {
		uint8_t *const bufs[SIECAMERA_STREAM_BUFFERS] = {preview, preview_more[0], preview_more[1]};
		int ret = siecamera_stream_start(camera, &stream, g, bufs);
		if (ret && ret != -ENOTSUP)
			return ret;
	}
	if (camera->stream) {
		int ret = siecamera_stream_take(camera, &aborted, frame, ended);
		if (!ret && mixed)
			ret = siecamera_stream_take(camera, &aborted, frame, ended);
		/* After an error or an abort the next call starts again. */
		if (ret)
			siecamera_stream_stop(camera);
		return ret;
	}
	int ret;
	if (camera->pending) {
		*frame = camera->pending;
		ret = siecamera_capture_wait(camera, &aborted);
		if (camera->stalled)
			*frame = NULL;
	} else {
		*frame = preview;
		ret = capture(g, frame, mixed);
	}
	*ended = hal_time_us();
	if (!ret && preview_more[0])
		siecamera_capture_start(camera, g, *frame == preview ? preview_more[0] : preview);
	return ret;
}

/* The preview frame, then the part fn takes (if any), then the BGR preview (if bgr). */
static int preview_frame(
        unsigned width, unsigned height, camera_picture_fn fn, void *ctx, uint8_t *bgr) {
	enter();
	int ret = -EINVAL;
	if (users) {
		struct siecamera_geometry g;
		mode_geometry(2, &g);
		size_t size = siecamera_frame_bytes(&g);
		if (!preview)
			preview = hal_dma_alloc(size);
#if FW89_IMAGE_HAS_S75
		if (!fw89_board_is(FW89_PHONE_S75))
#endif
			for (unsigned i = 0; preview && i < 2; i++)
				if (!preview_more[i])
					preview_more[i] = hal_dma_alloc(size);
		uint8_t *frame = NULL;
		uint64_t start = hal_time_us(), ended = 0;
		ret = preview ? preview_capture(&g, &frame, &ended) : -ENOMEM;
		uint64_t captured = hal_time_us();
		stats = (struct camera_video_stats){(uint32_t)(captured - start), 0, 0,
		        (uint32_t)(captured - ended), camera->stream ? stream.shortest_us : 0,
		        camera->frame_us};
		if (!ret && fn) {
			struct siecamera_frame f = {frame, g.width, g.height, camera->sensor->cr_first};
			struct timed t = {frame_pair, &f, 0};
			struct reader r = {{f, false, (uint16_t)((g.width - width) / 2 & ~1u),
			                           (uint16_t)((g.height - height) / 2 & ~1u), (uint16_t)width,
			                           (uint16_t)height},
			        NULL};
			struct siecamera_scale *s = NULL;
			if (width * g.height != height * g.width) {
				s = malloc(sizeof(*s));
				ret = !s ? -ENOMEM : siecamera_scale_init(s, &f, width, height);
				t = (struct timed){scale_pair, s, 0};
			} else if (width != g.width) {
				r.work = malloc(SIECAMERA_IMAGE_WORK(g.width));
				ret = r.work ? 0 : -ENOMEM;
				t = (struct timed){read_pair, &r, 0};
			}
			if (!ret)
				ret = fn(ctx, width, height, timed_pair, &t);
			stats.convert_us = (uint32_t)t.us;
			free(s);
			free(r.work);
		}
		if (!ret && bgr) {
			uint64_t at = hal_time_us();
			struct siecamera_frame f = {frame, g.width, g.height, camera->sensor->cr_first};
			camera_bgr(frame_pair, &f, bgr);
			stats.preview_us = (uint32_t)(hal_time_us() - at);
		}
	}
	hal_mutex_unlock(&lock);
	return ret;
}

uint32_t camera_frame_age_us(void) {
	return stats.age_us;
}

void camera_video_stats(struct camera_video_stats *out) {
	enter();
	*out = stats;
	hal_mutex_unlock(&lock);
}

int camera_frame(uint8_t *bgr) {
	return bgr ? preview_frame(0, 0, NULL, NULL, bgr) : -EINVAL;
}

int camera_video_frame(
        unsigned width, unsigned height, camera_picture_fn fn, void *ctx, uint8_t *bgr) {
	if (!fn || !width || !height || width > CAMERA_WIDTH || height > CAMERA_HEIGHT || width % 2 ||
	        height % 2)
		return -EINVAL;
	return preview_frame(width, height, fn, ctx, bgr);
}

int camera_picture(unsigned size, camera_picture_fn fn, void *ctx) {
	if (size >= CAMERA_SIZES || !fn)
		return -EINVAL;
	const struct camera_size *s = &camera_sizes[size];
	enter();
	int ret = -EINVAL;
	if (users) {
		struct siecamera_geometry g;
		mode_geometry(s->mode, &g);
		uint8_t *frame = NULL;
		uint64_t start = hal_time_us();
		ret = still_timing();
		if (ret >= 0)
			ret = capture(&g, &frame, ret);
		uint64_t captured = hal_time_us();
		if (!ret) {
			struct reader r = {{{frame, g.width, g.height, camera->sensor->cr_first}, s->half, s->x,
			                           s->y, s->width, s->height},
			        malloc(SIECAMERA_IMAGE_WORK(g.width))};
			ret = r.work ? fn(ctx, s->width, s->height, read_pair, &r) : -ENOMEM;
			free(r.work);
			hal_log(HAL_LOG_INFO, "camera: picture %ux%u: capture %lu ms, use %lu ms (%d)",
			        s->width, s->height, (unsigned long)((captured - start) / 1000),
			        (unsigned long)((hal_time_us() - captured) / 1000), ret);
		}
		release(frame);
	}
	hal_mutex_unlock(&lock);
	return ret;
}

int camera_dump(unsigned size, camera_write_fn write, void *ctx) {
#if FW89_IMAGE_HAS_S75
	if (fw89_board_is(FW89_PHONE_S75))
		return -ENOTSUP;
#endif
	if (size > CAMERA_SIZES || !write)
		return -EINVAL;
	/* Past the still sizes: the stock's recording row, format 4. */
	unsigned mode = size == CAMERA_SIZES ? 3 : camera_sizes[size].mode;
	enter();
	bool own = !users;
	int ret = own ? session_up() : 0;
	if (!ret) {
		struct siecamera_geometry g;
		mode_geometry(mode, &g);
		uint8_t *frame = NULL;
		ret = still_timing();
		if (ret >= 0)
			ret = capture(&g, &frame, ret);
		if (!ret) {
			uint8_t header[SIECAMERA_DUMP_HEADER_MAX];
			size_t n = siecamera_dump_header(camera, &g, header);
			ret = write(ctx, header, n);
			if (!ret)
				ret = write(ctx, frame, siecamera_frame_bytes(&g));
		}
		release(frame);
		if (own) {
			int stop = session_down();
			if (!ret)
				ret = stop;
		}
	}
	hal_mutex_unlock(&lock);
	return ret;
}
