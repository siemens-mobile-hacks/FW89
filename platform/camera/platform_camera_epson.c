/* SPDX-License-Identifier: MIT */
/* The camera session of the SGOLD phones (platform/camera.h, doc/camera.md): the sensor hangs on the
 * display bridge, which makes the viewfinder's pictures smaller and the stills' JPEG files. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <siecamera_epson.h>
#include <board.h>
#include <platform/camera.h>
#include <platform/cpu.h>
#include <hal/camera.h>
#include <hal/os.h>

#define TICK_US       4615u
#define VIEW_PIXELS   (SIECAMERA_EPSON_VIEW_BYTES / 2)
#define STILL_NARROW  0x14000u /* the S1D13716's limit for a file */
#define STILL_WIDE    (640u * 1024u)
#define STILL_LEAST   (128u * 1024u)

/* A part of the sensor's picture at a reduction, and what the caller gets of it. */
struct cut {
	struct siecamera_epson_window window;
	unsigned width, height; /* the reduced picture's */
};

static hal_mutex_t lock;
static bool lock_ready;
static unsigned users;
static volatile bool aborted;
static struct siecamera_epson *camera;
static uint16_t *view_picture;
static struct cut viewed;
static struct {
	unsigned width, height; /* the shape of what is aimed at */
	unsigned zoom;
} aim;
static uint32_t looked_us;
static bool looked, mode_set;
static struct camera_video_stats stats;
static uint64_t frame_at;

static void enter(void) {
	hal_irqstate_t irq = hal_irq_save();
	if (!lock_ready) {
		hal_mutex_init(&lock);
		lock_ready = true;
	}
	hal_irq_restore(irq);
	hal_mutex_lock(&lock);
}

/* --- What the phone has ------------------------------------------------------------------------ */

/* The sensor's, or before it was found the size of those the phone's stock knows. */
static bool sensor_size(unsigned *width, unsigned *height) {
	return hal_sgold_camera_size(width, height);
}

static bool small_sensor(void) {
	unsigned w = 0, h = 0;

	return sensor_size(&w, &h) && w < 640;
}

int camera_still_size(unsigned size, unsigned *width, unsigned *height) {
	static const uint16_t big[][2] = {{0, 0}, {640, 480}, {320, 240}, {180, 240}},
	                      vga[][2] = {{640, 480}, {320, 240}, {160, 120}, {180, 240}},
	                      cif[][2] = {{352, 288}, {176, 144}, {216, 288}};
	unsigned w, h;

	if (!width || !height)
		return -EINVAL;
	if (!sensor_size(&w, &h))
		return -ENODEV;
	const uint16_t(*sizes)[2] = w > 640 ? big : w == 640 ? vga : cif;
	if (size >= (w < 640 ? 3u : 4u))
		return -EINVAL;
	*width = sizes[size][0] ? sizes[size][0] : w;
	*height = sizes[size][1] ? sizes[size][1] : h;
	return 0;
}

int camera_video_size(unsigned size, unsigned *width, unsigned *height) {
	static const uint16_t sizes[][2] = {{176, 144}, {128, 96}};

	if (size >= sizeof(sizes) / sizeof(sizes[0]) || !width || !height)
		return -EINVAL;
	*width = sizes[size][0];
	*height = sizes[size][1];
	return 0;
}

/* The stock's steps: the picture is made of 5 to 1 fifths of the sensor's sides, of a 352x288
 * sensor's thirds (A128E774). */
static unsigned zoom_steps(void) {
	return small_sensor() ? 3 : 5;
}

int camera_zoom(unsigned step) {
	unsigned all = zoom_steps();

	return step >= all ? -EINVAL : (int)((10 * all + (all - step) / 2) / (all - step));
}

bool camera_has_flash(void) {
	return false;
}

/* --- Cutting ----------------------------------------------------------------------------------- */

/* The middle of field_w x field_h at the zoom step in the shape of width x height, made smaller by
 * the largest whole number that leaves that many pixels (a 32nd fewer will do, as the stock's 128
 * columns on a screen of 132). exact: cut to that size where at most an eighth is lost. */
static struct cut cut_for(unsigned field_w, unsigned field_h, unsigned zoom, unsigned width,
        unsigned height, unsigned most, bool exact) {
	unsigned all = zoom_steps(), w = field_w * (all - zoom) / all, h = field_h * (all - zoom) / all;
	unsigned n = 1;

	if (w * height > h * width)
		w = h * width / height;
	else
		h = w * height / width;
	while (w / (n + 1) * 33 >= width * 32 && h / (n + 1) * 33 >= height * 32)
		n++;
	while (most && (w / n) * (h / n) > most)
		n++;
	unsigned out_w = w / n, out_h = h / n;
	if (exact && out_w >= width && out_h >= height && width * 8 >= out_w * 7 &&
	        height * 8 >= out_h * 7) {
		out_w = width;
		out_h = height;
	}
	out_w &= ~1u;
	out_h &= ~1u;
	return (struct cut){{(uint16_t)((field_w - out_w * n) / 2 & ~1u),
	                            (uint16_t)((field_h - out_h * n) / 2 & ~1u), (uint16_t)(out_w * n),
	                            (uint16_t)(out_h * n), (uint8_t)n},
	        out_w, out_h};
}

/* --- Session ------------------------------------------------------------------------------------ */

static void view_drop(void) {
	viewed.width = 0;
}

static int session_up(void) {
	camera = hal_sgold_camera();
	if (!camera)
		return -ENODEV;
	if (!view_picture)
		view_picture = hal_dma_alloc(SIECAMERA_EPSON_VIEW_BYTES);
	if (!view_picture)
		return -ENOMEM;
	aborted = false;
	cpu_request(CPU_CLIENT_CAMERA, CPU_LEVEL_104M);
	int ret = hal_sgold_camera_open(&aborted);
	if (!ret) {
		view_drop();
		mode_set = false;
		aim.zoom = 0;
		camera_still_size(0, &aim.width, &aim.height);
	} else {
		cpu_request(CPU_CLIENT_CAMERA, CPU_LEVEL_6M5);
	}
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
	int ret = users ? 0 : -EINVAL;
	if (users && !--users) {
		hal_sgold_camera_close();
		hal_dma_free(view_picture);
		view_picture = NULL;
		cpu_request(CPU_CLIENT_CAMERA, CPU_LEVEL_6M5);
	}
	hal_mutex_unlock(&lock);
	return ret;
}

void camera_abort(void) {
	aborted = true;
}

static int failed(int ret) {
	return aborted ? -ECANCELED : ret;
}

/* The view of a cut, in the mode the stock starts it in: the S1D13732's phones always the normal
 * one, which their light's look changes later (A0A8BF90 step 5, S66 A12E60AC). */
static int view_start(const struct cut *cut, bool video) {
	enum siecamera_sensor_mode mode = video                     ? SIECAMERA_MODE_VIDEO
	                                  : fw89_board()->bridge_wide ? SIECAMERA_MODE_PREVIEW
	                                                            : camera->preview;

	view_drop();
	siecamera_epson_view_stop(camera);
	bool set = mode_set && !video;
	mode_set = false;
	if (!set && siecamera_epson_mode(camera, mode)) {
		hal_log(HAL_LOG_WARN, "camera: mode %d failed", (int)mode);
		return -EIO;
	}
	if (siecamera_epson_view(camera, &cut->window, SIECAMERA_RGB565)) {
		hal_log(HAL_LOG_WARN, "camera: the view doesn't start");
		return -EIO;
	}
	viewed = *cut;
	looked = false;
	looked_us = (uint32_t)hal_time_us();
	return 0;
}

static bool view_runs(const struct cut *cut, bool video) {
	return camera->viewing && viewed.width &&
	       !memcmp(&viewed.window, &cut->window, sizeof(cut->window)) &&
	       (video ? camera->mode == SIECAMERA_MODE_VIDEO
	              : camera->mode <= SIECAMERA_MODE_PREVIEW_DARK);
}

/* The stock's tick that looks at the light while the viewfinder runs. */
static void look_at_light(void) {
	uint32_t now = (uint32_t)hal_time_us();
	uint32_t ticks = looked ? SIECAMERA_LIGHT_TICKS(camera) : SIECAMERA_LIGHT_FIRST(camera);

	if (camera->mode > SIECAMERA_MODE_PREVIEW_DARK || now - looked_us < ticks * TICK_US)
		return;
	looked = true;
	looked_us = now;
	int changed = siecamera_epson_light(camera);
	mode_set = changed > 0 && !camera->viewing;
	if (changed)
		hal_log(HAL_LOG_INFO, "camera: light %u, mode %d (%d)", camera->light, (int)camera->mode,
		        changed);
}

static unsigned clamp8(int value) {
	return value < 0 ? 0 : value > 255 ? 255 : (unsigned)value;
}

/* S1D13732 YUYV bypass delivers 0xYYUU, 0xYYVV on the 16-bit DIF.
 * Full-range BT.601, two luma samples sharing Cb and Cr. */
static void yuyv_to_rgb(uint16_t *p, unsigned pixels) {
	for (unsigned i = 0; i < pixels; i += 2) {
		int u = (p[i] & 255) - 128, v = (p[i + 1] & 255) - 128;
		int r = (359 * v) >> 8, g = (-88 * u - 183 * v) >> 8, b = (454 * u) >> 8;
		for (unsigned k = i; k < i + 2; k++) {
			int y = p[k] >> 8;
			p[k] = (uint16_t)((clamp8(y + r) >> 3) << 11 | (clamp8(y + g) >> 2) << 5 |
			        (clamp8(y + b) >> 3));
		}
	}
}

/* The next picture of the aim in view_picture, words in the CPU's order. */
static int view_next(const struct cut *cut, bool video) {
	uint64_t start = hal_time_us();
	int ret;

	if (!hal_sgold_camera_begin())
		return -EIO;
	ret = view_runs(cut, video) ? 0 : view_start(cut, video);
	bool raw = hal_sgold_camera_raw_view();
	unsigned bytes = cut->width * cut->height * 2;
	if (!ret && raw) {
		if (!hal_sgold_camera_yuyv(&cut->window, view_picture, bytes) &&
		        (aborted || view_start(cut, video) ||
		                !hal_sgold_camera_yuyv(&cut->window, view_picture, bytes)))
			ret = -EIO;
	} else if (!ret && (!hal_sgold_camera_prepare_frame() ||
	                           siecamera_epson_picture(camera, view_picture, bytes))) {
		ret = -EIO;
	}
	frame_at = hal_time_us();
	/* On a polled OV9640, switching to the dark script can leave the
	 * very next single frame unwritten. Keep the sensor in preview. */
	if (!ret && !video && !raw)
		look_at_light();
	hal_sgold_camera_end();
	if (ret) {
		view_drop();
		return failed(ret);
	}
	if (raw)
		yuyv_to_rgb(view_picture, cut->width * cut->height);
	else if (!fw89_board()->bridge_wide)
		for (unsigned i = 0; i < cut->width * cut->height; i++)
			view_picture[i] = (uint16_t)(view_picture[i] << 8 | view_picture[i] >> 8);
	uint32_t period = hal_sgold_camera_frame_us();
	stats = (struct camera_video_stats){.capture_us = (uint32_t)(hal_time_us() - start),
	        .sensor_us = period};
	return 0;
}

static void show(const struct cut *cut, uint16_t *rgb, unsigned width, unsigned height) {
	uint16_t column[CAMERA_WIDTH];

	for (unsigned x = 0; x < width; x++)
		column[x] = (uint16_t)((2 * x + 1) * cut->width / (2 * width));
	for (unsigned y = 0; y < height; y++) {
		const uint16_t *row =
		        view_picture + (2 * y + 1) * cut->height / (2 * height) * cut->width;
		for (unsigned x = 0; x < width; x++)
			*rgb++ = row[column[x]];
	}
}

/* The part of the sensor's view that a picture of the aim's shape has, with at least that many
 * pixels. */
static struct cut view_cut(unsigned width, unsigned height, bool video) {
	unsigned field_w = small_sensor() ? 352 : 640, field_h = small_sensor() ? 288 : 480;

	return cut_for(field_w, field_h, aim.zoom, width, height, VIEW_PIXELS, video);
}

static bool screen_fits(unsigned width, unsigned height) {
	return width && height && width <= CAMERA_WIDTH && height <= CAMERA_WIDTH;
}

static bool video_fits(unsigned width, unsigned height) {
	unsigned w, h;

	for (unsigned i = 0; !camera_video_size(i, &w, &h); i++)
		if (w == width && h == height)
			return true;
	return false;
}

int camera_view(uint16_t *rgb, unsigned width, unsigned height) {
	if (!rgb || !screen_fits(width, height))
		return -EINVAL;
	enter();
	int ret = -EINVAL;
	if (users) {
		bool video = video_fits(aim.width, aim.height);
		struct cut cut = video ? view_cut(aim.width, aim.height, true) : view_cut(width, height, false);
		ret = view_next(&cut, false);
		if (!ret)
			show(&cut, rgb, width, height);
	}
	hal_mutex_unlock(&lock);
	return ret;
}

static int set_aim(unsigned width, unsigned height, unsigned zoom) {
	enter();
	int ret = users && zoom < zoom_steps() ? 0 : -EINVAL;
	if (!ret) {
		aim.width = width;
		aim.height = height;
		aim.zoom = zoom;
	}
	hal_mutex_unlock(&lock);
	return ret;
}

int camera_aim(unsigned size, unsigned zoom) {
	unsigned w, h;
	int ret = camera_still_size(size, &w, &h);

	return ret ? ret : set_aim(w, h, zoom);
}

int camera_aim_video(unsigned width, unsigned height, unsigned zoom) {
	return video_fits(width, height) ? set_aim(width, height, zoom) : -EINVAL;
}

int camera_exposure(int level) {
	if (level < -3 || level > 3)
		return -EINVAL;
	enter();
	int ret = -EINVAL;
	if (users) {
		ret = -EIO;
		if (hal_sgold_camera_begin()) {
			ret = siecamera_epson_set(camera, SIECAMERA_BRIGHT, (unsigned)(level + 3)) ? -EIO : 0;
			hal_sgold_camera_end();
		}
	}
	hal_mutex_unlock(&lock);
	return ret;
}

/* --- Video --------------------------------------------------------------------------------------- */

struct rows {
	const struct cut *cut;
	unsigned width, height;
	uint16_t column[CAMERA_WIDTH];
	uint64_t us;
};

/* Full-range BT.601, in 1/256. */
static inline int red(uint16_t p) {
	return (p >> 11) << 3 | p >> 13;
}
static inline int green(uint16_t p) {
	return (p >> 5 & 63) << 2 | (p >> 9 & 3);
}
static inline int blue(uint16_t p) {
	return (p & 31) << 3 | (p >> 2 & 7);
}

static void luma_row(const struct rows *s, unsigned y, uint8_t *out, int *r, int *g, int *b) {
	const uint16_t *row =
	        view_picture + (2 * y + 1) * s->cut->height / (2 * s->height) * s->cut->width;

	for (unsigned x = 0; x < s->width; x++) {
		uint16_t p = row[s->column[x]];
		int pr = red(p), pg = green(p), pb = blue(p);
		out[x] = (uint8_t)((77 * pr + 150 * pg + 29 * pb) >> 8);
		r[x / 2] += pr;
		g[x / 2] += pg;
		b[x / 2] += pb;
	}
}

static uint8_t chroma(int v) {
	v = (v + 512) / 1024 + 128;
	return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static void lend_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	struct rows *s = ctx;
	int r[CAMERA_WIDTH / 2] = {0}, g[CAMERA_WIDTH / 2] = {0}, b[CAMERA_WIDTH / 2] = {0};
	uint64_t start = hal_time_us();

	luma_row(s, 2 * p, y0, r, g, b);
	luma_row(s, 2 * p + 1, y1, r, g, b);
	for (unsigned x = 0; x < s->width / 2; x++) {
		cb[x] = chroma(-43 * r[x] - 85 * g[x] + 128 * b[x]);
		cr[x] = chroma(128 * r[x] - 107 * g[x] - 21 * b[x]);
	}
	s->us += hal_time_us() - start;
}

int camera_video_frame(unsigned width, unsigned height, camera_picture_fn fn, void *ctx,
        const struct camera_screen *screen) {
	if (!fn || !video_fits(width, height) ||
	        (screen && screen->rgb && !screen_fits(screen->width, screen->height)))
		return -EINVAL;
	enter();
	int ret = -EINVAL;
	if (users) {
		struct cut cut = view_cut(width, height, true);
		aim.width = width;
		aim.height = height;
		ret = view_next(&cut, true);
		if (!ret) {
			struct rows rows = {.cut = &cut, .width = width, .height = height};
			for (unsigned x = 0; x < width; x++)
				rows.column[x] = (uint16_t)((2 * x + 1) * cut.width / (2 * width));
			/* The picture came right after its last row; its middle is half a period older. */
			stats.age_us = (uint32_t)(hal_time_us() - frame_at) + stats.sensor_us / 2;
			ret = fn(ctx, width, height, lend_pair, &rows);
			stats.convert_us = (uint32_t)rows.us;
		}
		if (!ret && screen && screen->rgb) {
			uint64_t at = hal_time_us();
			show(&cut, screen->rgb, screen->width, screen->height);
			stats.preview_us = (uint32_t)(hal_time_us() - at);
		}
	}
	hal_mutex_unlock(&lock);
	return ret;
}

void camera_video_stats(struct camera_video_stats *out) {
	enter();
	*out = stats;
	hal_mutex_unlock(&lock);
}

uint32_t camera_frame_age_us(void) {
	return stats.age_us;
}

unsigned camera_frame_zoom(void) {
	return aim.zoom;
}

/* --- Stills -------------------------------------------------------------------------------------- */

/* The sensor in its still mode (S1D13732 only: the other stocks take the view's picture), the chip's
 * file, and the view's mode again. */
static enum siecamera_epson_still take(const struct cut *cut, enum siecamera_epson_quality quality,
        uint8_t *data, uint32_t size, uint32_t *length) {
	enum siecamera_epson_still ret = SIECAMERA_STILL_BUS;
	int mode = siecamera_epson_still_mode(camera);

	view_drop();
	if (mode < 0)
		return siecamera_epson_still(camera, &cut->window, quality, data, size, length);
	siecamera_epson_view_stop(camera);
	if (!siecamera_epson_mode(camera, (enum siecamera_sensor_mode)mode) &&
	        hal_sgold_camera_still_edge(true)) {
		ret = siecamera_epson_still(camera, &cut->window, quality, data, size, length);
		hal_sgold_camera_still_edge(false);
		if (ret == SIECAMERA_STILL_TIMEOUT && !aborted && fw89_board()->bridge_wide) {
			/* A missed end event leaves length zero. Only accept an entire
			 * JPEG in this shot's FIFO data, allowing the final padded words. */
			uint32_t n = hal_sgold_camera_fifo_bytes();
			hal_log(HAL_LOG_WARN, "camera: encoder timeout after %lu FIFO bytes", (unsigned long)n);
			if (n <= size && n > 4 && data[0] == 0xff && data[1] == 0xd8) {
				for (uint32_t i = n; i > 4 && n - i < 16; i--)
					if (data[i - 2] == 0xff && data[i - 1] == 0xd9) {
						*length = i;
						ret = SIECAMERA_STILL_OK;
						break;
					}
			}
		}
	}
	siecamera_epson_mode(camera, SIECAMERA_MODE_PREVIEW);
	return ret;
}

static uint8_t *still_buffer(uint32_t *size) {
	uint8_t *data = NULL;

	for (*size = fw89_board()->bridge_wide ? STILL_WIDE : STILL_NARROW; *size; *size /= 2) {
		data = hal_dma_alloc(*size);
		if (data || !fw89_board()->bridge_wide || *size / 2 < STILL_LEAST)
			break;
	}
	return data;
}

int camera_jpeg_file(
        unsigned size, unsigned zoom, unsigned quality, camera_file_fn fn, void *ctx) {
	static const char *const why[] = {"", "no frame", "the encoder never ended", "too large", "bus"};
	unsigned w, h, field_w = 0, field_h = 0;
	uint32_t room, length = 0;

	if (!fn || zoom >= zoom_steps())
		return -EINVAL;
	int ret = camera_still_size(size, &w, &h);
	if (ret)
		return ret;
	enter();
	if (!users) {
		hal_mutex_unlock(&lock);
		return -EINVAL;
	}
	/* With no frame edge the S66 JPEG engine stalls at its header, and
	 * even the next raw exposure can be noise after switching back. */
	if (hal_sgold_camera_raw_view()) {
		hal_mutex_unlock(&lock);
		return -ENOTSUP;
	}
	uint8_t *data = still_buffer(&room);
	if (!data) {
		hal_mutex_unlock(&lock);
		return -ENOMEM;
	}
	sensor_size(&field_w, &field_h);
	struct cut cut = cut_for(field_w, field_h, zoom, w, h, 0, true);
	unsigned level = quality >= 85 ? SIECAMERA_FINE : quality >= 70 ? SIECAMERA_NORMAL : SIECAMERA_COARSE;
	enum siecamera_epson_still got = SIECAMERA_STILL_BUS;
	uint64_t start = hal_time_us();
	if (hal_sgold_camera_begin()) {
		do
			got = take(&cut, (enum siecamera_epson_quality)level, data, room, &length);
		while (got == SIECAMERA_STILL_TOO_LARGE && !aborted && ++level <= SIECAMERA_COARSE);
		hal_sgold_camera_end();
	}
	uint64_t captured = hal_time_us();
	/* The end that is logged is the buffer's when the file is larger than that. */
	uint32_t end = length < room ? length : room;
	if (got == SIECAMERA_STILL_OK)
		ret = fn(ctx, data, length);
	else if (got == SIECAMERA_STILL_TIMEOUT && !aborted && hal_sgold_camera_raw_view())
		ret = -ENOTSUP; /* Lost the frame line during the shot. */
	else
		ret = failed(got == SIECAMERA_STILL_TIMEOUT ? -ETIMEDOUT : -EIO);
	hal_log(ret ? HAL_LOG_WARN : HAL_LOG_INFO,
	        "camera: still %ux%u of %ux%u at %u,%u/%u, quality %u: %lu bytes, %02x%02x..%02x%02x, "
	        "%lu ms, use %lu ms (%d%s%s)",
	        cut.width, cut.height, cut.window.width, cut.window.height, cut.window.left,
	        cut.window.top, cut.window.reduce, level, (unsigned long)length, data[0], data[1],
	        end > 1 ? data[end - 2] : 0, end > 1 ? data[end - 1] : 0,
	        (unsigned long)((captured - start) / 1000),
	        (unsigned long)((hal_time_us() - captured) / 1000), ret, *why[got] ? ", " : "", why[got]);
	hal_dma_free(data);
	hal_mutex_unlock(&lock);
	return ret;
}

bool camera_lends_pictures(void) {
	return false;
}

struct raw_still {
	const uint16_t *words;
	unsigned width;
};

static void raw_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	const struct raw_still *s = ctx;
	const uint16_t *a = s->words + 2 * p * s->width, *b = a + s->width;
	for (unsigned x = 0; x < s->width; x++) {
		y0[x] = a[x] >> 8;
		y1[x] = b[x] >> 8;
		uint8_t *chroma_row = x & 1 ? cr : cb;
		chroma_row[x / 2] = (uint8_t)(((a[x] & 255) + (b[x] & 255) + 1) / 2);
	}
}

/* Unwritten bridge RAM can pass both end markers. Check for uncorrelated
 * noise in BOTH luma and chroma before committing a still. Independent
 * random bytes differ by 85 on average, even between consecutive rows. */
static bool raw_exposure(const struct cut *cut, uint16_t *pixels) {
	unsigned w = cut->width, n = w * cut->height;
	if (!hal_sgold_camera_yuyv(&cut->window, pixels, n * 2))
		return false;
	unsigned y = 0, c = 0;
	for (unsigned i = w; i < n; i++) {
		int a = pixels[i], b = pixels[i - w];
		y += abs((a >> 8) - (b >> 8));
		c += abs((a & 255) - (b & 255));
	}
	/* Even after JPEG chroma subsampling the noisy S66 shot measured
	 * 85/17. Preserve sharp monochrome detail and smooth colour fields. */
	if (y < 60 * (n - w) || c < 12 * (n - w))
		return true;
	hal_log(HAL_LOG_WARN, "camera: noisy %ux%u YUYV, row differences %u/%u",
	        w, cut->height, y / (n - w), c / (n - w));
	return false;
}

/* Stay in preview mode. Each shot programs its own window and the next
 * viewfinder exposure restores the view's window. */
int camera_picture(
        unsigned size, unsigned zoom, enum camera_flash flash, camera_picture_fn fn, void *ctx) {
	(void)flash;
	unsigned w, h;
	if (!fn || zoom >= zoom_steps() || camera_still_size(size, &w, &h))
		return -EINVAL;
	enter();
	int ret = -ENOTSUP;
	if (users && !aborted && hal_sgold_camera_raw_view()) {
		struct cut cut = cut_for(640, 480, zoom, w, h, 320 * 240, true);
		unsigned bytes = cut.width * cut.height * 2;
		uint16_t *pixels = hal_dma_alloc(bytes);
		ret = pixels ? -EIO : -ENOMEM;
		if (pixels && hal_sgold_camera_begin()) {
			struct cut small = cut_for(640, 480, zoom, w, h, 128 * 96, true);
			bool live = camera->viewing && viewed.width && camera->mode == SIECAMERA_MODE_PREVIEW;
			bool ok = (live || !view_start(&small, false)) && raw_exposure(&cut, pixels);
			if (!ok && !aborted) {
				cut = small;
				ok = !view_start(&cut, false) && raw_exposure(&cut, pixels);
			}
			if (!ok)
				view_drop();
			hal_sgold_camera_end();
			if (ok) {
				struct raw_still frame = {pixels, cut.width};
				hal_log(HAL_LOG_INFO, "camera: software JPEG %ux%u", cut.width, cut.height);
				ret = fn(ctx, cut.width, cut.height, raw_pair, &frame);
			}
		}
		if (pixels)
			hal_dma_free(pixels);
	}
	if (aborted && ret)
		ret = -ECANCELED;
	hal_mutex_unlock(&lock);
	return ret;
}

int camera_jpeg(unsigned size, unsigned zoom, enum camera_flash flash,
        const uint8_t reciprocals[128], camera_jpeg_fn fn, void *ctx) {
	(void)size;
	(void)zoom;
	(void)flash;
	(void)reciprocals;
	(void)fn;
	(void)ctx;
	return -ENOTSUP;
}

int camera_dump(unsigned size, camera_write_fn write, void *ctx) {
	(void)size;
	(void)write;
	(void)ctx;
	return -ENOTSUP;
}
