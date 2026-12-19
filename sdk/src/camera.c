/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <unistd.h>
#include <fw89/system/camera.h>
#include <platform/camera.h>

_Static_assert(
        FW89_CAMERA_WIDTH == CAMERA_WIDTH && FW89_CAMERA_HEIGHT == CAMERA_HEIGHT, "geometry");
_Static_assert(
        (int)FW89_CAMERA_JPEG == CAMERA_JPEG && (int)FW89_CAMERA_BMP == CAMERA_BMP, "format");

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
	return camera_still(index, (enum camera_format)format, quality, write_fd, &fd);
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
