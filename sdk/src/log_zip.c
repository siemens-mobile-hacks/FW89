/* SPDX-License-Identifier: MIT */
/* The store is built in even when the Archives package is absent. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <miniz.h>
#include <fw89/fs.h>
#include <fw89/system/fetch.h>

#ifndef MARKET_LOG_PARENT
#define MARKET_LOG_PARENT FW89_FOLDER_SYSTEM "/"
#endif

#define ZIP_LIMIT (2u * 1024 * 1024)

struct packing {
	bool (*cancel)(void *);
	void *ctx;
	int fd, err;
	size_t remaining;
};

static void *allocate(void *ctx, size_t count, size_t size) {
	(void)ctx;
	return calloc(count, size);
}

static void release(void *ctx, void *ptr) {
	(void)ctx;
	free(ptr);
}

static void *resize(void *ctx, void *ptr, size_t count, size_t size) {
	if (size && count > ZIP_LIMIT / size) {
		((struct packing *)ctx)->err = -EFBIG;
		return NULL;
	}
	return realloc(ptr, count * size);
}

/* Stop at the size seen when the file was opened, even if the logger appends. */
static size_t read_log(void *ctx, mz_uint64 offset, void *buf, size_t len) {
	struct packing *p = ctx;
	(void)offset;
	if (p->cancel(p->ctx)) {
		p->err = -ECANCELED;
		return 0;
	}
	if (!p->remaining)
		return 0;
	if (len > p->remaining)
		len = p->remaining;
	ssize_t n = read(p->fd, buf, len);
	if (n <= 0) {
		p->err = n ? -errno : -EIO;
		return 0;
	}
	p->remaining -= n;
	return (size_t)n;
}

static int pack_logs(mz_zip_archive *zip, struct packing *p, char path[512], unsigned depth) {
	if (depth > 16)
		return -EFBIG;
	DIR *dir = opendir(path);
	if (!dir)
		return -errno;
	size_t base = strlen(path);
	int err = 0;
	for (;;) {
		if (p->cancel(p->ctx)) {
			err = -ECANCELED;
			break;
		}
		errno = 0;
		struct dirent *entry = readdir(dir);
		if (!entry) {
			err = -errno;
			break;
		}
		const char *name = entry->d_name;
		if (!strcmp(name, ".") || !strcmp(name, ".."))
			continue;
		if (snprintf(path + base, 512 - base, "/%s", name) >= (int)(512 - base)) {
			err = -ENAMETOOLONG;
			break;
		}
		struct stat st;
		if (lstat(path, &st)) {
			err = -errno;
			break;
		}
		if (S_ISDIR(st.st_mode)) {
			err = pack_logs(zip, p, path, depth + 1);
		} else if (S_ISREG(st.st_mode)) {
			p->fd = open(path, O_RDONLY);
			if (p->fd < 0) {
				err = -errno;
				break;
			}
			p->remaining = st.st_size;
			const char *relative = path + sizeof(MARKET_LOG_PARENT) - 1;
			if (!mz_zip_writer_add_read_buf_callback(zip, relative, read_log, p, p->remaining, NULL,
			            NULL, 0, 1, NULL, 0, NULL, 0))
				err = zip->m_last_error == MZ_ZIP_ALLOC_FAILED ? -ENOMEM : -EIO;
			close(p->fd);
			if (p->err)
				err = p->err;
		}
		if (err)
			break;
	}
	closedir(dir);
	path[base] = 0;
	return err;
}

int fw89_log_zip(void **data, size_t *size, bool (*cancel)(void *), void *ctx) {
	struct packing p = {.cancel = cancel, .ctx = ctx};
	mz_zip_archive zip = {
	        .m_pAlloc = allocate, .m_pFree = release, .m_pRealloc = resize, .m_pAlloc_opaque = &p};
	if (!mz_zip_writer_init_heap(&zip, 0, 0))
		return -ENOMEM;
	char path[512] = MARKET_LOG_PARENT "logs";
	int err = pack_logs(&zip, &p, path, 0);
	if (!err && !zip.m_total_files)
		err = -ENODATA;
	if (!err && !mz_zip_writer_finalize_heap_archive(&zip, data, size))
		err = p.err ? p.err : -ENOMEM;
	mz_zip_writer_end(&zip);
	return err == -ENOENT ? -ENODATA : err;
}
