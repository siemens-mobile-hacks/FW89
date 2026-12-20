/* SPDX-License-Identifier: MIT */
/* The camera session over third_party/siecamera (D138): preview, stills, raw dumps. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <siecamera.h>
#include <platform/camera.h>
#include <platform/cpu.h>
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
/* The preview frame, kept between sessions. */
static uint8_t *preview;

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
	int ret = siecamera_detect(camera);
	if (!ret)
		ret = siecamera_power_up(camera);
	if (!ret) {
		aborted = false;
		cpu_request(CPU_CLIENT_CAMERA, CPU_LEVEL_52M);
	}
	return ret;
}

static int session_down(void) {
	int ret = siecamera_power_down(camera);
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
static int capture(const struct siecamera_geometry *g, uint8_t **frame) {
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
	int ret = siecamera_capture(camera, g, buf, &aborted);
	/* A CIF that would not stop may still write the buffer: it is never freed. */
	if (camera->stalled) {
		*frame = NULL;
		return ret ? ret : -ETIMEDOUT;
	}
	*frame = buf;
	return ret;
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

/* The preview frame, then the part fn takes (if any), then the BGR preview (if bgr). */
static int preview_frame(
        unsigned width, unsigned height, camera_picture_fn fn, void *ctx, uint8_t *bgr) {
	enter();
	int ret = -EINVAL;
	if (users) {
		struct siecamera_geometry g;
		mode_geometry(2, &g);
		if (!preview)
			preview = hal_dma_alloc(siecamera_frame_bytes(&g));
		uint8_t *frame = preview;
		ret = preview ? capture(&g, &frame) : -ENOMEM;
		if (!ret && fn) {
			struct reader r = {{{frame, g.width, g.height, camera->sensor->cr_first}, false,
			                           (uint16_t)((g.width - width) / 2 & ~1u),
			                           (uint16_t)((g.height - height) / 2 & ~1u), (uint16_t)width,
			                           (uint16_t)height},
			        malloc(SIECAMERA_IMAGE_WORK(g.width))};
			ret = r.work ? fn(ctx, width, height, read_pair, &r) : -ENOMEM;
			free(r.work);
		}
		if (!ret && bgr) {
			struct siecamera_frame f = {frame, g.width, g.height, camera->sensor->cr_first};
			camera_bgr(frame_pair, &f, bgr);
		}
	}
	hal_mutex_unlock(&lock);
	return ret;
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
		ret = capture(&g, &frame);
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
		ret = capture(&g, &frame);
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
