/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <unistd.h>
#include <stdlib.h>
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
};

static int encode_still(
        void *ctx, unsigned width, unsigned height, camera_pair_fn pair, void *pair_ctx) {
	const struct still *s = ctx;
	struct enc_picture im = {width, height, pair, pair_ctx};
	bool bmp = s->format == FW89_CAMERA_BMP;
	void *work = malloc(bmp ? enc_bmp_work(&im) : enc_jpeg_work(&im));
	int fd = s->fd, ret = !work ? -ENOMEM
	                      : bmp ? enc_bmp(&im, write_fd, &fd, work)
	                            : enc_jpeg(&im, s->quality, write_fd, &fd, work);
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
	struct still s = {format, quality, fd};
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
