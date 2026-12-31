/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <path/path.h>

#include "mediad/index.h"

uint32_t mdx_text_hash(const char *s, uint32_t h) {
	for (; *s; s++) {
		h ^= (uint8_t)*s;
		h *= 16777619u;
	}
	return h;
}

uint32_t mdx_path_hash(const char *s, uint32_t h) {
	for (; *s; s++) {
		h ^= (uint8_t)(*s >= 'A' && *s <= 'Z' ? *s + ('a' - 'A') : *s);
		h *= 16777619u;
	}
	return h;
}

bool mdx_is_open(const struct mdx *x) {
	return x->fd >= 0;
}

void mdx_close(struct mdx *x) {
	if (x->fd >= 0)
		close(x->fd);
	x->fd = -1;
}

static int rd(struct mdx *x, uint64_t off, void *dst, size_t n) {
	if (off > x->file_size || n > x->file_size - off)
		return MDX_ERR_RANGE;
	if (off >= x->cache_off && off + n <= (uint64_t)x->cache_off + x->cache_len) {
		memcpy(dst, x->cache + (off - x->cache_off), n);
		return MDX_OK;
	}
	uint64_t start = off & ~(uint64_t)63;
	if (off - start + n > sizeof(x->cache)) {
		ssize_t got = pread(x->fd, dst, n, (off_t)off);
		return got == (ssize_t)n ? MDX_OK : MDX_ERR_IO;
	}
	size_t want = sizeof(x->cache);
	if (x->file_size - start < want)
		want = (size_t)(x->file_size - start);
	ssize_t got = pread(x->fd, x->cache, want, (off_t)start);
	if (got < 0 || (uint64_t)got < off - start + n) {
		x->cache_len = 0;
		return MDX_ERR_IO;
	}
	x->cache_off = (uint32_t)start;
	x->cache_len = (uint32_t)got;
	memcpy(dst, x->cache + (off - start), n);
	return MDX_OK;
}

static int sec_get(struct mdx *x, enum mdx_section s, uint32_t index, size_t size, void *dst) {
	if ((uint64_t)index * size + size > x->h.sec[s].size)
		return MDX_ERR_RANGE;
	return rd(x, x->h.sec[s].off + (uint64_t)index * size, dst, size);
}

/* clang-format off */
static const uint32_t record_size[MDX_T_COUNT] = {
        sizeof(struct mdx_track),
        sizeof(struct mdx_artist),
        sizeof(struct mdx_album),
        sizeof(struct mdx_genre),
        sizeof(struct mdx_folder),
        sizeof(struct mdx_playlist),
};
/* clang-format on */

int mdx_open(struct mdx *x, const char *path) {
	struct stat st;
	uint8_t last;
	int i;

	memset(x, 0, sizeof(*x));
	x->fd = open(path, O_RDONLY);
	if (x->fd < 0)
		return MDX_ERR_IO;
	if (fstat(x->fd, &st) != 0 || (uint64_t)st.st_size < sizeof(x->h) ||
	        pread(x->fd, &x->h, sizeof(x->h), 0) != (ssize_t)sizeof(x->h))
		goto bad;
	x->file_size = (uint64_t)st.st_size;
	if (memcmp(x->h.magic, MDX_MAGIC, sizeof(MDX_MAGIC)) != 0 || x->h.version != MDX_VERSION ||
	        x->h.header_size != sizeof(x->h))
		goto bad;
	for (i = 0; i < MDX_S_COUNT; i++) {
		if ((x->h.sec[i].off & 3) || x->h.sec[i].off < sizeof(x->h) ||
		        x->h.sec[i].off > x->file_size || x->h.sec[i].size > x->file_size - x->h.sec[i].off)
			goto bad;
	}
	for (i = 0; i < MDX_T_COUNT; i++) {
		if ((uint64_t)x->h.count[i] * record_size[i] != x->h.sec[MDX_S_TRACKS + i].size)
			goto bad;
	}
	uint32_t buckets = x->h.sec[MDX_S_PATH_HASH].size / 4;
	if ((buckets & (buckets - 1)) || (x->h.count[MDX_T_TRACKS] && buckets == 0))
		goto bad;
	if (x->h.sec[MDX_S_STRINGS].size == 0 ||
	        rd(x, x->h.sec[MDX_S_STRINGS].off + x->h.sec[MDX_S_STRINGS].size - 1, &last, 1) ||
	        last != 0)
		goto bad;
	return MDX_OK;
bad:
	mdx_close(x);
	return MDX_ERR_FORMAT;
}

uint32_t mdx_count(const struct mdx *x, enum mdx_table table) {
	return x->fd >= 0 && table < MDX_T_COUNT ? x->h.count[table] : 0;
}

/* Section and range of a view. */
static bool view_range(struct mdx *x, enum mdx_view view, uint32_t parent, enum mdx_section *s,
        uint32_t *first, uint32_t *count) {
	static const enum mdx_section top[] = {MDX_S_V_SONGS, MDX_S_V_ARTISTS, MDX_S_V_ALBUMS,
	        MDX_S_V_GENRES, MDX_S_V_FOLDERS, MDX_S_V_PLAYLISTS};

	if (x->fd < 0)
		return false;
	if (view <= MDX_V_PLAYLISTS) {
		*s = top[view];
		*first = 0;
		*count = x->h.sec[*s].size / 4;
		return true;
	}
	switch (view) {
		case MDX_V_ARTIST_ALBUMS: {
			struct mdx_artist a;
			*s = MDX_S_ARTIST_ALBUMS;
			if (mdx_artist(x, parent, &a) != MDX_OK)
				return false;
			*first = a.first;
			*count = a.count;
			break;
		}
		case MDX_V_ALBUM_TRACKS: {
			struct mdx_album a;
			*s = MDX_S_ALBUM_TRACKS;
			if (mdx_album(x, parent, &a) != MDX_OK)
				return false;
			*first = a.first;
			*count = a.count;
			break;
		}
		case MDX_V_GENRE_TRACKS: {
			struct mdx_genre g;
			*s = MDX_S_GENRE_TRACKS;
			if (mdx_genre(x, parent, &g) != MDX_OK)
				return false;
			*first = g.first;
			*count = g.count;
			break;
		}
		case MDX_V_FOLDER_TRACKS: {
			struct mdx_folder f;
			*s = MDX_S_FOLDER_TRACKS;
			if (mdx_folder(x, parent, &f) != MDX_OK)
				return false;
			*first = f.first;
			*count = f.count;
			break;
		}
		default:
			return false;
	}
	uint32_t len = x->h.sec[*s].size / 4;
	return *first <= len && *count <= len - *first;
}

uint32_t mdx_view_count(struct mdx *x, enum mdx_view view, uint32_t parent) {
	enum mdx_section s;
	uint32_t first, count;

	return view_range(x, view, parent, &s, &first, &count) ? count : 0;
}

uint32_t mdx_view_page(struct mdx *x, enum mdx_view view, uint32_t parent, uint32_t offset,
        uint32_t n, uint32_t *ids) {
	enum mdx_section s;
	uint32_t first, count;

	if (!view_range(x, view, parent, &s, &first, &count) || offset >= count)
		return 0;
	if (n > count - offset)
		n = count - offset;
	if (rd(x, x->h.sec[s].off + ((uint64_t)first + offset) * 4, ids, (size_t)n * 4) != MDX_OK)
		return 0;
	return n;
}

uint32_t mdx_view_find(struct mdx *x, enum mdx_view view, uint32_t parent, uint32_t id) {
	uint32_t buf[64], pos = 0, n;

	while ((n = mdx_view_page(x, view, parent, pos, 64, buf)) > 0) {
		for (uint32_t i = 0; i < n; i++) {
			if (buf[i] == id)
				return pos + i;
		}
		pos += n;
	}
	return MDX_NONE;
}

int mdx_track(struct mdx *x, uint32_t id, struct mdx_track *out) {
	return sec_get(x, MDX_S_TRACKS, id, sizeof(*out), out);
}

int mdx_artist(struct mdx *x, uint32_t id, struct mdx_artist *out) {
	return sec_get(x, MDX_S_ARTISTS, id, sizeof(*out), out);
}

int mdx_album(struct mdx *x, uint32_t id, struct mdx_album *out) {
	return sec_get(x, MDX_S_ALBUMS, id, sizeof(*out), out);
}

int mdx_genre(struct mdx *x, uint32_t id, struct mdx_genre *out) {
	return sec_get(x, MDX_S_GENRES, id, sizeof(*out), out);
}

int mdx_folder(struct mdx *x, uint32_t id, struct mdx_folder *out) {
	return sec_get(x, MDX_S_FOLDERS, id, sizeof(*out), out);
}

int mdx_playlist(struct mdx *x, uint32_t id, struct mdx_playlist *out) {
	return sec_get(x, MDX_S_PLAYLISTS, id, sizeof(*out), out);
}

int mdx_video(struct mdx *x, uint32_t i, struct mdx_video *out) {
	return sec_get(x, MDX_S_VIDEOS, i, sizeof(*out), out);
}

int mdx_string(struct mdx *x, uint32_t off, char *buf, size_t cap) {
	uint32_t size = x->h.sec[MDX_S_STRINGS].size;
	size_t len = 0;

	if (cap == 0)
		return -1;
	buf[0] = '\0';
	if (x->fd < 0 || off >= size)
		return -1;
	while (len + 1 < cap) {
		size_t k = cap - 1 - len < 64 ? cap - 1 - len : 64;
		if (k > size - off - len)
			k = size - off - len;
		if (k == 0 || rd(x, x->h.sec[MDX_S_STRINGS].off + off + len, buf + len, k) != MDX_OK)
			break;
		void *nul = memchr(buf + len, 0, k);
		if (nul)
			return (int)((char *)nul - buf);
		len += k;
	}
	/* Truncated: cut on a code-point boundary. */
	while (len > 0 && ((uint8_t)buf[len - 1] & 0xC0) == 0x80)
		len--;
	if (len > 0 && ((uint8_t)buf[len - 1] & 0x80))
		len--;
	buf[len] = '\0';
	return (int)len;
}

int mdx_track_path(struct mdx *x, uint32_t id, char *buf, size_t cap) {
	struct mdx_track t;
	struct mdx_folder f;
	int n, m;

	if (mdx_track(x, id, &t) != MDX_OK || mdx_folder(x, t.folder, &f) != MDX_OK)
		return -1;
	n = mdx_string(x, f.path, buf, cap);
	if (n < 0 || (size_t)n + 2 >= cap)
		return -1;
	buf[n++] = '/';
	m = mdx_string(x, t.name, buf + n, cap - (size_t)n);
	if (m <= 0)
		return -1;
	return n + m;
}

int mdx_find_path(struct mdx *x, const char *path, uint32_t *id) {
	uint32_t buckets = x->h.sec[MDX_S_PATH_HASH].size / 4;
	uint32_t h, i, v;
	char buf[MDX_PATH_MAX];

	if (x->fd < 0 || buckets == 0)
		return MDX_ERR_RANGE;
	h = mdx_path_hash(path, MDX_HASH_INIT);
	for (i = 0; i < buckets; i++) {
		if (sec_get(x, MDX_S_PATH_HASH, (h + i) & (buckets - 1), 4, &v) != MDX_OK || v == 0)
			return MDX_ERR_RANGE;
		if (mdx_track_path(x, v - 1, buf, sizeof(buf)) > 0 && path_same(buf, path)) {
			*id = v - 1;
			return MDX_OK;
		}
	}
	return MDX_ERR_RANGE;
}
