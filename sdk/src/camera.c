/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <stdlib.h>
#include <fw89/device.h>
#include <fw89/settings.h>
#include <fw89/system/camera.h>
#include <platform/camera.h>
#include "recording.h"
#include <platform/fastmem.h>
#ifdef FW89_HAS_CAMERA
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <audiod/aacenc.h>
#include <encode/encode.h>
#include <fw89/audio.h>
#endif

_Static_assert(FW89_CAMERA_VIEW_MAX == CAMERA_WIDTH, "geometry");
_Static_assert((int)FW89_CAMERA_FLASH_OFF == (int)CAMERA_FLASH_OFF &&
                       (int)FW89_CAMERA_FLASH_ON == (int)CAMERA_FLASH_ON &&
                       (int)FW89_CAMERA_FLASH_AUTO == (int)CAMERA_FLASH_AUTO,
        "flash modes");

#ifdef FW89_HAS_CAMERA
static int write_fd(void *ctx, const void *data, size_t n) {
	int fd = *(int *)ctx;
	for (const char *p = data; n;) {
		ssize_t done = write(fd, p, n);
		if (done < 0 && errno == EINTR)
			continue;
		if (done <= 0)
			return done < 0 ? -errno : -EIO;
		p += done;
		n -= (size_t)done;
	}
	return 0;
}

static int pwrite_fd(void *ctx, const void *data, size_t n, uint64_t offset) {
	int fd = *(int *)ctx;
	for (const char *p = data; n;) {
		ssize_t done = pwrite(fd, p, n, (off_t)offset);
		if (done < 0 && errno == EINTR)
			continue;
		if (done <= 0)
			return done < 0 ? -errno : -EIO;
		p += done;
		n -= (size_t)done;
		offset += (uint64_t)done;
	}
	return 0;
}

struct still {
	enum fw89_camera_format format;
	unsigned quality;
	int fd;
	struct enc_exif exif;
	char model[8], software[48];
};

/* The phone, FW89's version and the time of the shot, in the time zone the phone shows
   (D138: Exif). */
static void still_exif(struct still *s) {
	snprintf(s->model, sizeof(s->model), "%s", fw89_device_model());
	snprintf(s->software, sizeof(s->software), "FW89 %s %s", fw89_build_version(),
	        fw89_build_commit());
	int32_t tz = 0;
	bool zone = fw89_system_setting_get(FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES, &tz) == 0;
	time_t t = time(NULL) + (time_t)tz * 60;
	struct tm tm;
	gmtime_r(&t, &tm);
	s->exif = (struct enc_exif){.make = "Siemens", .model = s->model, .software = s->software};
	if (tm.tm_year + 1900 >= 2001) {
		s->exif.year = (uint16_t)(tm.tm_year + 1900);
		s->exif.month = (uint8_t)(tm.tm_mon + 1);
		s->exif.day = (uint8_t)tm.tm_mday;
		s->exif.hour = (uint8_t)tm.tm_hour;
		s->exif.minute = (uint8_t)tm.tm_min;
		s->exif.second = (uint8_t)tm.tm_sec;
		s->exif.has_offset = zone;
		s->exif.offset_min = (int16_t)tz;
	}
}

static int encode_still(
        void *ctx, unsigned width, unsigned height, camera_pair_fn pair, void *pair_ctx) {
	const struct still *s = ctx;
	struct enc_picture im = {width, height, pair, pair_ctx};
	bool bmp = s->format == FW89_CAMERA_BMP;
	void *work = malloc(bmp ? enc_bmp_work(&im) : enc_jpeg_work(&im));
	int fd = s->fd, ret = !work ? -ENOMEM
	                      : bmp ? enc_bmp(&im, write_fd, &fd, work)
	                            : enc_jpeg_exif(&im, s->quality, &s->exif, write_fd, &fd, work);
	free(work);
	return ret;
}

static int tag_still(void *ctx, const uint8_t *data, size_t n) {
	const struct still *s = ctx;
	void *work = malloc(enc_jpeg_wrap_work());
	int fd = s->fd,
	    ret = !work ? -ENOMEM
	                : enc_jpeg_tag(&s->exif, data, n, write_fd, &fd, work);
	free(work);
	return ret;
}

static int wrap_still(
        void *ctx, unsigned width, unsigned height, const uint8_t *data, size_t n) {
	const struct still *s = ctx;
	void *work = malloc(enc_jpeg_wrap_work());
	int fd = s->fd, ret = !work ? -ENOMEM
	                            : enc_jpeg_wrap(width, height, s->quality, &s->exif, data, n,
	                                      write_fd, &fd, work);
	free(work);
	return ret;
}
#endif

int fw89_camera_open(void) {
#ifdef FW89_HAS_CAMERA
	return camera_open();
#else
	return -ENODEV;
#endif
}

int fw89_camera_close(void) {
#ifdef FW89_HAS_CAMERA
	return camera_close();
#else
	return -ENODEV;
#endif
}

int fw89_camera_size(unsigned index, unsigned *width, unsigned *height) {
#ifdef FW89_HAS_CAMERA
	return camera_still_size(index, width, height);
#else
	(void)index;
	(void)width;
	(void)height;
	return -ENOSYS; /* not -ENODEV: that is a phone without a camera */
#endif
}

int fw89_camera_aim(bool video, unsigned size, unsigned zoom) {
#ifdef FW89_HAS_CAMERA
	unsigned w, h;
	if (!video)
		return camera_aim(size, zoom);
	return fw89_camera_video_size(size, &w, &h) ? -EINVAL : camera_aim_video(w, h, zoom);
#else
	(void)video;
	(void)size;
	(void)zoom;
	return -ENODEV;
#endif
}

int fw89_camera_zoom(unsigned step) {
#ifdef FW89_HAS_CAMERA
	return camera_zoom(step);
#else
	return step ? -EINVAL : 10;
#endif
}

int fw89_camera_view(uint16_t *rgb, unsigned width, unsigned height) {
#ifdef FW89_HAS_CAMERA
	return camera_view(rgb, width, height);
#else
	(void)rgb;
	(void)width;
	(void)height;
	return -ENODEV;
#endif
}

int fw89_camera_exposure(int level) {
#ifdef FW89_HAS_CAMERA
	return camera_exposure(level);
#else
	(void)level;
	return -ENODEV;
#endif
}

bool fw89_camera_has_flash(void) {
#ifdef FW89_HAS_CAMERA
	return camera_has_flash();
#else
	return false;
#endif
}

int fw89_camera_shoot(unsigned index, unsigned zoom, enum fw89_camera_flash flash,
        enum fw89_camera_format format, unsigned quality, int fd) {
#ifdef FW89_HAS_CAMERA
	if (format > FW89_CAMERA_BMP || flash > FW89_CAMERA_FLASH_AUTO || quality < 1 || quality > 100)
		return -EINVAL;
	if (format == FW89_CAMERA_BMP && !camera_lends_pictures())
		return -ENOTSUP;
	if (fd < 0)
		return -EBADF;
	struct still s = {.format = format, .quality = quality, .fd = fd};
	if (format == FW89_CAMERA_JPEG) {
		still_exif(&s);
		uint8_t reciprocals[128];
		int ret = camera_jpeg_file(index, zoom, quality, tag_still, &s);
		if (ret != -ENOTSUP)
			return ret;
		enc_jpeg_reciprocals(quality, reciprocals);
		ret = camera_jpeg(index, zoom, (enum camera_flash)flash, reciprocals, wrap_still, &s);
		if (ret != -ENOTSUP)
			return ret;
	}
	return camera_picture(index, zoom, (enum camera_flash)flash, encode_still, &s);
#else
	(void)index;
	(void)zoom;
	(void)flash;
	(void)format;
	(void)quality;
	(void)fd;
	return -ENODEV;
#endif
}

void fw89_camera_abort(void) {
#ifdef FW89_HAS_CAMERA
	camera_abort();
#endif
}

int fw89_camera_dump(unsigned index, int fd) {
#ifdef FW89_HAS_CAMERA
	return camera_dump(index, write_fd, &fd);
#else
	(void)index;
	(void)fd;
	return -ENODEV;
#endif
}

/* --- Video recording (D140) ------------------------------------------------------------------ */

#ifdef FW89_HAS_CAMERA
#define FRAGMENT     (128u * 1024u)
#define SOUND_MS     3000u
#define FRAME_US     (1000000u / FW89_RECORD_FPS)
#define SOUND_RATE   FW89_MICROPHONE_RATE_16K
#define SOUND_BITS   64000u

/* width, height, MPEG-4 qp, Motion JPEG quality */
static const struct video_size {
	uint16_t width, height, qp, quality;
} video_sizes[] = {{176, 144, 8, 80}, {320, 240, 6, 80}, {128, 96, 6, 80}};

/* The phone's size of that number (camera_video_size). */
static const struct video_size *video_size(unsigned index) {
	unsigned w, h;
	if (camera_video_size(index, &w, &h))
		return NULL;
	for (unsigned i = 0; i < sizeof(video_sizes) / sizeof(video_sizes[0]); i++)
		if (video_sizes[i].width == w && video_sizes[i].height == h)
			return &video_sizes[i];
	return NULL;
}

static struct {
	bool on, test, avi, kept; /* kept: a part of it is on the card for certain */
	int fd, error, sound;
	const struct video_size *size;
	unsigned zoom; /* the last picture's */
	void *work;
	void *fast; /* the MPEG-4 encoder's (platform/fastmem.h), NULL: none */
	struct enc_rec *r;
	fw89_microphone *mic;
	struct aacenc *aac;
	uint64_t next_us, last_us, start_us, busy_us;
	uint64_t mic_first_us, mic_last_us, mic_samples; /* after the first block */
	uint32_t fragments, frame;
	/* Where each picture's time went (the "record: per picture" line). */
	uint64_t t_wait, t_capture, t_convert, t_encode, t_write, t_sound, t_preview;
} rec;

static uint64_t mono_us(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static int rec_write(void *ctx, const void *data, size_t n) {
	uint64_t start = mono_us();
	int ret = write_fd(ctx, data, n);
	rec.t_write += mono_us() - start;
	return ret;
}

static int rec_pwrite(void *ctx, const void *data, size_t n, uint64_t offset) {
	uint64_t start = mono_us();
	int ret = pwrite_fd(ctx, data, n, offset);
	rec.t_write += mono_us() - start;
	return ret;
}

static long aac_frame(void *ctx, const int16_t *pcm, uint8_t *out, size_t cap) {
	return aacenc_frame(ctx, pcm, out, cap);
}

/* Up to one ring's worth of sound. The microphone can still fill it as we encode. */
static int drain_sound(void) {
	int16_t pcm[FW89_MICROPHONE_BLOCK_MAX_SAMPLES];
	for (unsigned i = 0; i < SOUND_MS / 20 && rec.mic && !rec.sound; i++) {
		uint64_t t;
		long n = fw89_microphone_read(rec.mic, 0, &t, pcm, FW89_MICROPHONE_BLOCK_MAX_SAMPLES);
		if (n == 0)
			break;
		if (n < 0) {
			rec.sound = (int)n;
			break;
		}
		if (!rec.mic_first_us)
			rec.mic_first_us = t;
		else
			rec.mic_samples += (uint64_t)n;
		rec.mic_last_us = t;
		int ret = enc_rec_sound(rec.r, pcm, (size_t)n, t);
		if (ret)
			return ret;
	}
	return 0;
}

/* After a fragment is written: on the card, so a power cut keeps it. */
static int sync_fragments(void) {
	struct enc_rec_stats st;
	enc_rec_get_stats(rec.r, &st);
	if (st.fragments == rec.fragments)
		return 0;
	rec.fragments = st.fragments;
	uint64_t start = mono_us();
	int ret = fsync(rec.fd) < 0 ? -errno : 0;
	rec.kept |= !ret;
	rec.t_write += mono_us() - start;
	return ret;
}

static int encode_frame(
        void *ctx, unsigned width, unsigned height, camera_pair_fn pair, void *pair_ctx) {
	(void)ctx;
	/* The picture's time is when the sensor gave its middle (the camera writes ahead of the
	   coding). Coded on its own at a zoom step: see enc_rec_cut. */
	uint64_t t = mono_us() - camera_frame_age_us();
	struct enc_picture im = {width, height, pair, pair_ctx};
	rec.last_us = t;
	if (camera_frame_zoom() != rec.zoom)
		enc_rec_cut(rec.r);
	rec.zoom = camera_frame_zoom();
	return enc_rec_picture(rec.r, &im, t);
}

/* The test pattern: a texture panning a pel a frame and a box crossing it. */
static void pattern_pair(unsigned f, unsigned w, unsigned p, uint8_t *y0, uint8_t *y1,
        uint8_t *cb, uint8_t *cr) {
	for (unsigned x = 0; x < w; x++) {
		unsigned u = x + f, box = (f * 4) % w;
		bool in = x >= box && x < box + 32 && p >= 20 && p < 36;
		y0[x] = (uint8_t)(in ? 220 : 60 + (u * 3 + p * 4) % 80 + ((u / 8 ^ p / 4) & 1) * 40);
		y1[x] = (uint8_t)(in ? 220 : y0[x] + 6);
	}
	for (unsigned x = 0; x < w / 2; x++) {
		cb[x] = (uint8_t)(128 + (int)((x + f / 2) % 40) - 20);
		cr[x] = (uint8_t)(128 + (int)(p % 32) - 16);
	}
}

static void test_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	pattern_pair(*(const unsigned *)ctx, rec.size->width, p, y0, y1, cb, cr);
}

static void test_preview_pair(
        void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	pattern_pair(*(const unsigned *)ctx, CAMERA_WIDTH, p, y0, y1, cb, cr);
}

int fw89_camera_video_size(unsigned index, unsigned *width, unsigned *height) {
	return camera_video_size(index, width, height);
}

static void record_free(void) {
	if (rec.mic)
		fw89_microphone_stop(rec.mic);
	aacenc_close(rec.aac);
	free(rec.work);
	fastmem_release(rec.fast);
	recording_release();
	memset(&rec, 0, sizeof(rec));
}

int fw89_camera_record_start(unsigned size, int fd, unsigned flags) {
	if (rec.on)
		return -EBUSY;
	const struct video_size *v = video_size(size);
	if (!v || fd < 0)
		return -EINVAL;
	memset(&rec, 0, sizeof(rec));
	rec.fd = fd;
	rec.size = v;
	rec.test = flags & FW89_RECORD_TEST;
	rec.avi = flags & FW89_RECORD_AVI;
	struct enc_rec_config c = {.format = rec.avi ? ENC_REC_AVI : ENC_REC_MP4,
	        .width = v->width,
	        .height = v->height,
	        .fps = FW89_RECORD_FPS,
	        .qp = v->qp,
	        .quality = v->quality,
	        .key_ms = FW89_RECORD_KEY_MS,
	        .write = rec_write,
	        .pwrite = rec_pwrite,
	        .ctx = &rec.fd};
	size_t work_size = enc_rec_work(&c, FRAGMENT);
	if (!recording_claim())
		return -EBUSY;
	rec.work = malloc(work_size);
	if (!rec.work) {
		recording_release();
		return -ENOMEM;
	}
	/* Sound first, so the first picture finds the sound from before it. */
	rec.sound = fw89_microphone_start(SOUND_RATE, SOUND_MS, &rec.mic);
	if (rec.sound) {
		rec.mic = NULL;
		rec.sound = -ENODEV;
	} else if (!rec.avi && !(rec.aac = aacenc_open(SOUND_RATE, 1, SOUND_BITS))) {
		if (errno == ENOMEM) {
			record_free();
			return -ENOMEM;
		}
		/* The encoder's package isn't installed: a silent video. */
		fw89_microphone_stop(rec.mic);
		rec.mic = NULL;
		rec.sound = -ENOPKG;
	}
	uint8_t asc[2];
	if (rec.mic) {
		c.rate = SOUND_RATE;
		c.channels = 1;
	}
	if (rec.mic && !rec.avi) {
		c.audio_bitrate = SOUND_BITS;
		c.audio_config = asc;
		c.audio_config_len = aacenc_config(rec.aac, asc);
		c.delay = AACENC_DELAY;
		c.aac = aac_frame;
		c.aac_ctx = rec.aac;
	}
	if (!rec.avi)
		c.fast = rec.fast = fastmem_claim(&c.fast_size);
	int ret = enc_rec_begin(&rec.r, &c, rec.work, work_size, FRAGMENT);
	if (ret) {
		record_free();
		return ret;
	}
	if (rec.fast)
		printf("record: encoder data in fast memory\n");
	rec.on = true;
	return 0;
}

int fw89_camera_record_view(uint16_t *rgb, unsigned width, unsigned height) {
	if (!rec.on || (rgb && (!width || !height || width > CAMERA_WIDTH)))
		return -EINVAL;
	if (rec.error)
		return rec.error;
	/* Up to FW89_RECORD_FPS; a slower phone takes fewer pictures, each lasting longer. */
	uint64_t now = mono_us();
	if (rec.next_us > now) {
		struct timespec ts = {0, (long)(rec.next_us - now) * 1000L};
		nanosleep(&ts, NULL);
	}
	uint64_t begin = mono_us(), written = rec.t_write;
	rec.t_wait += begin - now;
	if (!rec.start_us)
		rec.start_us = begin;
	/* Slots on a fixed schedule: a wake-up late by up to an OS tick (10 ms) does not push the
	   next slot back, or the rate would drop to a picture every FRAME_US plus the lateness. */
	rec.next_us = rec.next_us && begin < rec.next_us + FRAME_US ? rec.next_us + FRAME_US
	                                                            : begin + FRAME_US;
	int ret;
	if (rec.test) {
		unsigned f = rec.frame;
		struct enc_picture im = {rec.size->width, rec.size->height, test_pair, &f};
		rec.last_us = mono_us();
		ret = enc_rec_picture(rec.r, &im, rec.last_us);
		if (!ret && rgb)
			camera_rgb(test_preview_pair, &f, rgb, width, height);
	} else {
		struct camera_screen screen = {rgb, width, height};
		ret = camera_video_frame(
		        rec.size->width, rec.size->height, encode_frame, NULL, &screen);
		struct camera_video_stats vs;
		camera_video_stats(&vs);
		rec.t_capture += vs.capture_us;
		rec.t_convert += vs.convert_us;
		rec.t_preview += vs.preview_us;
		rec.t_encode -= vs.capture_us + vs.convert_us + vs.preview_us;
	}
	uint64_t coded = mono_us();
	rec.t_encode += coded - begin - (rec.t_write - written);
	rec.frame++;
	written = rec.t_write;
	if (!ret)
		ret = drain_sound();
	rec.t_sound += mono_us() - coded - (rec.t_write - written);
	if (!ret)
		ret = sync_fragments();
	rec.busy_us += mono_us() - begin;
	rec.error = ret;
	return ret;
}

int fw89_camera_record_sound(void) {
	return rec.on ? rec.sound : -EINVAL;
}

void fw89_camera_record_progress(uint32_t *ms, uint64_t *bytes, uint32_t *pictures) {
	struct enc_rec_stats st = {0};
	if (rec.on)
		enc_rec_get_stats(rec.r, &st);
	if (ms)
		*ms = rec.on && st.pictures ? (uint32_t)(st.duration_us / 1000u) +
		                                      (uint32_t)((mono_us() - rec.last_us) / 1000u)
		                            : 0;
	if (bytes)
		*bytes = st.bytes;
	if (pictures)
		*pictures = st.pictures;
}

int fw89_camera_record_stop(void) {
	if (!rec.on)
		return -EINVAL;
	int ret = rec.error == -ECANCELED ? 0 : rec.error;
	if (!ret)
		ret = drain_sound();
	int end = enc_rec_end(rec.r, mono_us());
	if (!ret)
		ret = end;
	if (fsync(rec.fd) < 0)
		ret = ret ? ret : -errno;
	else
		rec.kept = true;
	struct enc_rec_stats st;
	enc_rec_get_stats(rec.r, &st);
	uint64_t span = mono_us() - rec.start_us;
	printf("record: %s %ux%u, %lu pictures (%lu key, %lu skipped) in %lu ms, busy %lu ms (%lu %%), "
	       "sound %d: %lu frames, silence %lu, cut %lu, dropped %lu, mic %lu samples in %lu ms; "
	       "%lu bytes, %lu fragments: %d\n",
	        rec.avi ? "avi" : "mp4", rec.size->width, rec.size->height,
	        (unsigned long)st.pictures, (unsigned long)st.keys, (unsigned long)st.dropped,
	        (unsigned long)(span / 1000), (unsigned long)(rec.busy_us / 1000),
	        (unsigned long)(span ? rec.busy_us * 100 / span : 0), rec.sound,
	        (unsigned long)st.sound_frames, (unsigned long)st.silence, (unsigned long)st.cut,
	        (unsigned long)(rec.mic ? fw89_microphone_lost_blocks(rec.mic) : 0),
	        (unsigned long)rec.mic_samples,
	        (unsigned long)((rec.mic_last_us - rec.mic_first_us) / 1000u), (unsigned long)st.bytes,
	        (unsigned long)st.fragments, ret);
	unsigned long n = st.pictures ? st.pictures : 1;
	printf("record: per picture %lu.%lu ms: capture %lu.%lu, convert %lu.%lu, encode %lu.%lu, "
	       "write %lu.%lu, sound %lu.%lu, preview %lu.%lu, pacing %lu.%lu\n",
	        (unsigned long)(span / n / 1000), (unsigned long)(span / n / 100 % 10),
	        (unsigned long)(rec.t_capture / n / 1000),
	        (unsigned long)(rec.t_capture / n / 100 % 10),
	        (unsigned long)(rec.t_convert / n / 1000),
	        (unsigned long)(rec.t_convert / n / 100 % 10), (unsigned long)(rec.t_encode / n / 1000),
	        (unsigned long)(rec.t_encode / n / 100 % 10), (unsigned long)(rec.t_write / n / 1000),
	        (unsigned long)(rec.t_write / n / 100 % 10), (unsigned long)(rec.t_sound / n / 1000),
	        (unsigned long)(rec.t_sound / n / 100 % 10), (unsigned long)(rec.t_preview / n / 1000),
	        (unsigned long)(rec.t_preview / n / 100 % 10), (unsigned long)(rec.t_wait / n / 1000),
	        (unsigned long)(rec.t_wait / n / 100 % 10));
	if (!rec.kept)
		ret = -ENODATA;
	record_free();
	return ret;
}
#else
int fw89_camera_video_size(unsigned index, unsigned *width, unsigned *height) {
	(void)index;
	(void)width;
	(void)height;
	return -ENODEV;
}

int fw89_camera_record_start(unsigned size, int fd, unsigned flags) {
	(void)size;
	(void)fd;
	(void)flags;
	return -ENODEV;
}

int fw89_camera_record_view(uint16_t *rgb, unsigned width, unsigned height) {
	(void)rgb;
	(void)width;
	(void)height;
	return -ENODEV;
}

int fw89_camera_record_sound(void) {
	return -ENODEV;
}

void fw89_camera_record_progress(uint32_t *ms, uint64_t *bytes, uint32_t *pictures) {
	if (ms)
		*ms = 0;
	if (bytes)
		*bytes = 0;
	if (pictures)
		*pictures = 0;
}

int fw89_camera_record_stop(void) {
	return -ENODEV;
}
#endif
