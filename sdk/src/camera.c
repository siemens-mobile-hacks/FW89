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
#ifdef FW89_DIRECT_CAMERA
#include <encode/encode.h>
#endif

_Static_assert(
        FW89_CAMERA_WIDTH == CAMERA_WIDTH && FW89_CAMERA_HEIGHT == CAMERA_HEIGHT, "geometry");

#ifdef FW89_DIRECT_CAMERA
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

struct still {
	enum fw89_camera_format format;
	unsigned quality;
	int fd;
	struct enc_exif exif;
	char model[8], software[48];
};

/* The phone, FW89's version and the time of the shot, in the time zone the phone shows
   (D138 amended: Exif). */
static void still_exif(struct still *s) {
	struct fw89_device d;
	fw89_device_info(&d);
	snprintf(s->model, sizeof(s->model), "%s", d.model);
	snprintf(s->software, sizeof(s->software), "FW89 %s %s", d.version, d.commit);
	int32_t tz = 0;
	bool zone = fw89_sys_get(FW89_SYS_TIMEZONE_MIN, &tz) == 0;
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
#endif

int fw89_camera_open(void) {
#ifdef FW89_DIRECT_CAMERA
	return camera_open();
#else
	return -ENODEV;
#endif
}

int fw89_camera_frame(uint8_t *bgr) {
#ifdef FW89_DIRECT_CAMERA
	return camera_frame(bgr);
#else
	(void)bgr;
	return -ENODEV;
#endif
}

int fw89_camera_close(void) {
#ifdef FW89_DIRECT_CAMERA
	return camera_close();
#else
	return -ENODEV;
#endif
}

int fw89_camera_size(unsigned index, unsigned *width, unsigned *height) {
#ifdef FW89_DIRECT_CAMERA
	if (index >= CAMERA_SIZES || !width || !height)
		return -EINVAL;
	*width = camera_sizes[index].width;
	*height = camera_sizes[index].height;
	return 0;
#else
	(void)index;
	(void)width;
	(void)height;
	return -ENODEV;
#endif
}

int fw89_camera_still(unsigned index, enum fw89_camera_format format, unsigned quality, int fd) {
#ifdef FW89_DIRECT_CAMERA
	if (format > FW89_CAMERA_BMP || quality < 1 || quality > 100)
		return -EINVAL;
	struct still s = {.format = format, .quality = quality, .fd = fd};
	if (format == FW89_CAMERA_JPEG)
		still_exif(&s);
	return camera_picture(index, encode_still, &s);
#else
	(void)index;
	(void)format;
	(void)quality;
	(void)fd;
	return -ENODEV;
#endif
}

void fw89_camera_abort(void) {
#ifdef FW89_DIRECT_CAMERA
	camera_abort();
#endif
}

int fw89_camera_dump(unsigned index, int fd) {
#ifdef FW89_DIRECT_CAMERA
	return camera_dump(index, write_fd, &fd);
#else
	(void)index;
	(void)fd;
	return -ENODEV;
#endif
}
