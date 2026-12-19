/* SPDX-License-Identifier: MIT */
/* The camera session over third_party/siecamera (D136): preview, stills, raw dumps. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <siecamera.h>
#include <platform/camera.h>
#include <platform/cpu.h>
#include <hal/camera.h>
#include <hal/os.h>

/* Halved sizes come from the 1280x960 frame (row 1) or the 320x240 one (row 2). */
const struct camera_size camera_sizes[CAMERA_SIZES] = {
        {1280, 1024, 0, false, 0, 0},
        {640, 480, 1, true, 0, 0},
        {320, 240, 2, false, 0, 0},
        {160, 120, 2, true, 0, 0},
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

int camera_frame(uint8_t *bgr) {
	if (!bgr)
		return -EINVAL;
	enter();
	int ret = -EINVAL;
	if (users) {
		struct siecamera_geometry g;
		mode_geometry(2, &g);
		if (!preview)
			preview = hal_dma_alloc(siecamera_frame_bytes(&g));
		uint8_t *frame = preview;
		ret = preview ? capture(&g, &frame) : -ENOMEM;
		if (!ret) {
			struct siecamera_frame f = {frame, g.width, g.height, camera->sensor->cr_first};
			uint8_t y0[CAMERA_WIDTH], y1[CAMERA_WIDTH], cb[CAMERA_WIDTH / 2], cr[CAMERA_WIDTH / 2];
			for (unsigned p = 0; p < CAMERA_HEIGHT / 2; p++) {
				siecamera_frame_pair(&f, p, y0, y1, cb, cr);
				uint8_t *out = bgr + (CAMERA_HEIGHT - 1 - 2 * p) * CAMERA_WIDTH * 3;
				siecamera_bgr_row(y0, cb, cr, CAMERA_WIDTH, out);
				siecamera_bgr_row(y1, cb, cr, CAMERA_WIDTH, out - CAMERA_WIDTH * 3);
			}
		}
	}
	hal_mutex_unlock(&lock);
	return ret;
}

static void le32(uint8_t *p, uint32_t v) {
	for (unsigned i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

static int write_bmp(const struct siecamera_image *im, camera_write_fn write, void *ctx) {
	unsigned w = im->width, h = im->height, row = w * 3;
	uint8_t header[54] = {'B', 'M'};
	le32(header + 2, sizeof(header) + row * h);
	le32(header + 10, sizeof(header));
	le32(header + 14, 40);
	le32(header + 18, w);
	le32(header + 22, h);
	header[26] = 1;
	header[28] = 24;
	le32(header + 34, row * h);
	int ret = write(ctx, header, sizeof(header));
	size_t scratch_size = SIECAMERA_IMAGE_WORK(im->frame.width);
	uint8_t *work = malloc(3 * w + scratch_size + 2 * row);
	if (!work)
		return ret ? ret : -ENOMEM;
	uint8_t *y0 = work, *y1 = y0 + w, *cb = y1 + w, *cr = cb + w / 2, *scratch = cr + w / 2;
	uint8_t *out = scratch + scratch_size;
	for (unsigned p = h / 2; !ret && p-- > 0;) {
		siecamera_image_pair(im, p, y0, y1, cb, cr, scratch);
		siecamera_bgr_row(y1, cb, cr, w, out);
		siecamera_bgr_row(y0, cb, cr, w, out + row);
		ret = write(ctx, out, 2 * row);
	}
	free(work);
	return ret;
}

int camera_still(unsigned size, enum camera_format format, unsigned quality, camera_write_fn write,
        void *ctx) {
	if (size >= CAMERA_SIZES || !write || quality < 1 || quality > 100)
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
			struct siecamera_image im = {{frame, g.width, g.height, camera->sensor->cr_first},
			        s->half, s->x, s->y, s->width, s->height};
			if (format == CAMERA_BMP) {
				ret = write_bmp(&im, write, ctx);
			} else {
				void *work = malloc(siecamera_jpeg_work(&im));
				ret = work ? siecamera_jpeg(&im, quality, write, ctx, work) : -ENOMEM;
				free(work);
			}
			hal_log(HAL_LOG_INFO, "camera: still %ux%u %s q%u: capture %lu ms, encode %lu ms (%d)",
			        s->width, s->height, format == CAMERA_BMP ? "BMP" : "JPEG", quality,
			        (unsigned long)((captured - start) / 1000),
			        (unsigned long)((hal_time_us() - captured) / 1000), ret);
		}
		release(frame);
	}
	hal_mutex_unlock(&lock);
	return ret;
}

int camera_dump(unsigned size, camera_write_fn write, void *ctx) {
	if (size >= CAMERA_SIZES || !write)
		return -EINVAL;
	enter();
	bool own = !users;
	int ret = own ? session_up() : 0;
	if (!ret) {
		struct siecamera_geometry g;
		mode_geometry(camera_sizes[size].mode, &g);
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
