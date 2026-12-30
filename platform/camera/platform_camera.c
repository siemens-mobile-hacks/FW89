/* SPDX-License-Identifier: MIT */
/* The camera session over third_party/siecamera (D138): preview, stills, raw dumps. */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <siecamera.h>
#include <platform/camera.h>
#include <platform/cpu.h>
#include <board.h>
#include <platform/display.h>
#include <platform/logs.h>
#include <hal/camera.h>
#include <hal/os.h>

/* Halved sizes come from the 1280x960 frame (row 1). */
const struct camera_size camera_sizes[CAMERA_SIZES] = {
        {1280, 1024, 0, false, 0, 0},
        {640, 480, 1, true, 0, 0},
        {320, 240, 2, false, 0, 0},
        {240, 320, 1, true, 200, 80},
};

const uint16_t camera_zooms[CAMERA_ZOOMS] = {1280, 1120, 960, 800, 640, 480, 320};

int camera_still_size(unsigned size, unsigned *width, unsigned *height) {
	if (size >= CAMERA_SIZES || !width || !height)
		return -EINVAL;
	*width = camera_sizes[size].width;
	*height = camera_sizes[size].height;
	return 0;
}

int camera_video_size(unsigned size, unsigned *width, unsigned *height) {
	static const uint16_t sizes[][2] = {{176, 144}, {320, 240}};
	if (size >= sizeof(sizes) / sizeof(sizes[0]) || !width || !height)
		return -EINVAL;
	*width = sizes[size][0];
	*height = sizes[size][1];
	return 0;
}

int camera_zoom(unsigned step) {
	if (step >= CAMERA_ZOOMS)
		return -EINVAL;
	return (int)((10u * camera_zooms[0] + camera_zooms[step] / 2u) / camera_zooms[step]);
}

/* The widest viewfinder frame, 320x256 for the sensor's own 5:4. */
#define VIEW_BYTES (CAMERA_WIDTH * 256u * 3 / 2)
/* The least the CIF is asked for: a smaller output comes in its format 4 (siecamera_geometry). */
#define CROP_MIN 192u
/* A mean luma the sensors' exposure control stays well above, at its darkest setting too, until it
   runs out of light. */
#define DARK_LUMA 40u
/* From the light coming on to the capture: the exposure control follows it. */
#define FLASH_SETTLE_US 400000u

/* Longer than a screen change's animation. */
#define DRAWN_WAIT_MS 500u

/* A centred part of the sensor. */
struct field {
	unsigned w, h;
};

static hal_mutex_t lock;
static bool lock_ready;
static unsigned users;
static volatile bool aborted;
static struct siecamera *camera;
/* The preview frame, kept between sessions, and while the session streams two more: the CIF
   writes one while another is read (siecamera's stream; without interrupts it alternates
   single frames between preview and the first of them). */
static uint8_t *preview, *preview_more[2], *stalled_frame;
static struct siecamera_stream stream;
static struct siecamera_geometry pending; /* of siecamera's pending single frame */
static struct {
	struct field whole, field; /* before and after the zoom */
	struct siecamera_mode mode;
} aim;
static unsigned zoom_step;
static unsigned frame_zoom; /* the step of the frame lent last: a recording's may be older */
static unsigned seen_luma;  /* the last viewfinder frame's mean */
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

static bool bridge(void) {
#if FW89_IMAGE_HAS_W2182
	return fw89_board()->w2182;
#else
	return false;
#endif
}

/* The CIF crop around f and what it writes: out_w x out_h, or the crop itself with out_w 0. */
static struct siecamera_mode mode_for(const struct field *f, unsigned out_w, unsigned out_h) {
	unsigned w = (f->w + 31) & ~31u;
	if (w < CROP_MIN)
		w = CROP_MIN;
	/* The CIF's first row is even: a multiple of 4 rows is centred. */
	unsigned h = ((out_w ? w * out_h / out_w : w * f->h / f->w) + 3) & ~3u;
	return (struct siecamera_mode){(uint16_t)(out_w ? out_w : w), (uint16_t)(out_w ? out_h : h),
	        (uint16_t)((1280 - w) / 2), (uint16_t)((1024 - h) / 2), (uint16_t)w, (uint16_t)h};
}

static struct field zoomed(const struct field *whole, unsigned zoom) {
	return (struct field){
	        whole->w * camera_zooms[zoom] / 1280, whole->h * camera_zooms[zoom] / 1280};
}

/* The viewfinder on f's part at a zoom step, in the frame shape nearest to it. */
static void aim_at(const struct field *f, unsigned zoom) {
	aim.whole = *f;
	aim.field = zoomed(f, zoom);
	zoom_step = zoom;
	if (bridge())
		aim.mode = siecamera_modes[2];
	else if (f->h > f->w)
		aim.mode = mode_for(&aim.field, 192, 256);
	else if (f->h > 960)
		aim.mode = mode_for(&aim.field, 320, 256);
	else
		aim.mode = mode_for(&(struct field){camera_zooms[zoom], 0}, 320, 240);
}

/* A still's part of the sensor: the wallpaper's is the middle of the halved frame. */
static struct field still_field(unsigned size) {
	const struct camera_size *s = &camera_sizes[size];
	if (s->half)
		return (struct field){2u * s->width, 2u * s->height};
	return (struct field){siecamera_modes[s->mode].crop_w, siecamera_modes[s->mode].crop_h};
}

/* A video's: the 1280x960 at 4:3, else its whole height. */
static struct field video_field(unsigned width, unsigned height) {
	unsigned w = (960 * width / height + 2) & ~3u;
	return (struct field){w < 1280 ? w : 1280, 960};
}

/* f in a frame of g; what the frame lacks of its height goes from the sides too. */
static struct siecamera_area area_in(const struct field *f, const struct siecamera_geometry *g,
        uint8_t *frame, unsigned width, unsigned height) {
	unsigned w = f->w, h = f->h;
	if (h > g->crop_h) {
		w = w * g->crop_h / h;
		h = g->crop_h;
	}
	if (w > g->crop_w)
		w = g->crop_w;
	w = (w * g->width + g->crop_w / 2) / g->crop_w;
	h = (h * g->height + g->crop_h / 2) / g->crop_h;
	return (struct siecamera_area){{frame, g->width, g->height, camera->sensor->cr_first},
	        (uint16_t)((g->width - w) / 2), (uint16_t)((g->height - h) / 2), (uint16_t)w,
	        (uint16_t)h, (uint16_t)width, (uint16_t)height};
}

#if FW89_IMAGE_HAS_W2182
/* The display's bus for the bridge, which shares it, once the screen is drawn whole. */
static int bridge_bus(void) {
	for (unsigned ms = 0; display_drawing() && !aborted && ms < DRAWN_WAIT_MS; ms += 2)
		hal_msleep(2);
	return display_bus_acquire();
}
#endif

static void release_stalled_frame(void) {
	if (stalled_frame && !camera->stalled) {
		hal_dma_free(stalled_frame);
		stalled_frame = NULL;
	}
}

static int session_up(void) {
	camera = hal_camera();
	if (!camera)
		return -ENODEV;
	int ret;
#if FW89_IMAGE_HAS_W2182
	if (fw89_board()->w2182) {
		aborted = false;
		ret = bridge_bus();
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
		release_stalled_frame();
	}
	if (!ret) {
		aborted = false;
		seen_luma = 255;
		aim_at(&(struct field){1280, 1024}, 0);
		cpu_request(CPU_CLIENT_CAMERA, CPU_LEVEL_52M);
	}
	return ret;
}

static int session_down(void) {
	int ret = 0;
#if FW89_IMAGE_HAS_W2182
	if (fw89_board()->w2182) {
		ret = display_bus_acquire();
		if (ret)
			return ret;
		hal_camera_bridge_close();
		display_bus_release();
	} else
#endif
		ret = siecamera_power_down(camera);
	release_stalled_frame();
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

static void geometry(const struct siecamera_mode *mode, struct siecamera_geometry *g) {
	siecamera_geometry(mode, camera->sensor->width, camera->sensor->height, g);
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
#if FW89_IMAGE_HAS_W2182
	if (fw89_board()->w2182) {
		*frame = buf;
		int rc = bridge_bus();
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
	/* Keep a separately allocated frame until the CIF drains. Preview buffers stay owned. */
	if (camera->stalled) {
		if (!*frame)
			stalled_frame = buf;
		*frame = NULL;
		return ret ? ret : -ETIMEDOUT;
	}
	*frame = buf;
	return ret;
}

/* Stills and dumps at the stock's sensor timing (siecamera_video_timing): 1 when it changed, so
   the next frame, partly in the old timing, is skipped. */
static int still_timing(void) {
#if FW89_IMAGE_HAS_W2182
	if (fw89_board()->w2182)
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

struct zoomer {
	struct siecamera_area area;
	void *work;
};

static void zoom_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	struct zoomer *z = ctx;
	siecamera_zoom_pair(&z->area, p, y0, y1, cb, cr, z->work);
}

static int zoomer_init(struct zoomer *z) {
	z->work = malloc(siecamera_zoom_work(&z->area));
	return z->work ? siecamera_zoom_init(&z->area, z->work) : -ENOMEM;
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

/* The part of the frame the aim (or a video's field) is on, for the screen. */
static int show(const struct siecamera_area *a, uint16_t *rgb) {
	struct siecamera_view *v = malloc(sizeof(*v));
	int ret = v ? siecamera_view_init(v, a) : -ENOMEM;
	uint32_t sum = 0;
	for (unsigned y = 0; !ret && y < a->height; y++)
		sum += siecamera_view_row(v, y, rgb + y * a->width);
	if (!ret)
		seen_luma = sum / (a->width * a->height);
	free(v);
	return ret;
}

/* The next preview frame and when the CIF ended it: from the stream, or the single frame the CIF
   has been writing since the last call (then the next one starts in the other buffer). For a
   recording g becomes the frame's, still the old one just after a zoom step; else frames of the
   old one are skipped. */
static int preview_capture(
        struct siecamera_geometry *g, bool recording, uint8_t **frame, uint64_t *ended) {
#if FW89_IMAGE_HAS_W2182
	if (fw89_board()->w2182) {
		*frame = preview;
		int rc = capture(g, frame, false);
		*ended = rc ? hal_time_us() : hal_camera_bridge_view_time();
		return rc;
	}
#endif
	/* The preview and video at the sensor's video timing; the frame after the change is mixed. */
	int changed = siecamera_video_timing(camera, true);
	if (changed < 0)
		hal_log(HAL_LOG_WARN, "camera: video timing failed %d", changed);
	bool mixed = changed > 0;
	bool moved = camera->stream && !siecamera_same_geometry(&stream.g, g) &&
	             siecamera_stream_change(camera, g);
	if ((moved || !camera->stream) && preview_more[1]) {
		uint8_t *const bufs[SIECAMERA_STREAM_BUFFERS] = {preview, preview_more[0], preview_more[1]};
		int ret = siecamera_stream_start(camera, &stream, g, bufs);
		if (ret && ret != -ENOTSUP)
			return ret;
	}
	if (camera->stream) {
		int ret = siecamera_stream_take(camera, &aborted, frame, ended);
		if (!ret && mixed)
			ret = siecamera_stream_take(camera, &aborted, frame, ended);
		while (!ret && !recording && !siecamera_same_geometry(&stream.of[stream.held], g))
			ret = siecamera_stream_take(camera, &aborted, frame, ended);
		/* After an error or an abort the next call starts again. */
		if (ret)
			siecamera_stream_stop(camera);
		else
			*g = stream.of[stream.held];
		return ret;
	}
	int ret = 0;
	if (camera->pending && !siecamera_same_geometry(&pending, g))
		ret = siecamera_capture_cancel(camera);
	if (ret)
		return ret;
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
	if (!ret && preview_more[0]) {
		pending = *g;
		siecamera_capture_start(camera, g, *frame == preview ? preview_more[0] : preview);
	}
	return ret;
}

static int preview_buffers(void) {
	if (!preview)
		preview = hal_dma_alloc(VIEW_BYTES);
	for (unsigned i = 0; preview && !bridge() && i < 2; i++)
		if (!preview_more[i])
			preview_more[i] = hal_dma_alloc(VIEW_BYTES);
	return preview ? 0 : -ENOMEM;
}

/* The frame of g lent to fn as a video of width x height showing f. */
static int lend_video(const struct siecamera_geometry *g, const struct field *f, uint8_t *frame,
        unsigned width, unsigned height, camera_picture_fn fn, void *ctx) {
	struct siecamera_frame whole = {frame, g->width, g->height, camera->sensor->cr_first};
	struct timed t = {frame_pair, &whole, 0};
	struct zoomer z = {area_in(f, g, frame, width, height), NULL};
	struct siecamera_scale *s = NULL;
	int ret = 0;
	if (g->crop_w != camera_zooms[frame_zoom]) {
		/* The S75's sensor frame is always the whole one. */
		ret = zoomer_init(&z);
		t = (struct timed){zoom_pair, &z, 0};
	} else if (width != g->width || height != g->height) {
		s = malloc(sizeof(*s));
		ret = s ? siecamera_scale_init(s, &whole, width, height) : -ENOMEM;
		t = (struct timed){scale_pair, s, 0};
	}
	if (!ret)
		ret = fn(ctx, width, height, timed_pair, &t);
	stats.convert_us = (uint32_t)t.us;
	free(s);
	free(z.work);
	return ret;
}

/* The aim's next frame: to fn (if any) as a video, then to the screen (if it has pixels). */
static int preview_frame(unsigned width, unsigned height, camera_picture_fn fn, void *ctx,
        const struct camera_screen *screen) {
	struct siecamera_geometry g;
	geometry(&aim.mode, &g);
	uint8_t *frame = NULL;
	uint64_t start = hal_time_us(), ended = 0;
	int ret = preview_buffers();
	if (!ret)
		ret = preview_capture(&g, fn, &frame, &ended);
	uint64_t captured = hal_time_us();
	/* The CIF ends a smaller part of the sensor earlier; its middle row is always the same. */
	uint32_t half =
	        camera->stream ? camera->frame_us * g.crop_h / (2u * camera->sensor->height) : 0;
	stats = (struct camera_video_stats){(uint32_t)(captured - start), 0, 0,
	        (uint32_t)(captured - ended) + half, camera->stream ? stream.shortest_us : 0,
	        camera->frame_us};
	frame_zoom = zoom_step;
	/* A video's crop is as wide as its step. */
	for (unsigned i = 0; fn && !bridge() && i < CAMERA_ZOOMS; i++)
		if (camera_zooms[i] == g.crop_w)
			frame_zoom = i;
	struct field f = zoomed(&aim.whole, frame_zoom);
	if (!ret && fn)
		ret = lend_video(&g, &f, frame, width, height, fn, ctx);
	if (!ret && screen && screen->rgb) {
		uint64_t at = hal_time_us();
		struct siecamera_area a = area_in(&f, &g, frame, screen->width, screen->height);
		ret = show(&a, screen->rgb);
		stats.preview_us = (uint32_t)(hal_time_us() - at);
	}
	return ret;
}

uint32_t camera_frame_age_us(void) {
	return stats.age_us;
}

unsigned camera_frame_zoom(void) {
	return frame_zoom;
}

void camera_video_stats(struct camera_video_stats *out) {
	enter();
	*out = stats;
	hal_mutex_unlock(&lock);
}

static bool screen_fits(unsigned width, unsigned height) {
	return width && height && width <= CAMERA_WIDTH && height <= CAMERA_WIDTH;
}

int camera_view(uint16_t *rgb, unsigned width, unsigned height) {
	if (!rgb || !screen_fits(width, height))
		return -EINVAL;
	enter();
	struct camera_screen screen = {rgb, width, height};
	int ret = users ? preview_frame(0, 0, NULL, NULL, &screen) : -EINVAL;
	hal_mutex_unlock(&lock);
	return ret;
}

static int set_aim(const struct field *f, unsigned zoom) {
	enter();
	int ret = users ? 0 : -EINVAL;
	if (!ret)
		aim_at(f, zoom);
	hal_mutex_unlock(&lock);
	return ret;
}

int camera_aim(unsigned size, unsigned zoom) {
	if (size >= CAMERA_SIZES || zoom >= CAMERA_ZOOMS)
		return -EINVAL;
	struct field f = still_field(size);
	return set_aim(&f, zoom);
}

static bool video_fits(unsigned width, unsigned height) {
	return width && height && width <= CAMERA_WIDTH && height <= CAMERA_HEIGHT && width % 2 == 0 &&
	       height % 2 == 0;
}

int camera_aim_video(unsigned width, unsigned height, unsigned zoom) {
	if (!video_fits(width, height) || zoom >= CAMERA_ZOOMS)
		return -EINVAL;
	struct field f = video_field(width, height);
	return set_aim(&f, zoom);
}

int camera_video_frame(unsigned width, unsigned height, camera_picture_fn fn, void *ctx,
        const struct camera_screen *screen) {
	if (!fn || !video_fits(width, height) ||
	        (screen && screen->rgb && !screen_fits(screen->width, screen->height)))
		return -EINVAL;
	enter();
	int ret = -EINVAL;
	if (users) {
		struct field f = video_field(width, height);
		aim_at(&f, zoom_step);
		ret = preview_frame(width, height, fn, ctx, screen);
	}
	hal_mutex_unlock(&lock);
	return ret;
}

int camera_exposure(int level) {
	enter();
	int ret = -EINVAL;
	if (users && !bridge()) {
		ret = siecamera_exposure(camera, level);
#if FW89_IMAGE_HAS_W2182
	} else if (users) {
		ret = display_bus_acquire();
		if (!ret) {
			ret = hal_camera_bridge_exposure(camera, level);
			display_bus_release();
		}
#endif
	}
	hal_mutex_unlock(&lock);
	return ret;
}

/* --- Stills ---------------------------------------------------------------------------------- */

bool camera_has_flash(void) {
	return display_torch_available();
}

/* The light on for a picture, the exposure settled on it. False when it stays as it was. */
static bool light_up(enum camera_flash flash) {
	bool fire = flash == CAMERA_FLASH_ON || (flash == CAMERA_FLASH_AUTO && seen_luma < DARK_LUMA);
	if (!fire || !display_torch_available() || display_torch_on())
		return false;
	int ret = display_torch_set(true);
	if (ret) {
		hal_log(HAL_LOG_WARN, "camera: no flash %d", ret);
		return false;
	}
	uint64_t start = hal_time_us(), ended;
	struct siecamera_geometry g;
	geometry(&aim.mode, &g);
	ret = preview_buffers();
	while (!ret && hal_time_us() - start < FLASH_SETTLE_US) {
		uint8_t *frame = NULL;
		ret = preview_capture(&g, false, &frame, &ended);
	}
	return true;
}

static void light_out(void) {
	int ret = display_torch_set(false);
	/* Busy while the panel takes a picture. */
	for (unsigned i = 0; ret && i < 20; i++) {
		hal_msleep(10);
		ret = display_torch_set(false);
	}
	hal_log(ret ? HAL_LOG_ERR : HAL_LOG_INFO, "camera: flash used, off %d", ret);
}

bool camera_lends_pictures(void) {
	return true;
}

int camera_picture(
        unsigned size, unsigned zoom, enum camera_flash flash, camera_picture_fn fn, void *ctx) {
	if (size >= CAMERA_SIZES || zoom >= CAMERA_ZOOMS || !fn)
		return -EINVAL;
	const struct camera_size *s = &camera_sizes[size];
	enter();
	int ret = -EINVAL;
	if (users) {
		struct field whole = still_field(size), f = zoomed(&whole, zoom);
		/* Zoomed: the CIF scales down to its own size (320x240) or gives the part unscaled. */
		bool scale = zoom && (s->mode != 2 || bridge());
		struct siecamera_mode mode = siecamera_modes[scale && s->mode == 2 ? 1 : s->mode];
		if (zoom && !bridge())
			mode = scale ? mode_for(&f, 0, 0) : mode_for(&f, s->width, s->height);
		struct siecamera_geometry g;
		geometry(&mode, &g);
		uint8_t *frame = NULL;
		bool lit = light_up(flash);
		uint64_t start = hal_time_us();
		ret = still_timing();
		if (ret >= 0)
			ret = capture(&g, &frame, ret);
		uint64_t captured = hal_time_us();
		if (lit)
			light_out();
		if (!ret) {
			struct reader r = {{{frame, g.width, g.height, camera->sensor->cr_first}, s->half, s->x,
			                           s->y, s->width, s->height},
			        NULL};
			struct zoomer z = {area_in(&f, &g, frame, s->width, s->height), NULL};
			if (scale) {
				ret = zoomer_init(&z);
			} else {
				r.work = malloc(SIECAMERA_IMAGE_WORK(g.width));
				ret = r.work ? 0 : -ENOMEM;
			}
			if (!ret)
				ret = scale ? fn(ctx, s->width, s->height, zoom_pair, &z)
				            : fn(ctx, s->width, s->height, read_pair, &r);
			free(r.work);
			free(z.work);
			hal_log(HAL_LOG_INFO, "camera: picture %ux%u: capture %lu ms, use %lu ms (%d)",
			        s->width, s->height, (unsigned long)((captured - start) / 1000),
			        (unsigned long)((hal_time_us() - captured) / 1000), ret);
		}
		release(frame);
	}
	hal_mutex_unlock(&lock);
	return ret;
}

#if FW89_IMAGE_HAS_W2182
/* For whoever reads the log: the last data refused, as the bridge gave them. */
static void keep_refused(const uint8_t *data, size_t n) {
	if (!platform_log_enabled() || platform_log_dir())
		return;
	int fd = open(PLATFORM_LOG_DIR "/camera-jpeg.bin", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	ssize_t done = 1;
	for (size_t at = 0; at < n && done > 0; at += (size_t)done)
		done = write(fd, data + at, n - at);
	close(fd);
	hal_log(HAL_LOG_INFO, "camera: refused JPEG kept in the logs%s", done > 0 ? "" : ", not whole");
}
#endif

int camera_jpeg(unsigned size, unsigned zoom, enum camera_flash flash,
        const uint8_t reciprocals[128], camera_jpeg_fn fn, void *ctx) {
#if FW89_IMAGE_HAS_W2182
	/* A photo costs seconds more when the encoder fails: after two in a row it is left alone until
	 * the next start. */
	static unsigned failures;
	/* The bridge encodes whole sensor frames only. */
	if (!bridge() || size || zoom || failures >= 2)
		return -ENOTSUP;
	const struct camera_size *s = &camera_sizes[size];
	enter();
	int ret = -EINVAL;
	if (users) {
		struct siecamera_geometry g;
		geometry(&siecamera_modes[s->mode], &g);
		uint8_t *data = NULL;
		size_t n = 0;
		bool lit = light_up(flash);
		uint64_t start = hal_time_us();
		ret = bridge_bus();
		if (!ret) {
			ret = hal_camera_bridge_jpeg(camera, &g, reciprocals, &data, &n, &aborted);
			display_bus_release();
		}
		uint64_t captured = hal_time_us();
		if (lit)
			light_out();
		if (ret == -EBADMSG) {
			keep_refused(data, n);
			hal_dma_free(data);
			ret = -ENOTSUP;
		}
		if (ret == -ENOTSUP)
			failures++;
		if (!ret) {
			failures = 0;
			ret = fn(ctx, s->width, s->height, data, n);
			hal_dma_free(data);
			hal_log(HAL_LOG_INFO, "camera: picture %ux%u: capture %lu ms, use %lu ms (%d)",
			        s->width, s->height, (unsigned long)((captured - start) / 1000),
			        (unsigned long)((hal_time_us() - captured) / 1000), ret);
		}
	}
	hal_mutex_unlock(&lock);
	return ret;
#else
	(void)size;
	(void)zoom;
	(void)flash;
	(void)reciprocals;
	(void)fn;
	(void)ctx;
	return -ENOTSUP;
#endif
}

int camera_jpeg_file(unsigned size, unsigned zoom, unsigned quality, camera_file_fn fn, void *ctx) {
	(void)size;
	(void)zoom;
	(void)quality;
	(void)fn;
	(void)ctx;
	return -ENOTSUP;
}

int camera_dump(unsigned size, camera_write_fn write, void *ctx) {
#if FW89_IMAGE_HAS_W2182
	if (fw89_board()->w2182)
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
		geometry(&siecamera_modes[mode], &g);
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
