/* SPDX-License-Identifier: MIT */
/*
 * A camera for the Camera app's walk (test/ui/camera.walk): the linker's wrappers replace the SDK's
 * camera calls and the app's files. Its picture depends only on what the app aims at, so the
 * screenshots repeat. "ui camera_model STEP", on the UI thread:
 *
 *   start            the Camera in front
 *   settled          0 once a frame of the present aim is on the screen ("until")
 *   flash 0|1        whether the phone has one, before start
 *   time SECONDS     how long every recording is from now on
 *   result ERRNO     what taking a photo or starting a recording returns from now on, 0 for success
 *   slow 0|1         a photo takes until "slow 0"
 *   aim VIDEO SIZE ZOOM EXPOSURE       the last frame was of these
 *   shot SIZE ZOOM FLASH QUALITY       the last photo was taken with these
 *   later SECONDS    the app's clock for an unused camera goes on by this
 *   closed           the session is over
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/fw89.h>
#include <fw89/system/camera.h>

#include "../../../apps/camera/photo.h"

static const unsigned zooms[] = {10, 11, 13, 16, 20, 27, 40};
static const unsigned sizes[][2] = {{1280, 1024}, {640, 480}, {320, 240}};
static const unsigned video_sizes[][2] = {{176, 144}, {320, 240}};
#define N(a)      (sizeof(a) / sizeof((a)[0]))
#define WALLPAPER N(sizes) /* the last size, each phone's own */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
	bool open, flash, slow, video;
	unsigned size, zoom, frames, drawn, seen, seconds; /* drawn: the frames for the screen */
	int exposure, result;
	unsigned shot_size, shot_zoom, shot_quality;
	enum fw89_camera_flash shot_flash;
} m = {.flash = true};

/* --- The scene: sky, sun, hills and a path, in thousandths of the sensor's field ------------ */

static int clamp(int v) {
	return v < 0 ? 0 : v > 255 ? 255 : v;
}

static uint16_t color(int r, int g, int b, int exposure) {
	int k = 100 + 22 * exposure;
	r = clamp(r * k / 100);
	g = clamp(g * k / 100);
	b = clamp(b * k / 100);
	return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
}

static uint16_t scene(int x, int y, int exposure) {
	int sx = x - 700, sy = y - 260;
	int far = 520 + (x - 400) * (x - 400) / 2600, near = 700 - (x - 250) * (x - 250) / 9000 + x / 9;
	int middle = 480 + (y - 700) / 3, half = 12 + (y - 700) / 4;
	if (y > near) {
		if (x > middle - half && x < middle + half)
			return color(196, 168, 120, exposure);
		return color(58 + (y - near) / 12, 122 - (y - near) / 14, 58, exposure);
	}
	if (y > far)
		return color(92, 124, 138, exposure);
	if (sx * sx + sy * sy < 70 * 70)
		return color(255, 226, 140, exposure);
	return color(96 + y / 5, 152 + y / 7, 214, exposure);
}

/* The sensor is 5:4; a picture of another shape is its largest part, zoomed about the centre. */
static void draw(uint16_t *rgb, unsigned width, unsigned height, unsigned pw, unsigned ph) {
	int fw = 1000, fh = 1000;
	if (pw * 4 > ph * 5)
		fh = (int)(1250 * ph / pw);
	else
		fw = (int)(800 * pw / ph);
	fw = fw * 10 / (int)zooms[m.zoom];
	fh = fh * 10 / (int)zooms[m.zoom];
	for (unsigned y = 0; y < height; y++)
		for (unsigned x = 0; x < width; x++)
			rgb[y * width + x] = scene(500 - fw / 2 + (int)x * fw / (int)width,
			        500 - fh / 2 + (int)y * fh / (int)height, m.exposure);
}

static int size_of(bool video, unsigned index, unsigned *width, unsigned *height) {
	bool large = fw89_theme_size(FW89_SIZE_SCREEN_W) >= 208;
	if (index >= (video ? N(video_sizes) : WALLPAPER + 1))
		return -EINVAL;
	*width = video               ? video_sizes[index][0]
	         : index < WALLPAPER ? sizes[index][0]
	         : large             ? 240
	                             : 132;
	*height = video               ? video_sizes[index][1]
	          : index < WALLPAPER ? sizes[index][1]
	          : large             ? 320
	                              : 176;
	return 0;
}

static int view(uint16_t *rgb, unsigned width, unsigned height) {
	unsigned w, h;
	pthread_mutex_lock(&lock);
	bool open = m.open;
	if (open && rgb && !size_of(m.video, m.size, &w, &h))
		draw(rgb, width, height, w, h);
	m.frames++;
	m.drawn += rgb != NULL;
	pthread_mutex_unlock(&lock);
	return open ? 0 : -EINVAL;
}

static uint64_t later_ms;
uint64_t __real_camera_ms(void);
uint64_t __wrap_camera_ms(void);
uint64_t __wrap_camera_ms(void) {
	return __real_camera_ms() + later_ms;
}

/* --- The SDK's calls ------------------------------------------------------------------------- */

int __wrap_fw89_camera_open(void);
int __wrap_fw89_camera_open(void) {
	pthread_mutex_lock(&lock);
	int ret = m.open ? -EBUSY : 0;
	m.open = true;
	m.exposure = 0;
	pthread_mutex_unlock(&lock);
	return ret;
}

int __wrap_fw89_camera_close(void);
int __wrap_fw89_camera_close(void) {
	pthread_mutex_lock(&lock);
	m.open = false;
	pthread_mutex_unlock(&lock);
	return 0;
}

void __wrap_fw89_camera_abort(void);
void __wrap_fw89_camera_abort(void) {
}

int __wrap_fw89_camera_size(unsigned index, unsigned *width, unsigned *height);
int __wrap_fw89_camera_size(unsigned index, unsigned *width, unsigned *height) {
	return size_of(false, index, width, height);
}

int __wrap_fw89_camera_video_size(unsigned index, unsigned *width, unsigned *height);
int __wrap_fw89_camera_video_size(unsigned index, unsigned *width, unsigned *height) {
	return size_of(true, index, width, height);
}

int __wrap_fw89_camera_zoom(unsigned step);
int __wrap_fw89_camera_zoom(unsigned step) {
	return step < N(zooms) ? (int)zooms[step] : -EINVAL;
}

int __wrap_fw89_camera_aim(bool video, unsigned size, unsigned zoom);
int __wrap_fw89_camera_aim(bool video, unsigned size, unsigned zoom) {
	unsigned w, h;
	if (zoom >= N(zooms) || size_of(video, size, &w, &h))
		return -EINVAL;
	pthread_mutex_lock(&lock);
	m.video = video;
	m.size = size;
	m.zoom = zoom;
	pthread_mutex_unlock(&lock);
	return 0;
}

int __wrap_fw89_camera_exposure(int level);
int __wrap_fw89_camera_exposure(int level) {
	if (level < -FW89_CAMERA_EXPOSURE_MAX || level > FW89_CAMERA_EXPOSURE_MAX)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	m.exposure = level;
	pthread_mutex_unlock(&lock);
	return 0;
}

bool __wrap_fw89_camera_has_flash(void);
bool __wrap_fw89_camera_has_flash(void) {
	return m.flash;
}

int __wrap_fw89_camera_view(uint16_t *rgb, unsigned width, unsigned height);
int __wrap_fw89_camera_view(uint16_t *rgb, unsigned width, unsigned height) {
	return view(rgb, width, height);
}

int __wrap_fw89_camera_shoot(unsigned index, unsigned zoom, enum fw89_camera_flash flash,
        enum fw89_camera_format format, unsigned quality, int fd);
int __wrap_fw89_camera_shoot(unsigned index, unsigned zoom, enum fw89_camera_flash flash,
        enum fw89_camera_format format, unsigned quality, int fd) {
	(void)format;
	if (fd < 0) /* the settings ask for a format */
		return -EBADF;
	pthread_mutex_lock(&lock);
	m.shot_size = index;
	m.shot_zoom = zoom;
	m.shot_flash = flash;
	m.shot_quality = quality;
	while (m.slow) {
		pthread_mutex_unlock(&lock);
		usleep(1000);
		pthread_mutex_lock(&lock);
	}
	int ret = -m.result;
	pthread_mutex_unlock(&lock);
	return ret;
}

int __wrap_fw89_camera_record_start(unsigned size, int fd, unsigned flags);
int __wrap_fw89_camera_record_start(unsigned size, int fd, unsigned flags) {
	(void)size;
	(void)fd;
	(void)flags;
	pthread_mutex_lock(&lock);
	int ret = -m.result;
	pthread_mutex_unlock(&lock);
	return ret;
}

int __wrap_fw89_camera_record_view(uint16_t *rgb, unsigned width, unsigned height);
int __wrap_fw89_camera_record_view(uint16_t *rgb, unsigned width, unsigned height) {
	usleep(1000);
	return view(rgb, width, height);
}

int __wrap_fw89_camera_record_sound(void);
int __wrap_fw89_camera_record_sound(void) {
	return 0;
}

void __wrap_fw89_camera_record_progress(uint32_t *ms, uint64_t *bytes, uint32_t *pictures);
void __wrap_fw89_camera_record_progress(uint32_t *ms, uint64_t *bytes, uint32_t *pictures) {
	pthread_mutex_lock(&lock);
	if (ms)
		*ms = m.seconds * 1000;
	if (bytes)
		*bytes = 100000;
	if (pictures)
		*pictures = m.frames;
	pthread_mutex_unlock(&lock);
}

int __wrap_fw89_camera_record_stop(void);
int __wrap_fw89_camera_record_stop(void) {
	return 0;
}

/* --- The app's files -------------------------------------------------------------------------- */

int __wrap_photo_create(const char *folder, const char *prefix, const char *ext, char *path);
int __wrap_photo_create(const char *folder, const char *prefix, const char *ext, char *path) {
	snprintf(path, PHOTO_PATH_SIZE, "%s/%s_20261206_144107.%s", folder, prefix, ext);
	int fd = open("/dev/null", O_WRONLY);
	return fd < 0 ? -errno : fd;
}

int __wrap_photo_finish(int fd, const char *path, int ret);
int __wrap_photo_finish(int fd, const char *path, int ret) {
	(void)path;
	close(fd);
	return ret;
}

/* A host user may not start a thread with the app's priority. */
int __real_pthread_create(
        pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(
        pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(
        pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
	(void)attr;
	return __real_pthread_create(thread, NULL, fn, arg);
}

/* --- The commands ----------------------------------------------------------------------------- */

static int command(fw89_app *app, int argc, char *argv[]) {
	(void)app;
	const char *step = argc ? argv[0] : "";
	int v[4] = {0};
	for (int i = 1; i < argc && i <= 4; i++)
		v[i - 1] = atoi(argv[i]);
	if (!strcmp(step, "start"))
		return fw89_app_start("camera", NULL);
	int ret = 0;
	pthread_mutex_lock(&lock);
	if (!strcmp(step, "settled")) {
		/* The first frame may be of the aim before; the next one is on the screen once a third
		   has begun, as the app waits for it to be taken. */
		if (!m.seen)
			m.seen = m.drawn + 1;
		ret = m.drawn < m.seen + 3;
		if (!ret)
			m.seen = 0;
	} else if (!strcmp(step, "flash")) {
		m.flash = v[0];
	} else if (!strcmp(step, "time")) {
		m.seconds = (unsigned)v[0];
	} else if (!strcmp(step, "result")) {
		m.result = v[0];
	} else if (!strcmp(step, "slow")) {
		m.slow = v[0];
	} else if (!strcmp(step, "aim")) {
		ret = m.video == !!v[0] && m.size == (unsigned)v[1] && m.zoom == (unsigned)v[2] &&
		                      m.exposure == v[3]
		              ? 0
		              : -1;
		if (ret)
			printf("camera_model: aim %d %u %u %d\n", m.video, m.size, m.zoom, m.exposure);
	} else if (!strcmp(step, "shot")) {
		ret = m.shot_size == (unsigned)v[0] && m.shot_zoom == (unsigned)v[1] &&
		                      (int)m.shot_flash == v[2] && m.shot_quality == (unsigned)v[3]
		              ? 0
		              : -1;
		if (ret)
			printf("camera_model: shot %u %u %d %u\n", m.shot_size, m.shot_zoom, (int)m.shot_flash,
			        m.shot_quality);
	} else if (!strcmp(step, "later")) {
		later_ms += (uint64_t)v[0] * 1000;
	} else if (!strcmp(step, "closed")) {
		ret = m.open;
	} else {
		ret = -1;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

static void blank_build(fw89_screen *s) {
	(void)s;
}

static int create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "main", .build = blank_build};
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

const struct fw89_app_definition fw89_app_camera_model = {
        .id = "camera_model", .name = "camera.name", .create = create, .console_command = command};
