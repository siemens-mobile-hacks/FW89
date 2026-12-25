/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <mbedtls/sha256.h>
#include <fw89/fs.h>
#include <fw89/system/download.h>

struct download {
	int fd;
	char path[DOWNLOAD_PATH], part[DOWNLOAD_PATH + 6], sha[65];
	unsigned written;
	mbedtls_sha256_context hash;
};

static atomic_bool active;

static int begin(struct download *d, const char *base, const char *name, unsigned size) {
	if (snprintf(d->path, sizeof(d->path), "%s%s", base, name) >= (int)sizeof(d->path))
		return -ENAMETOOLONG;
	struct stat st;
	if (!stat(d->path, &st))
		return -EEXIST;
	uint64_t avail, total;
	if (!fw89_fs_space(base, &avail, &total, NULL) || avail < size)
		return -ENOSPC;
	char dir[32];
	snprintf(dir, sizeof(dir), "%s/Downloads", base);
	if (mkdir(dir, 0777) < 0 && errno != EEXIST)
		return -errno;
	snprintf(d->part, sizeof(d->part), "%s%s", base, STORE_PART);
	unlink(d->part); /* left by a transfer whose card was pulled */
	d->fd = open(d->part, O_CREAT | O_EXCL | O_WRONLY, 0666);
	return d->fd < 0 ? -errno : 0;
}

void *fw89_download_begin(
        bool card, const char *name, unsigned size, const char *sha, char path[DOWNLOAD_PATH]) {
	if (atomic_exchange(&active, true)) {
		errno = EBUSY;
		return NULL;
	}
	struct download *d = calloc(1, sizeof(*d));
	if (!d) {
		atomic_store(&active, false);
		errno = ENOMEM;
		return NULL;
	}
	int ret = card ? begin(d, FW89_DIR_CARD, name, size) : -ENODEV;
	if (ret && ret != -EEXIST)
		ret = begin(d, FW89_DIR_DATA, name, size);
	if (ret) {
		if (ret == -EEXIST)
			strcpy(path, d->path);
		free(d);
		atomic_store(&active, false);
		errno = -ret;
		return NULL;
	}
	strcpy(path, d->path);
	snprintf(d->sha, sizeof(d->sha), "%s", sha);
	mbedtls_sha256_init(&d->hash);
	if (mbedtls_sha256_starts(&d->hash, 0)) {
		fw89_download_abort(d);
		errno = EIO;
		return NULL;
	}
	return d;
}

int fw89_download_write(void *ctx, const char *data, size_t len) {
	struct download *d = ctx;
	if (len > 64u * 1024 * 1024 - d->written)
		return -EFBIG;
	if (mbedtls_sha256_update(&d->hash, (const unsigned char *)data, len))
		return -EIO;
	d->written += len;
	while (len) {
		ssize_t n = write(d->fd, data, len);
		if (n <= 0)
			return n < 0 ? -errno : -EIO;
		data += n;
		len -= n;
	}
	return 0;
}

void fw89_download_abort(void *ctx) {
	struct download *d = ctx;
	if (d->fd >= 0)
		close(d->fd);
	unlink(d->part);
	mbedtls_sha256_free(&d->hash);
	free(d);
	atomic_store(&active, false);
}

int fw89_download_finish(void *ctx) {
	struct download *d = ctx;
	unsigned char bytes[32];
	char hex[65];
	int ret = -EIO;
	if (!mbedtls_sha256_finish(&d->hash, bytes)) {
		for (unsigned i = 0; i < 32; i++)
			snprintf(hex + 2 * i, 3, "%02x", bytes[i]);
		ret = strcmp(hex, d->sha) ? -EBADMSG : 0;
	}
	if (close(d->fd) && !ret)
		ret = -errno;
	d->fd = -1;
	if (!ret && rename(d->part, d->path))
		ret = -errno;
	if (ret)
		fw89_download_abort(d);
	else {
		mbedtls_sha256_free(&d->hash);
		free(d);
		atomic_store(&active, false);
	}
	return ret;
}
