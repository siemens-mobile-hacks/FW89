/* SPDX-License-Identifier: MIT */
/* The zips of packages (pkgzip.h), on miniz's tinfl and CRC. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "miniz.h"

#include "pkgzip.h"

ssize_t zip_file_at(int fd, uint32_t off, void *buf, size_t len) {
	if (lseek(fd, (off_t)off, SEEK_SET) != (off_t)off)
		return -1;
	size_t got = 0;
	while (got < len) {
		ssize_t r = read(fd, (uint8_t *)buf + got, len - got);
		if (r <= 0)
			break;
		got += (size_t)r;
	}
	return (ssize_t)got;
}

/* ZIP comments follow the end record. Ignore signature bytes inside a comment. */
static const uint8_t *directory_end(const uint8_t *bytes, size_t n) {
	if (n < 22)
		return NULL;
	for (size_t i = n - 22;; i--) {
		if (rd32(bytes + i) == 0x06054b50 && rd16(bytes + i + 20) == n - i - 22 &&
		        !rd32(bytes + i + 4) && rd16(bytes + i + 8) == rd16(bytes + i + 10))
			return bytes + i;
		if (!i || n - i >= 65557)
			return NULL;
	}
}

bool zip_open(struct zip *z, const uint8_t *mem, size_t len) {
	*z = (struct zip){.mem = mem, .fd = -1, .len = (uint32_t)len};
	const uint8_t *end = directory_end(mem, len);
	if (!end || rd32(end + 16) > len)
		return false;
	z->count = rd16(end + 10);
	z->dir_at = rd32(end + 16);
	z->dir = (uint8_t *)(uintptr_t)(mem + z->dir_at);
	return true;
}

int zip_open_file(struct zip *z, int fd, uint32_t base, uint32_t len) {
	uint8_t tail[22];
	*z = (struct zip){.fd = fd, .base = base, .len = len};
	if (len < 22 || zip_file_at(fd, base + len - 22, tail, 22) != 22)
		return -ENOEXEC;
	const uint8_t *end = directory_end(tail, 22);
	uint8_t *buf = NULL;
	if (!end) {
		uint32_t n = len > 65557 ? 65557 : len;
		buf = malloc(n);
		if (!buf)
			return -ENOMEM;
		if (zip_file_at(fd, base + len - n, buf, n) == (ssize_t)n)
			end = directory_end(buf, n);
		if (!end) {
			free(buf);
			return -ENOEXEC;
		}
	}
	z->count = rd16(end + 10);
	z->dir_at = rd32(end + 16);
	free(buf);
	if (z->dir_at > len || len - z->dir_at > 128u << 10)
		return -ENOEXEC;
	z->dir = malloc(len - z->dir_at);
	if (!z->dir)
		return -ENOMEM;
	return zip_file_at(fd, base + z->dir_at, z->dir, len - z->dir_at) == (ssize_t)(len - z->dir_at)
	       ? 0
	       : -EIO;
}

void zip_close(struct zip *z) {
	if (!z->mem)
		free(z->dir);
	if (z->fd >= 0)
		close(z->fd);
	*z = (struct zip){.fd = -1};
}

int zip_next(const struct zip *z, uint32_t *cd, struct zip_member *m) {
	uint32_t left = z->len - z->dir_at;
	if (*cd > left || left - *cd < 46 || rd32(z->dir + *cd) != 0x02014b50)
		return -EINVAL;
	const uint8_t *e = z->dir + *cd;
	uint8_t local[30];
	uint32_t fn = rd16(e + 28), extra = rd16(e + 30), comment = rd16(e + 32), lh = rd32(e + 42);
	m->method = rd16(e + 10);
	m->crc = rd32(e + 16);
	m->csize = rd32(e + 20);
	m->usize = rd32(e + 24);
	if (fn + extra + comment > left - *cd - 46 || memchr(e + 46, 0, fn))
		return -EINVAL;
	if (fn > PKG_MEMBER_MAX)
		return -ENAMETOOLONG;
	memcpy(m->name, e + 46, fn);
	m->name[fn] = 0;
	*cd += 46 + fn + extra + comment;
	if (lh > z->len || z->len - lh < 30)
		return -EINVAL;
	if (z->mem)
		memcpy(local, z->mem + lh, sizeof(local));
	else if (zip_file_at(z->fd, z->base + lh, local, sizeof(local)) != sizeof(local))
		return -EIO;
	uint32_t header = 30 + rd16(local + 26) + rd16(local + 28);
	if ((rd16(e + 8) & 1) || (rd16(local + 6) & 1) || rd16(local + 8) != m->method ||
	        rd32(local) != 0x04034b50 || header > z->len - lh)
		return -EINVAL;
	m->at = lh + header;
	if (m->csize > z->len - m->at || m->usize > PKG_MAX)
		return -EINVAL;
	if (m->method != 0 && m->method != 8)
		return -ENOTSUP;
	return m->method == 0 && m->csize != m->usize ? -EINVAL : 0;
}

#define ZIP_CHUNK 16384

/* N bytes from offset AT of the zip: where they are, read into BUF from a file, or NULL. */
static const uint8_t *chunk_at(const struct zip *z, uint32_t at, uint8_t *buf, uint32_t n) {
	if (z->mem)
		return z->mem + at;
	if (zip_file_at(z->fd, z->base + at, buf, n) != (ssize_t)n)
		return NULL;
	if (z->read)
		atomic_fetch_add(z->read, n);
	return buf;
}

/* To OUT; or with KEEP false only through OUT, 2 * ZIP_CHUNK bytes, for the check. */
static int read_stored(const struct zip *z, const struct zip_member *m, uint8_t *out, bool keep) {
	uint32_t crc = MZ_CRC32_INIT;
	for (uint32_t got = 0; got < m->csize;) {
		uint32_t n = m->csize - got > 2 * ZIP_CHUNK ? 2 * ZIP_CHUNK : m->csize - got;
		const uint8_t *p = chunk_at(z, m->at + got, keep ? out + got : out, n);
		if (!p)
			return -EIO;
		crc = (uint32_t)mz_crc32(crc, p, n);
		got += n;
	}
	return crc == m->crc ? 0 : -EBADMSG;
}

static int read_deflated(const struct zip *z, const struct zip_member *m, uint8_t *out) {
	struct {
		tinfl_decompressor d;
		uint8_t in[ZIP_CHUNK];
	} *w = malloc(sizeof(*w));
	if (!w)
		return -ENOMEM;
	uint32_t in = 0, done = 0, crc = MZ_CRC32_INIT;
	tinfl_status st = TINFL_STATUS_NEEDS_MORE_INPUT;
	int ret = 0;
	tinfl_init(&w->d);
	while (st == TINFL_STATUS_NEEDS_MORE_INPUT && in < m->csize) {
		uint32_t n = m->csize - in > ZIP_CHUNK ? ZIP_CHUNK : m->csize - in;
		size_t used = n, got = m->usize - done;
		const uint8_t *p = chunk_at(z, m->at + in, w->in, n);
		if (!p) {
			ret = -EIO;
			break;
		}
		in += n;
		st = tinfl_decompress(&w->d, p, &used, out, out + done, &got,
		        TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF |
		                (in < m->csize ? TINFL_FLAG_HAS_MORE_INPUT : 0));
		crc = (uint32_t)mz_crc32(crc, out + done, got);
		done += (uint32_t)got;
	}
	free(w);
	if (ret)
		return ret;
	return st == TINFL_STATUS_DONE && done == m->usize && crc == m->crc ? 0 : -EBADMSG;
}

/* Direct downloads have no central directory until the end. Speculatively
 * inflate local entries into a bounded cache and check CRC as bytes arrive.
 * Only reuse a result if the final directory describes the very same bytes. */
struct checked_entry {
	uint32_t at, csize, usize, crc, method;
	uint8_t *data;
	struct checked_entry *next;
};

struct zip_preview {
	struct checked_entry *entries;
	tinfl_decompressor inflater;
	uint32_t offset, used, produced, crc, budget;
	bool active, stopped;
};

struct zip_preview *zip_preview_begin(uint32_t budget) {
	struct zip_preview *p = calloc(1, sizeof(*p));
	if (p)
		p->budget = budget;
	return p;
}

void zip_preview_free(struct zip_preview *p) {
	if (!p)
		return;
	while (p->entries) {
		struct checked_entry *e = p->entries;
		p->entries = e->next;
		free(e->data);
		free(e);
	}
	free(p);
}

static bool preview_header(struct zip_preview *p, const uint8_t *h, uint32_t size) {
	uint32_t head = 30 + rd16(h + 26) + rd16(h + 28);
	uint32_t method = rd16(h + 8), packed = rd32(h + 18), raw = rd32(h + 22);
	if (rd32(h) != 0x04034b50 || (rd16(h + 6) & 9) || (method && method != 8) ||
	        (!method && packed != raw) || head > size || packed > size - head ||
	        raw > PKG_MAX || p->budget < sizeof(struct checked_entry) ||
	        (method && raw > p->budget - sizeof(struct checked_entry)))
		return false;
	struct checked_entry *e = calloc(1, sizeof(*e));
	if (!e)
		return false;
	if (method) {
		e->data = malloc(raw ? raw : 1);
		if (!e->data) {
			free(e);
			return false;
		}
		p->budget -= raw;
		tinfl_init(&p->inflater);
	}
	p->budget -= sizeof(*e);
	e->at = p->offset + head;
	e->method = method;
	e->csize = packed;
	e->usize = raw;
	e->crc = rd32(h + 14);
	e->next = p->entries;
	p->entries = e;
	p->used = p->produced = p->crc = 0;
	p->active = true;
	return true;
}

int zip_preview_write(struct zip_preview *p, const uint8_t *data, uint32_t size, uint32_t have) {
	while (p && !p->stopped) {
		if (!p->active) {
			if (have - p->offset < 30)
				break;
			if (!preview_header(p, data + p->offset, size - p->offset)) {
				p->stopped = true; /* directory, data descriptor or no more workspace */
				break;
			}
		}
		struct checked_entry *e = p->entries;
		uint32_t pos = e->at + p->used;
		if (have < pos || (have == pos && p->used < e->csize))
			break;
		uint32_t end = e->at + e->csize;
		size_t n = (have < end ? have : end) - pos;
		const uint8_t *src = data + pos;
		if (e->method) {
			size_t got = e->usize - p->produced;
			uint8_t *out = e->data + p->produced;
			tinfl_status st = tinfl_decompress(&p->inflater, src, &n, e->data, out, &got,
			        TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF |
			                (have < end ? TINFL_FLAG_HAS_MORE_INPUT : 0));
			if (st != (have < end ? TINFL_STATUS_NEEDS_MORE_INPUT : TINFL_STATUS_DONE) ||
			        n + pos != (have < end ? have : end))
				return -EBADMSG;
			p->crc = (uint32_t)mz_crc32(p->crc, out, got);
			p->produced += got;
		} else {
			p->crc = (uint32_t)mz_crc32(p->crc, src, n);
			p->produced += n;
		}
		p->used += n;
		if (have < end)
			break;
		if (p->produced != e->usize || p->crc != e->crc)
			return -EBADMSG;
		p->offset = end;
		p->active = false;
	}
	return 0;
}

static const uint8_t *checked(const struct zip *z, const struct zip_member *m) {
	const struct zip_preview *p = z->preview;
	if (!p || !z->mem)
		return NULL;
	for (struct checked_entry *e = p->entries; e; e = e->next)
		if (e->at == m->at && e->at + e->csize <= p->offset && e->method == m->method &&
		        e->usize == m->usize && e->csize == m->csize && e->crc == m->crc)
			return e->method ? e->data : z->mem + m->at;
	return NULL;
}

int zip_read(const struct zip *z, const struct zip_member *m, struct zip_data *out) {
	const uint8_t *ready = checked(z, m);
	if (ready) {
		*out = (struct zip_data){.data = ready};
		return 0;
	}
	bool in_place = z->mem && m->method == 0;
	*out = (struct zip_data){.data = in_place ? z->mem + m->at : NULL};
	if (!in_place) {
		out->data = out->mem = malloc(m->usize ? m->usize : 1);
		if (!out->mem)
			return -ENOMEM;
	}
	int ret = m->method ? read_deflated(z, m, out->mem) : read_stored(z, m, out->mem, true);
	if (ret) {
		free(out->mem);
		*out = (struct zip_data){0};
	}
	return ret;
}

int zip_check_all(const struct zip *z, char bad[PKG_MEMBER_MAX + 1]) {
	uint8_t *buf = malloc(2 * ZIP_CHUNK);
	int ret = buf ? 0 : -ENOMEM;
	bad[0] = 0;
	for (uint32_t i = 0, at = 0; !ret && i < z->count; i++) {
		struct zip_member m;
		struct zip_data d;
		ret = zip_next(z, &at, &m);
		if (!ret && checked(z, &m))
			continue;
		if (!ret && !m.method) {
			ret = read_stored(z, &m, buf, false);
		} else if (!ret) {
			ret = zip_read(z, &m, &d);
			free(d.mem);
		}
		if (ret == -EBADMSG)
			strcpy(bad, m.name);
	}
	free(buf);
	return ret;
}

void zip_free_all(const struct zip *z, struct zip_data *all) {
	for (uint32_t i = 0; all && i < z->count; i++)
		free(all[i].mem);
	free(all);
}

int zip_read_all(const struct zip *z, struct zip_data **out, char bad[PKG_MEMBER_MAX + 1]) {
	struct zip_data *all = calloc(z->count ? z->count : 1, sizeof(*all));
	int ret = all ? 0 : -ENOMEM;
	bad[0] = 0;
	for (uint32_t i = 0, at = 0; !ret && i < z->count; i++) {
		struct zip_member m;
		ret = zip_next(z, &at, &m);
		if (!ret)
			ret = zip_read(z, &m, &all[i]);
		if (ret == -EBADMSG)
			strcpy(bad, m.name);
	}
	if (ret) {
		zip_free_all(z, all);
		all = NULL;
	}
	*out = all;
	return ret;
}

bool zip_is_package(const char *name) {
	size_t len = strlen(name);
	return len > 6 && !strcmp(name + len - 6, ".pkg89") && strncmp(name, "share/", 6);
}

/* zip_read_all keeps all inflated members, while stored ones point into the archive. The
 * linker needs a second buffer for one module or the combined share/ record. Use the ELF
 * size as an estimate for the linked record. The caller leaves headroom for metadata. */
static int check_room(const struct zip *z, size_t available, size_t largest, bool inner) {
	uint64_t inflated = (uint64_t)z->count * sizeof(struct zip_data), shares = 0, record = 0;
	for (uint32_t i = 0, at = 0; i < z->count; i++) {
		struct zip_member m;
		int ret = zip_next(z, &at, &m);
		if (ret)
			return ret;
		if (zip_is_package(m.name)) {
			if (inner)
				return -ENOEXEC;
			unsigned extra = m.method ? m.usize : 0;
			if (extra > available || extra > largest)
				return -ENOMEM;
			struct zip child;
			struct zip_data d;
			if (m.method) {
				ret = zip_read(z, &m, &d);
				if (ret)
					return ret;
			} else {
				d = (struct zip_data){.data = z->mem + m.at};
			}
			ret = zip_open(&child, d.data, m.usize)
			              ? check_room(&child, available - extra, largest, true)
			              : -ENOEXEC;
			free(d.mem);
			if (ret)
				return ret;
			continue;
		}
		if (m.method && !checked(z, &m))
			inflated += m.usize;
		if (!strncmp(m.name, "share/", 6))
			shares += m.usize;
		else if (m.usize > record)
			record = m.usize;
	}
	if (shares > record)
		record = shares;
	return record > largest || inflated + record > available ? -ENOMEM : 0;
}

int zip_check_room(const struct zip *z, size_t available, size_t largest) {
	return z->mem ? check_room(z, available, largest, false) : -EINVAL;
}
