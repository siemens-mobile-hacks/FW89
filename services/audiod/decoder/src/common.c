/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "internal.h"

static ssize_t fd_read(void *ctx, void *buf, size_t n) {
	struct dec_fd_reader *fr = ctx;
	size_t done = 0;

	while (done < n) {
		ssize_t r = pread(fr->fd, (uint8_t *)buf + done, n - done, (off_t)(fr->pos + done));
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r == 0)
			break;
		done += (size_t)r;
	}
	fr->pos += done;
	return (ssize_t)done;
}

static int fd_seek(void *ctx, uint64_t off) {
	struct dec_fd_reader *fr = ctx;

	fr->pos = off;
	return 0;
}

static uint64_t fd_size(void *ctx) {
	return ((struct dec_fd_reader *)ctx)->size;
}

void dec_reader_fd(struct dec_fd_reader *fr, int fd, uint64_t size) {
	fr->r.read = fd_read;
	fr->r.seek = fd_seek;
	fr->r.size = fd_size;
	fr->r.ctx = fr;
	fr->fd = fd;
	fr->pos = 0;
	fr->size = size;
}

static ssize_t mem_read(void *ctx, void *buf, size_t n) {
	struct dec_mem_reader *mr = ctx;

	if (mr->pos >= mr->size)
		return 0;
	if (n > mr->size - mr->pos)
		n = mr->size - mr->pos;
	memcpy(buf, mr->data + mr->pos, n);
	mr->pos += n;
	return (ssize_t)n;
}

static int mem_seek(void *ctx, uint64_t off) {
	struct dec_mem_reader *mr = ctx;

	mr->pos = off > mr->size ? mr->size : (size_t)off;
	return 0;
}

static uint64_t mem_size(void *ctx) {
	return ((struct dec_mem_reader *)ctx)->size;
}

void dec_reader_mem(struct dec_mem_reader *mr, const void *data, size_t size) {
	mr->r.read = mem_read;
	mr->r.seek = mem_seek;
	mr->r.size = mem_size;
	mr->r.ctx = mr;
	mr->data = data;
	mr->size = size;
	mr->pos = 0;
}

/* A feed returns the available bytes, then blocks on the next read.
 * Take the full buffer when possible but only wait for the required bytes. */
static ssize_t read_at_least(const struct dec_reader *rd, void *buf, size_t n, size_t need,
        uint64_t off) {
	size_t done = 0;

	if (rd->seek(rd->ctx, off) != 0)
		return -1;
	while (done < need) {
		ssize_t r = rd->read(rd->ctx, (uint8_t *)buf + done, n - done);
		if (r < 0)
			return -1;
		if (r == 0)
			break;
		done += (size_t)r;
	}
	return (ssize_t)done;
}

ssize_t dec_pread_some(const struct dec_reader *rd, void *buf, size_t n, uint64_t off) {
	return read_at_least(rd, buf, n, n, off);
}

bool dec_pread(const struct dec_reader *rd, void *buf, size_t n, uint64_t off) {
	return dec_pread_some(rd, buf, n, off) == (ssize_t)n;
}

void din_init(struct dec_in *in, const struct dec_reader *rd, uint8_t *buf, uint32_t cap,
        uint64_t start, uint64_t end) {
	in->rd = rd;
	in->buf = buf;
	in->cap = cap;
	in->end = end;
	in->base = start;
	in->len = 0;
	in->pos = 0;
	in->error = false;
}

static void move(struct dec_in *in, uint64_t off) {
	if (off >= in->base && off <= in->base + in->len) {
		in->pos = (uint32_t)(off - in->base);
		return;
	}
	in->base = off;
	in->len = 0;
	in->pos = 0;
}

void din_seek(struct dec_in *in, uint64_t off) {
	in->error = false;
	move(in, off);
}

uint32_t din_need(struct dec_in *in, uint32_t n) {
	uint64_t at = din_tell(in);

	if (n > in->cap)
		n = in->cap;
	if (at >= in->end)
		return 0;
	if (in->end - at < n)
		n = (uint32_t)(in->end - at);
	if (in->len - in->pos >= n)
		return n;
	if (in->error)
		return in->len - in->pos;
	/* Move what is left to the front and fill the rest. */
	uint32_t keep = in->len > in->pos ? in->len - in->pos : 0;
	if (keep)
		memmove(in->buf, in->buf + in->pos, keep);
	in->base = at;
	in->pos = 0;
	in->len = keep;
	uint64_t want = in->cap - keep;
	if (want > in->end - (at + keep))
		want = in->end - (at + keep);
	if (want) {
		ssize_t got = read_at_least(in->rd, in->buf + keep, (size_t)want, n - keep, at + keep);
		if (got < 0)
			in->error = true;
		else
			in->len += (uint32_t)got;
	}
	return in->len < n ? in->len : n;
}

void din_skip(struct dec_in *in, uint64_t n) {
	if (n <= in->len - in->pos)
		in->pos += (uint32_t)n;
	else
		move(in, din_tell(in) + n);
}

size_t dec_pcm_take(struct dec_pcm *p, int16_t *dst, size_t max) {
	while (p->skip && p->pos < p->len) {
		uint32_t k = p->len - p->pos;
		if (k > p->skip)
			k = p->skip;
		p->pos += k;
		p->skip -= k;
	}
	size_t n = p->len - p->pos;
	if (n > max)
		n = max;
	if (p->total) {
		uint64_t left = p->total > p->done ? p->total - p->done : 0;
		if (n > left)
			n = (size_t)left;
	}
	if (n) {
		if (dst)
			memcpy(dst, p->buf + (size_t)p->pos * p->ch, n * p->ch * sizeof(int16_t));
		p->pos += (uint32_t)n;
		p->done += n;
	}
	return n;
}

void dec_seekidx_init(struct dec_seekidx *x, uint32_t stride) {
	x->stride = stride ? stride : 1;
	x->n = 0;
	x->next = 0;
}

void dec_seekidx_add(struct dec_seekidx *x, uint64_t frame, uint64_t off) {
	if (frame < x->next)
		return;
	if (x->n == DEC_SEEKIDX_N) {
		uint32_t j = 0;
		for (uint32_t i = 0; i < x->n; i += 2)
			x->e[j++] = x->e[i];
		x->n = j;
		x->stride *= 2;
	}
	x->e[x->n].frame = frame;
	x->e[x->n].off = off;
	x->n++;
	x->next = frame + x->stride;
}

bool dec_seekidx_find(
        const struct dec_seekidx *x, uint64_t frame, uint64_t *at_frame, uint64_t *at_off) {
	uint32_t lo = 0, hi = x->n;

	while (lo < hi) {
		uint32_t mid = (lo + hi) / 2;
		if (x->e[mid].frame <= frame)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo == 0)
		return false;
	*at_frame = x->e[lo - 1].frame;
	*at_off = x->e[lo - 1].off;
	return true;
}
