/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/system/camera.h>
#include "photo.h"

static int write_bytes(int fd, const uint8_t *p, size_t len) {
	while (len) {
		ssize_t n = write(fd, p, len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return n < 0 ? -errno : -EIO;
		len -= n;
		p += n;
	}
	return 0;
}

static void le32(uint8_t *p, unsigned value) {
	for (unsigned i = 0; i < 4; i++)
		p[i] = (uint8_t)(value >> (8 * i));
}

int save_photo(const uint8_t *pixels, const char *folder, char *path) {
	if (mkdir(folder, 0777) < 0 && errno != EEXIST)
		return -errno;
	_Static_assert(FW89_CAMERA_WIDTH % 4 == 0, "unpadded BMP rows");
	uint8_t header[54] = {'B', 'M', [10] = 54, [14] = 40, [26] = 1, [28] = 24};
	le32(header + 2, sizeof(header) + FW89_CAMERA_BYTES);
	le32(header + 18, FW89_CAMERA_WIDTH);
	le32(header + 22, FW89_CAMERA_HEIGHT);
	le32(header + 34, FW89_CAMERA_BYTES);
	for (int i = 1; i <= 9999; i++) {
		int n = snprintf(path, PHOTO_PATH_SIZE, "%s/IMG_%04d.bmp", folder, i);
		if (n < 0 || n >= PHOTO_PATH_SIZE)
			return -ENAMETOOLONG;
		int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
		if (fd < 0) {
			if (errno == EEXIST)
				continue;
			return -errno;
		}
		int ret = write_bytes(fd, header, sizeof(header));
		if (!ret)
			ret = write_bytes(fd, pixels, FW89_CAMERA_BYTES);
		if (close(fd) < 0 && !ret)
			ret = -errno;
		if (ret)
			unlink(path);
		return ret;
	}
	return -ENOSPC;
}
