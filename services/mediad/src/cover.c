/* SPDX-License-Identifier: MIT */
/* The picture of a song: in its tags, or a file of the usual names beside it. */
#include <fcntl.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "internal.h"

static const char *const names[MD_COVER_NAMES] = {"cover.jpg", "folder.jpg", "front.jpg",
        "albumart.jpg", "cover.jpeg", "folder.jpeg", "cover.png", "folder.png", "front.png"};

int md_cover_rank(const char *name) {
	int i = 0;

	while (i < MD_COVER_NAMES && strcasecmp(name, names[i]))
		i++;
	return i;
}

ssize_t md_fd_pread(void *ctx, void *buf, size_t n, uint64_t off) {
	return pread(*(int *)ctx, buf, n, (off_t)off);
}

static ssize_t song_pread(void *ctx, void *buf, size_t n, uint64_t off) {
	struct md_cover *c = ctx;
	ssize_t got = pread(c->fd, buf, n, (off_t)off);

	if (got < 0)
		c->io_error = true;
	return got;
}

static long cover_read(void *ctx, void *buf, size_t n) {
	struct md_cover *c = ctx;

	if (c->tagged)
		return (long)tags_picture_read(&c->ps, buf, n);
	if (n > c->left)
		n = c->left;
	ssize_t k = read(c->fd, buf, n);
	if (k > 0)
		c->left -= (uint32_t)k;
	return (long)k;
}

static void cover_rewind(struct md_cover *c) {
	if (c->tagged) {
		tags_picture_open(&c->ps, &c->io, &c->pic);
	} else {
		lseek(c->fd, 0, SEEK_SET);
		c->left = c->size;
	}
}

bool md_cover_open(struct md_cover *c, const char *path, const struct tags_picture *pic) {
	struct stat st;
	uint8_t head[8];

	memset(c, 0, sizeof(*c));
	c->fd = open(path, O_RDONLY);
	if (c->fd < 0)
		return false;
	bool ok = fstat(c->fd, &st) == 0;
	if (ok && pic) {
		c->tagged = true;
		c->pic = *pic;
		c->io = (struct tags_io){song_pread, c, (uint64_t)st.st_size};
		c->mime = pic->mime;
		c->size = pic->length;
	} else if (ok) {
		c->size = (uint64_t)st.st_size <= UINT32_MAX ? (uint32_t)st.st_size : 0;
		ok = pread(c->fd, head, sizeof(head), 0) == (ssize_t)sizeof(head);
		c->mime = ok && head[0] == 0xFF && head[1] == 0xD8 ? TAGS_MIME_JPEG
		          : ok && !memcmp(head, "\x89PNG", 4)      ? TAGS_MIME_PNG
		                                                   : TAGS_MIME_OTHER;
		ok = c->mime != TAGS_MIME_OTHER;
	}
	if (!ok)
		close(c->fd);
	return ok;
}

uint32_t md_cover_key(struct md_cover *c) {
	uint8_t buf[512];
	uint32_t h = MDX_HASH_INIT;
	long n;

	cover_rewind(c);
	while ((n = cover_read(c, buf, sizeof(buf))) > 0)
		h = md_fnv(h, buf, (size_t)n);
	c->retry = n < 0 && c->io_error;
	return n < 0 ? 0 : h ? h : 1;
}

int md_cover_decode(struct md_cover *c, const struct md_thumb_cfg *cfg, uint16_t *out) {
	cover_rewind(c);
	int ret = md_thumb_decode(cfg, c->mime, c->size, cover_read, c, out);
	c->retry = ret == MDT_ERR_NOMEM || (ret != MDT_OK && c->io_error);
	return ret;
}

void md_cover_close(struct md_cover *c) {
	close(c->fd);
}
