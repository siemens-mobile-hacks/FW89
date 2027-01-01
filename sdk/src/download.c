/* SPDX-License-Identifier: MIT */
#include <fw89/system/fs.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __NuttX__
#include <malloc.h>
#endif
#include <mbedtls/sha256.h>
#include <platform/updater.h>
#include <fw89/fs.h>
#include <fw89/system/download.h>

#include "pkgzip.h"

struct download {
	int fd;
	char path[DOWNLOAD_PATH], part[DOWNLOAD_PATH + 6], sha[65];
	unsigned written;
	struct fw89_download_buffer ram;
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

static struct download *start(const char *sha) {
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
	d->fd = -1;
	snprintf(d->sha, sizeof(d->sha), "%s", sha);
	mbedtls_sha256_init(&d->hash);
	if (mbedtls_sha256_starts(&d->hash, 0)) {
		fw89_download_abort(d);
		errno = EIO;
		return NULL;
	}
	return d;
}

void *fw89_download_begin(
        bool card, const char *name, unsigned size, const char *sha, char path[DOWNLOAD_PATH]) {
	struct download *d = start(sha);
	if (!d)
		return NULL;
	int ret = card ? begin(d, FW89_FOLDER_CARD, name, size) : -ENODEV;
	if (ret && ret != -EEXIST)
		ret = begin(d, FW89_FOLDER_PHONE, name, size);
	if (ret) {
		if (ret == -EEXIST)
			strcpy(path, d->path);
		d->part[0] = 0;
		fw89_download_abort(d);
		errno = -ret;
		return NULL;
	}
	strcpy(path, d->path);
	return d;
}

/* Keep the same 512 KiB for the system, TLS and UI as a package run from RAM.
 * For packages also budget one archive's worth of workspace until the ZIP is known. */
static int reserve_ram(
        struct download *d, bool firmware, unsigned size, size_t avail, size_t largest) {
	if (!size || size > (firmware ? UPDATER_RAM_LIMIT : PKG_MAX))
		return -EFBIG;
	unsigned capacity = updater_ram_span(size) + (firmware ? UPDATER_RAM_RESERVE : 0);
	size_t spare = PKG_RAM_RESERVE + (firmware ? 0 : size);
	if (largest < capacity || avail < capacity + spare)
		return -ENOMEM;
	d->ram.data = aligned_alloc(32, capacity);
	if (!d->ram.data)
		return -ENOMEM;
	d->ram.size = size;
	d->ram.capacity = capacity;
	if (!firmware && size >= 30) {
		size_t budget = avail - capacity - PKG_RAM_RESERVE;
		d->ram.preview = zip_preview_begin(budget < PKG_MAX ? (uint32_t)budget : PKG_MAX);
	}
	return 0;
}

void *fw89_download_begin_ram(bool firmware, unsigned size, const char *sha) {
	struct download *d = start(sha);
	if (!d)
		return NULL;
	size_t avail = SIZE_MAX, largest = SIZE_MAX;
#ifdef __NuttX__
	struct mallinfo mi = mallinfo();
	avail = mi.fordblks;
	largest = mi.mxordblk;
#endif
	int ret = reserve_ram(d, firmware, size, avail, largest);
	if (ret) {
		fw89_download_abort(d);
		errno = -ret;
		return NULL;
	}
	return d;
}

int fw89_download_write(void *ctx, const char *data, size_t len) {
	struct download *d = ctx;
	unsigned limit = d->ram.data ? d->ram.size : 64u * 1024 * 1024;
	if (len > limit - d->written)
		return -EFBIG;
	if (mbedtls_sha256_update(&d->hash, (const unsigned char *)data, len))
		return -EIO;
	if (d->ram.data) {
		memcpy(d->ram.data + d->written, data, len);
		d->written += len;
		return zip_preview_write(d->ram.preview, d->ram.data, d->ram.size, d->written);
	}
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

void fw89_download_free(struct fw89_download_buffer *ram) {
	zip_preview_free(ram->preview);
	free(ram->data);
	*ram = (struct fw89_download_buffer){0};
}

void fw89_download_abort(void *ctx) {
	struct download *d = ctx;
	if (d->fd >= 0)
		close(d->fd);
	if (d->part[0])
		unlink(d->part);
	fw89_download_free(&d->ram);
	mbedtls_sha256_free(&d->hash);
	free(d);
	atomic_store(&active, false);
}

int fw89_download_finish(void *ctx, struct fw89_download_buffer *ram) {
	struct download *d = ctx;
	unsigned char bytes[32];
	char hex[65];
	int ret = -EIO;
	if (!mbedtls_sha256_finish(&d->hash, bytes)) {
		for (unsigned i = 0; i < 32; i++)
			snprintf(hex + 2 * i, 3, "%02x", bytes[i]);
		ret = strcmp(hex, d->sha) ? -EBADMSG : 0;
	}
	if (d->ram.data) {
		if (!ret && (!ram || d->written != d->ram.size))
			ret = -EBADMSG;
		if (!ret) {
			*ram = d->ram;
			d->ram = (struct fw89_download_buffer){0};
		}
	} else {
		if (close(d->fd) && !ret)
			ret = -errno;
		d->fd = -1;
		if (!ret && rename(d->part, d->path))
			ret = -errno;
		if (!ret)
			d->part[0] = 0;
	}
	fw89_download_abort(d);
	return ret;
}
