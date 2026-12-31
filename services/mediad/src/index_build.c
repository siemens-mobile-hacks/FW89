/* SPDX-License-Identifier: MIT */
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "internal.h"
#include "safefile/safefile.h"
#include "text/text.h"

#define POOL_CHUNK  16384u
#define TRACK_BLOCK 256u

struct pool {
	char **chunk;
	uint32_t n, cap, used;
};

struct arr {
	void *v;
	uint32_t n, cap;
	uint32_t size;
};

struct dict {
	uint32_t *slot; /* id + 1, 0 = empty */
	uint32_t cap, n;
};

struct mdxb {
	uint32_t max_tracks;
	struct pool pool;
	struct mdx_track **blk;
	uint32_t n_tracks, n_blk;
	struct arr artists, albums, genres, folders, playlists, videos;
	struct dict d_artists, d_albums, d_genres, d_folders;
	uint32_t *covers;
	uint32_t n_covers;
	bool no_memory; /* an add failed: records may lack their strings */
};

static const char *S(const struct mdxb *b, uint32_t off) {
	return b->pool.chunk[off / POOL_CHUNK] + off % POOL_CHUNK;
}

static uint32_t pool_add(struct pool *p, const char *s) {
	size_t len = strlen(s) + 1;

	if (len == 1)
		return 0;
	if (len > POOL_CHUNK)
		return MDX_NONE;
	if (p->used + len > POOL_CHUNK) {
		if (p->n == p->cap) {
			uint32_t cap = p->cap ? p->cap * 2 : 16;
			char **c = md_realloc(p->chunk, cap * sizeof(*c));
			if (!c)
				return MDX_NONE;
			p->chunk = c;
			p->cap = cap;
		}
		p->chunk[p->n] = md_calloc(1, POOL_CHUNK);
		if (!p->chunk[p->n])
			return MDX_NONE;
		p->n++;
		p->used = 0;
	}
	uint32_t off = (p->n - 1) * POOL_CHUNK + p->used;
	memcpy(p->chunk[p->n - 1] + p->used, s, len);
	p->used += (uint32_t)len;
	return off;
}

static void *arr_push(struct arr *a) {
	if (a->n == a->cap) {
		uint32_t cap = a->cap ? a->cap * 2 : 16;
		void *v = md_realloc(a->v, (size_t)cap * a->size);
		if (!v)
			return NULL;
		a->v = v;
		a->cap = cap;
	}
	void *e = (char *)a->v + (size_t)a->n * a->size;
	memset(e, 0, a->size);
	a->n++;
	return e;
}

#define AT(a, type, i) (&((type *)(a).v)[i])

static struct mdx_track *T(const struct mdxb *b, uint32_t id) {
	return &b->blk[id / TRACK_BLOCK][id % TRACK_BLOCK];
}

/* Dictionaries from names to ids. */

typedef bool (*dict_eq)(const struct mdxb *b, uint32_t id, const void *key);
typedef uint32_t (*dict_hash)(const struct mdxb *b, uint32_t id);

static uint32_t dict_find(
        const struct dict *d, uint32_t h, dict_eq eq, const struct mdxb *b, const void *key) {
	if (!d->cap)
		return MDX_NONE;
	for (uint32_t i = 0; i < d->cap; i++) {
		uint32_t v = d->slot[(h + i) & (d->cap - 1)];
		if (v == 0)
			return MDX_NONE;
		if (eq(b, v - 1, key))
			return v - 1;
	}
	return MDX_NONE;
}

static int dict_insert(
        struct dict *d, uint32_t h, uint32_t id, dict_hash rehash, const struct mdxb *b) {
	if ((d->n + 1) * 4 > d->cap * 3) {
		uint32_t cap = d->cap ? d->cap * 2 : 64;
		uint32_t *slot = md_calloc(cap, sizeof(*slot));
		if (!slot)
			return -1;
		for (uint32_t i = 0; i < d->cap; i++) {
			uint32_t v = d->slot[i];
			if (v) {
				uint32_t k = rehash(b, v - 1);
				while (slot[k & (cap - 1)])
					k++;
				slot[k & (cap - 1)] = v;
			}
		}
		md_free(d->slot);
		d->slot = slot;
		d->cap = cap;
	}
	while (d->slot[h & (d->cap - 1)])
		h++;
	d->slot[h & (d->cap - 1)] = id + 1;
	d->n++;
	return 0;
}

static uint32_t hstr(const char *s) {
	return mdx_text_hash(s, MDX_HASH_INIT);
}

static bool eq_artist(const struct mdxb *b, uint32_t id, const void *key) {
	return strcmp(S(b, AT(b->artists, struct mdx_artist, id)->name), key) == 0;
}
static uint32_t h_artist(const struct mdxb *b, uint32_t id) {
	return hstr(S(b, AT(b->artists, struct mdx_artist, id)->name));
}
static bool eq_genre(const struct mdxb *b, uint32_t id, const void *key) {
	return strcmp(S(b, AT(b->genres, struct mdx_genre, id)->name), key) == 0;
}
static uint32_t h_genre(const struct mdxb *b, uint32_t id) {
	return hstr(S(b, AT(b->genres, struct mdx_genre, id)->name));
}
static bool eq_folder(const struct mdxb *b, uint32_t id, const void *key) {
	return strcmp(S(b, AT(b->folders, struct mdx_folder, id)->path), key) == 0;
}
static uint32_t h_folder(const struct mdxb *b, uint32_t id) {
	return hstr(S(b, AT(b->folders, struct mdx_folder, id)->path));
}

struct album_key {
	const char *name;
	uint32_t artist;
};

static uint32_t h_album_key(const char *name, uint32_t artist) {
	return hstr(name) ^ (artist * 0x9E3779B1u);
}
static bool eq_album(const struct mdxb *b, uint32_t id, const void *key) {
	const struct album_key *k = key;
	const struct mdx_album *a = AT(b->albums, struct mdx_album, id);
	return a->artist == k->artist && strcmp(S(b, a->name), k->name) == 0;
}
static uint32_t h_album(const struct mdxb *b, uint32_t id) {
	const struct mdx_album *a = AT(b->albums, struct mdx_album, id);
	return h_album_key(S(b, a->name), a->artist);
}

static uint32_t intern_artist(struct mdxb *b, const char *name) {
	uint32_t h, id;

	if (!name[0])
		return 0;
	h = hstr(name);
	id = dict_find(&b->d_artists, h, eq_artist, b, name);
	if (id != MDX_NONE)
		return id;
	struct mdx_artist *a = arr_push(&b->artists);
	if (!a)
		return MDX_NONE;
	a->name = pool_add(&b->pool, name);
	id = b->artists.n - 1;
	if (a->name == MDX_NONE || dict_insert(&b->d_artists, h, id, h_artist, b))
		return MDX_NONE;
	return id;
}

static uint32_t intern_genre(struct mdxb *b, const char *name) {
	uint32_t h, id;

	if (!name[0])
		return 0;
	h = hstr(name);
	id = dict_find(&b->d_genres, h, eq_genre, b, name);
	if (id != MDX_NONE)
		return id;
	struct mdx_genre *g = arr_push(&b->genres);
	if (!g)
		return MDX_NONE;
	g->name = pool_add(&b->pool, name);
	id = b->genres.n - 1;
	if (g->name == MDX_NONE || dict_insert(&b->d_genres, h, id, h_genre, b))
		return MDX_NONE;
	return id;
}

static uint32_t intern_folder(struct mdxb *b, const char *path) {
	uint32_t h = hstr(path), id;

	id = dict_find(&b->d_folders, h, eq_folder, b, path);
	if (id != MDX_NONE)
		return id;
	struct mdx_folder *f = arr_push(&b->folders);
	if (!f)
		return MDX_NONE;
	f->path = pool_add(&b->pool, path);
	id = b->folders.n - 1;
	if (f->path == MDX_NONE || dict_insert(&b->d_folders, h, id, h_folder, b))
		return MDX_NONE;
	return id;
}

static uint32_t intern_album(struct mdxb *b, const char *name, uint32_t artist) {
	struct album_key k = {name, artist};
	uint32_t h = h_album_key(name, artist), id;

	id = dict_find(&b->d_albums, h, eq_album, b, &k);
	if (id != MDX_NONE)
		return id;
	struct mdx_album *a = arr_push(&b->albums);
	if (!a)
		return MDX_NONE;
	a->name = pool_add(&b->pool, name);
	a->artist = artist;
	id = b->albums.n - 1;
	if (a->name == MDX_NONE || dict_insert(&b->d_albums, h, id, h_album, b))
		return MDX_NONE;
	return id;
}

struct mdxb *mdxb_new(uint32_t max_tracks) {
	struct mdxb *b = md_calloc(1, sizeof(*b));

	if (!b)
		return NULL;
	b->max_tracks = max_tracks;
	b->pool.used = POOL_CHUNK;
	b->artists.size = sizeof(struct mdx_artist);
	b->albums.size = sizeof(struct mdx_album);
	b->genres.size = sizeof(struct mdx_genre);
	b->folders.size = sizeof(struct mdx_folder);
	b->playlists.size = sizeof(struct mdx_playlist);
	b->videos.size = sizeof(struct mdx_video);
	/* Offset 0 is "", and id 0 of artists, albums and genres is "unknown". */
	if (pool_add(&b->pool, "x") != 0 || !arr_push(&b->artists) || !arr_push(&b->albums) ||
	        !arr_push(&b->genres)) {
		mdxb_free(b);
		return NULL;
	}
	b->pool.chunk[0][0] = '\0';
	return b;
}

void mdxb_free(struct mdxb *b) {
	if (!b)
		return;
	for (uint32_t i = 0; i < b->pool.n; i++)
		md_free(b->pool.chunk[i]);
	md_free(b->pool.chunk);
	for (uint32_t i = 0; i < b->n_blk; i++)
		md_free(b->blk[i]);
	md_free(b->blk);
	md_free(b->artists.v);
	md_free(b->albums.v);
	md_free(b->genres.v);
	md_free(b->folders.v);
	md_free(b->playlists.v);
	md_free(b->videos.v);
	md_free(b->d_artists.slot);
	md_free(b->d_albums.slot);
	md_free(b->d_genres.slot);
	md_free(b->d_folders.slot);
	md_free(b->covers);
	md_free(b);
}

uint32_t mdxb_tracks(const struct mdxb *b) {
	return b->n_tracks;
}

static struct mdx_track *new_track(struct mdxb *b) {
	if (b->n_tracks % TRACK_BLOCK == 0) {
		uint32_t k = b->n_tracks / TRACK_BLOCK;
		if (k == b->n_blk) {
			struct mdx_track **blk = md_realloc(b->blk, (k + 16) * sizeof(*blk));
			if (!blk)
				return NULL;
			b->blk = blk;
			memset(blk + k, 0, 16 * sizeof(*blk));
			b->n_blk = k + 16;
		}
		if (!b->blk[k]) {
			b->blk[k] = md_alloc(TRACK_BLOCK * sizeof(struct mdx_track));
			if (!b->blk[k])
				return NULL;
		}
	}
	struct mdx_track *t = T(b, b->n_tracks);
	memset(t, 0, sizeof(*t));
	return t;
}

static int add(struct mdxb *b, const struct mdxb_entry *e) {
	char stem[256];
	struct mdx_track *t;
	uint32_t artist, aa, album, genre, folder;
	uint16_t flags = e->flags;
	const char *title = e->title;

	if (!title[0]) {
		size_t n = strlen(e->name);
		const char *dot = strrchr(e->name, '.');
		if (dot && dot != e->name)
			n = (size_t)(dot - e->name);
		if (n >= sizeof(stem))
			n = sizeof(stem) - 1;
		memcpy(stem, e->name, n);
		stem[n] = '\0';
		title = stem;
		flags |= MDX_TF_TITLE_FROM_NAME;
	}
	folder = intern_folder(b, e->folder);
	artist = intern_artist(b, e->artist);
	aa = e->album_artist[0] ? intern_artist(b, e->album_artist) : artist;
	genre = intern_genre(b, e->genre);
	if (folder == MDX_NONE || artist == MDX_NONE || aa == MDX_NONE || genre == MDX_NONE)
		return -1;
	album = e->album[0] ? intern_album(b, e->album, aa) : 0;
	if (album == MDX_NONE || !(t = new_track(b)))
		return -1;
	t->title = pool_add(&b->pool, title);
	t->name = pool_add(&b->pool, e->name);
	if (t->title == MDX_NONE || t->name == MDX_NONE)
		return -1;
	t->folder = folder;
	t->artist = artist;
	t->album = album;
	t->genre = genre;
	t->size = e->size;
	t->mtime = e->mtime;
	t->duration_ms = e->duration_ms;
	t->cover = e->cover;
	t->year = e->year;
	t->bitrate_kbps = e->bitrate_kbps;
	t->track_no = e->track_no;
	t->disc_no = e->disc_no;
	t->format = e->format;
	t->flags = flags;
	t->tag_types = e->tag_types;
	b->n_tracks++;

	AT(b->artists, struct mdx_artist, artist)->tracks++;
	struct mdx_album *al = AT(b->albums, struct mdx_album, album);
	al->count++;
	al->duration_ms += e->duration_ms;
	if (!al->year && e->year)
		al->year = e->year;
	if (!al->cover && e->cover)
		al->cover = e->cover;
	AT(b->genres, struct mdx_genre, genre)->count++;
	AT(b->folders, struct mdx_folder, folder)->count++;
	return 0;
}

int mdxb_add(struct mdxb *b, const struct mdxb_entry *e) {
	if (b->no_memory || b->n_tracks >= b->max_tracks)
		return -1;
	b->no_memory = add(b, e) < 0;
	return b->no_memory ? -1 : 0;
}

bool mdxb_out_of_memory(const struct mdxb *b) {
	return b->no_memory;
}

int mdxb_add_playlist(struct mdxb *b, const char *folder, const char *name) {
	char buf[MDX_PATH_MAX], stem[256];
	struct mdx_playlist *p;
	size_t n = strlen(name);
	const char *dot = strrchr(name, '.');

	if (b->no_memory || strlen(folder) + 1 + n >= sizeof(buf))
		return -1;
	strcpy(buf, folder);
	strcat(buf, "/");
	strcat(buf, name);
	if (dot && dot != name)
		n = (size_t)(dot - name);
	if (n >= sizeof(stem))
		n = sizeof(stem) - 1;
	memcpy(stem, name, n);
	stem[n] = '\0';
	if ((p = arr_push(&b->playlists)) != NULL) {
		p->path = pool_add(&b->pool, buf);
		p->name = pool_add(&b->pool, stem);
	}
	b->no_memory = !p || p->path == MDX_NONE || p->name == MDX_NONE;
	return b->no_memory ? -1 : 0;
}

int mdxb_add_video(struct mdxb *b, const struct mdx_video *v) {
	struct mdx_video *e = b->no_memory ? NULL : arr_push(&b->videos);

	if (e)
		*e = *v;
	b->no_memory = !e;
	return e ? 0 : -1;
}

/* Sorting: a heap sort of ids with a comparator that sees the builder. Comparators end in
 * an id comparison, so the order is total. */

typedef int (*cmp_fn)(const struct mdxb *b, uint32_t x, uint32_t y);

static void sift(uint32_t *v, size_t root, size_t end, cmp_fn cmp, const struct mdxb *b) {
	for (;;) {
		size_t child = 2 * root + 1, top = root;
		if (child > end)
			return;
		if (cmp(b, v[top], v[child]) < 0)
			top = child;
		if (child + 1 <= end && cmp(b, v[top], v[child + 1]) < 0)
			top = child + 1;
		if (top == root)
			return;
		uint32_t t = v[root];
		v[root] = v[top];
		v[top] = t;
		root = top;
	}
}

static void sort_ids(uint32_t *v, size_t n, cmp_fn cmp, const struct mdxb *b) {
	if (n < 2)
		return;
	for (size_t s = (n - 2) / 2 + 1; s-- > 0;)
		sift(v, s, n - 1, cmp, b);
	for (size_t end = n - 1; end > 0; end--) {
		uint32_t t = v[0];
		v[0] = v[end];
		v[end] = t;
		sift(v, 0, end - 1, cmp, b);
	}
}

static int cmp_u32(uint32_t x, uint32_t y) {
	return x < y ? -1 : x > y;
}

/* Strings, with the empty one last. */
static int cmp_s(const struct mdxb *b, uint32_t x, uint32_t y) {
	if (x == y)
		return 0;
	const char *p = S(b, x), *q = S(b, y);
	if (!*p || !*q)
		return *p ? -1 : *q ? 1 : 0;
	return tx_collate(p, q);
}

static uint32_t artist_name(const struct mdxb *b, uint32_t id) {
	return AT(b->artists, struct mdx_artist, id)->name;
}
static uint32_t album_name(const struct mdxb *b, uint32_t id) {
	return AT(b->albums, struct mdx_album, id)->name;
}

static int cmp_title(const struct mdxb *b, uint32_t x, uint32_t y) {
	const struct mdx_track *p = T(b, x), *q = T(b, y);
	int c = cmp_s(b, p->title, q->title);
	if (!c)
		c = cmp_s(b, artist_name(b, p->artist), artist_name(b, q->artist));
	if (!c)
		c = cmp_s(b, album_name(b, p->album), album_name(b, q->album));
	return c ? c : cmp_u32(x, y);
}

/* Track number 0 (none) after the numbered ones. */
static int cmp_disc_track(const struct mdx_track *p, const struct mdx_track *q) {
	if (p->disc_no != q->disc_no)
		return p->disc_no < q->disc_no ? -1 : 1;
	if (p->track_no != q->track_no) {
		if (!p->track_no || !q->track_no)
			return p->track_no ? -1 : 1;
		return p->track_no < q->track_no ? -1 : 1;
	}
	return 0;
}

static int cmp_album_track(const struct mdxb *b, uint32_t x, uint32_t y) {
	const struct mdx_track *p = T(b, x), *q = T(b, y);
	int c = cmp_u32(p->album, q->album);
	if (!c)
		c = cmp_disc_track(p, q);
	if (!c)
		c = cmp_s(b, p->title, q->title);
	return c ? c : cmp_u32(x, y);
}

static int cmp_genre_track(const struct mdxb *b, uint32_t x, uint32_t y) {
	const struct mdx_track *p = T(b, x), *q = T(b, y);
	int c = cmp_u32(p->genre, q->genre);
	if (!c)
		c = cmp_s(b, artist_name(b, p->artist), artist_name(b, q->artist));
	if (!c)
		c = cmp_s(b, album_name(b, p->album), album_name(b, q->album));
	if (!c)
		c = cmp_disc_track(p, q);
	if (!c)
		c = cmp_s(b, p->title, q->title);
	return c ? c : cmp_u32(x, y);
}

static int cmp_folder_track(const struct mdxb *b, uint32_t x, uint32_t y) {
	const struct mdx_track *p = T(b, x), *q = T(b, y);
	int c = cmp_u32(p->folder, q->folder);
	if (!c)
		c = cmp_s(b, p->name, q->name);
	return c ? c : cmp_u32(x, y);
}

static int cmp_artist_album_pair(const struct mdxb *b, uint32_t x, uint32_t y) {
	const struct mdx_track *p = T(b, x), *q = T(b, y);
	int c = cmp_u32(p->artist, q->artist);
	if (!c)
		c = cmp_u32(p->album, q->album);
	return c ? c : cmp_u32(x, y);
}

static int cmp_album_by_year(const struct mdxb *b, uint32_t x, uint32_t y) {
	const struct mdx_album *p = AT(b->albums, struct mdx_album, x);
	const struct mdx_album *q = AT(b->albums, struct mdx_album, y);
	if (p->year != q->year && p->year && q->year)
		return p->year < q->year ? -1 : 1;
	if (p->year != q->year)
		return p->year ? -1 : 1;
	int c = cmp_s(b, p->name, q->name);
	return c ? c : cmp_u32(x, y);
}

static int cmp_artist(const struct mdxb *b, uint32_t x, uint32_t y) {
	int c = cmp_s(b, artist_name(b, x), artist_name(b, y));
	return c ? c : cmp_u32(x, y);
}

static int cmp_album(const struct mdxb *b, uint32_t x, uint32_t y) {
	const struct mdx_album *p = AT(b->albums, struct mdx_album, x);
	const struct mdx_album *q = AT(b->albums, struct mdx_album, y);
	int c = cmp_s(b, p->name, q->name);
	if (!c)
		c = cmp_s(b, artist_name(b, p->artist), artist_name(b, q->artist));
	return c ? c : cmp_u32(x, y);
}

static int cmp_genre(const struct mdxb *b, uint32_t x, uint32_t y) {
	int c = cmp_s(
	        b, AT(b->genres, struct mdx_genre, x)->name, AT(b->genres, struct mdx_genre, y)->name);
	return c ? c : cmp_u32(x, y);
}

static int cmp_folder(const struct mdxb *b, uint32_t x, uint32_t y) {
	int c = cmp_s(b, AT(b->folders, struct mdx_folder, x)->path,
	        AT(b->folders, struct mdx_folder, y)->path);
	return c ? c : cmp_u32(x, y);
}

static int cmp_playlist(const struct mdxb *b, uint32_t x, uint32_t y) {
	int c = cmp_s(b, AT(b->playlists, struct mdx_playlist, x)->name,
	        AT(b->playlists, struct mdx_playlist, y)->name);
	return c ? c : cmp_u32(x, y);
}

static int cmp_raw(const struct mdxb *b, uint32_t x, uint32_t y) {
	(void)b;
	return cmp_u32(x, y);
}

/* Buffered output */

struct wr {
	int fd;
	uint32_t pos;
	bool err;
	uint32_t n;
	uint8_t buf[4096];
};

static void wr_flush(struct wr *w) {
	size_t done = 0;

	while (done < w->n && !w->err) {
		ssize_t k = write(w->fd, w->buf + done, w->n - done);
		if (k <= 0)
			w->err = true;
		else
			done += (size_t)k;
	}
	w->n = 0;
}

static void wr(struct wr *w, const void *data, size_t n) {
	const uint8_t *p = data;

	if ((uint64_t)w->pos + n > UINT32_MAX)
		w->err = true;
	while (n > 0 && !w->err) {
		size_t k = sizeof(w->buf) - w->n < n ? sizeof(w->buf) - w->n : n;
		memcpy(w->buf + w->n, p, k);
		w->n += (uint32_t)k;
		w->pos += (uint32_t)k;
		p += k;
		n -= k;
		if (w->n == sizeof(w->buf))
			wr_flush(w);
	}
}

static void section(
        struct wr *w, struct mdx_header *h, enum mdx_section s, const void *data, size_t n) {
	static const uint8_t zero[4];

	wr(w, zero, (4 - (w->pos & 3)) & 3);
	h->sec[s].off = w->pos;
	h->sec[s].size = (uint32_t)n;
	wr(w, data, n);
}

/* Sorts ids 0..n-1 of a grouped view and sets each group's first and count. */
static void grouped(struct mdxb *b, uint32_t *v, cmp_fn cmp,
        uint32_t (*group)(const struct mdx_track *), struct arr *groups, size_t first_off) {
	uint32_t i;

	for (i = 0; i < b->n_tracks; i++)
		v[i] = i;
	sort_ids(v, b->n_tracks, cmp, b);
	for (i = 0; i < b->n_tracks; i++) {
		uint32_t g = group(T(b, v[i]));
		uint32_t *fc = (uint32_t *)((char *)groups->v + (size_t)g * groups->size + first_off);
		if (i == 0 || group(T(b, v[i - 1])) != g) {
			fc[0] = i;
			fc[1] = 0;
		}
		fc[1]++;
	}
}

static uint32_t g_album(const struct mdx_track *t) {
	return t->album;
}
static uint32_t g_genre(const struct mdx_track *t) {
	return t->genre;
}
static uint32_t g_folder(const struct mdx_track *t) {
	return t->folder;
}

/* Ids of a table, filtered and sorted. */
static uint32_t top_view(
        struct mdxb *b, uint32_t *v, const struct arr *a, size_t count_off, cmp_fn cmp) {
	uint32_t n = 0;

	for (uint32_t i = 0; i < a->n; i++) {
		if (count_off == SIZE_MAX ||
		        *(const uint32_t *)((const char *)a->v + (size_t)i * a->size + count_off))
			v[n++] = i;
	}
	sort_ids(v, n, cmp, b);
	return n;
}

/* Resolve the queue before safefile unlinks the old index. On sieffs even an open
 * descriptor cannot read a deleted file. Use the path hash we are about to write. */
static int remap_queue(const struct mdxb *b, const uint32_t *table, uint32_t buckets,
        struct mdxb_remap *r) {
	char path[MDX_PATH_MAX];
	for (uint32_t i = 0; i < r->count; i++) {
		r->ids[i] = mediad_is_file(r->items[i]) ? r->items[i] : MDX_NONE;
		if (r->ids[i] != MDX_NONE || !buckets)
			continue;
		if (mdx_track_path(r->old, r->items[i], path, sizeof(path)) <= 0)
			return -1;
		uint32_t h = mdx_path_hash(path, MDX_HASH_INIT);
		const char *name = strrchr(path, '/');
		if (!name)
			return -1;
		path[name - path] = 0;
		for (uint32_t j = 0; j < buckets; j++) {
			uint32_t v = table[(h + j) & (buckets - 1)];
			if (!v)
				break;
			const struct mdx_track *t = T(b, v - 1);
			const struct mdx_folder *folder = AT(b->folders, struct mdx_folder, t->folder);
			if (!strcmp(S(b, folder->path), path) && !strcmp(S(b, t->name), name + 1)) {
				r->ids[i] = v - 1;
				break;
			}
		}
	}
	return 0;
}

int mdxb_write(struct mdxb *b, const char *path, uint32_t generation, struct mdxb_remap *remap) {
	struct mdx_header h;
	struct wr *w;
	uint32_t n = b->n_tracks, *v, *out, i, k;
	uint32_t maxn = n;
	struct safefile f = {.fd = -1};
	int ret = -1;

	if (b->no_memory)
		return -1;
	if (b->artists.n > maxn)
		maxn = b->artists.n;
	if (b->albums.n > maxn)
		maxn = b->albums.n;
	if (b->folders.n > maxn)
		maxn = b->folders.n;
	if (b->playlists.n > maxn)
		maxn = b->playlists.n;
	if (b->genres.n > maxn)
		maxn = b->genres.n;
	/* The dictionaries are only needed while adding. */
	struct dict *dicts[] = {&b->d_artists, &b->d_albums, &b->d_genres, &b->d_folders};
	for (size_t d = 0; d < sizeof(dicts) / sizeof(dicts[0]); d++) {
		md_free(dicts[d]->slot);
		memset(dicts[d], 0, sizeof(*dicts[d]));
	}
	w = md_alloc(sizeof(*w));
	v = md_alloc(((size_t)maxn + 1) * 4);
	out = md_alloc(((size_t)n + 1) * 4);
	if (!w || !v || !out)
		goto done;
	if (safefile_begin(&f, path) < 0)
		goto done;
	w->fd = f.fd;
	w->pos = 0;
	w->n = 0;
	w->err = false;

	memset(&h, 0, sizeof(h));
	memcpy(h.magic, MDX_MAGIC, sizeof(MDX_MAGIC));
	h.version = MDX_VERSION;
	h.header_size = sizeof(h);
	h.generation = generation;
	wr(w, &h, sizeof(h));

	for (i = 0; i < n; i++)
		v[i] = i;
	sort_ids(v, n, cmp_title, b);
	section(w, &h, MDX_S_V_SONGS, v, (size_t)n * 4);

	grouped(b, v, cmp_album_track, g_album, &b->albums, offsetof(struct mdx_album, first));
	section(w, &h, MDX_S_ALBUM_TRACKS, v, (size_t)n * 4);
	grouped(b, v, cmp_genre_track, g_genre, &b->genres, offsetof(struct mdx_genre, first));
	section(w, &h, MDX_S_GENRE_TRACKS, v, (size_t)n * 4);
	grouped(b, v, cmp_folder_track, g_folder, &b->folders, offsetof(struct mdx_folder, first));
	section(w, &h, MDX_S_FOLDER_TRACKS, v, (size_t)n * 4);

	/* Artist -> albums: distinct (artist, album) pairs, then each artist's albums by year. */
	for (i = 0; i < n; i++)
		v[i] = i;
	sort_ids(v, n, cmp_artist_album_pair, b);
	k = 0;
	for (i = 0; i < n; i++) {
		const struct mdx_track *t = T(b, v[i]);
		struct mdx_artist *a = AT(b->artists, struct mdx_artist, t->artist);
		if (i > 0 && T(b, v[i - 1])->artist == t->artist) {
			if (T(b, v[i - 1])->album == t->album)
				continue;
		} else {
			a->first = k;
			a->count = 0;
		}
		out[k++] = t->album;
		a->count++;
	}
	for (i = 0; i < b->artists.n; i++) {
		struct mdx_artist *a = AT(b->artists, struct mdx_artist, i);
		if (a->tracks)
			sort_ids(out + a->first, a->count, cmp_album_by_year, b);
	}
	section(w, &h, MDX_S_ARTIST_ALBUMS, out, (size_t)k * 4);

	k = top_view(b, v, &b->artists, offsetof(struct mdx_artist, tracks), cmp_artist);
	section(w, &h, MDX_S_V_ARTISTS, v, (size_t)k * 4);
	k = top_view(b, v, &b->albums, offsetof(struct mdx_album, count), cmp_album);
	section(w, &h, MDX_S_V_ALBUMS, v, (size_t)k * 4);
	k = top_view(b, v, &b->genres, offsetof(struct mdx_genre, count), cmp_genre);
	section(w, &h, MDX_S_V_GENRES, v, (size_t)k * 4);
	k = top_view(b, v, &b->folders, offsetof(struct mdx_folder, count), cmp_folder);
	section(w, &h, MDX_S_V_FOLDERS, v, (size_t)k * 4);
	k = top_view(b, v, &b->playlists, SIZE_MAX, cmp_playlist);
	section(w, &h, MDX_S_V_PLAYLISTS, v, (size_t)k * 4);

	/* Tables */
	h.count[MDX_T_TRACKS] = n;
	h.count[MDX_T_ARTISTS] = b->artists.n;
	h.count[MDX_T_ALBUMS] = b->albums.n;
	h.count[MDX_T_GENRES] = b->genres.n;
	h.count[MDX_T_FOLDERS] = b->folders.n;
	h.count[MDX_T_PLAYLISTS] = b->playlists.n;
	section(w, &h, MDX_S_TRACKS, NULL, 0);
	for (i = 0; i < n; i += TRACK_BLOCK) {
		uint32_t m = n - i < TRACK_BLOCK ? n - i : TRACK_BLOCK;
		wr(w, b->blk[i / TRACK_BLOCK], (size_t)m * sizeof(struct mdx_track));
	}
	h.sec[MDX_S_TRACKS].size = n * (uint32_t)sizeof(struct mdx_track);
	section(w, &h, MDX_S_ARTISTS, b->artists.v, (size_t)b->artists.n * b->artists.size);
	section(w, &h, MDX_S_ALBUMS, b->albums.v, (size_t)b->albums.n * b->albums.size);
	section(w, &h, MDX_S_GENRES, b->genres.v, (size_t)b->genres.n * b->genres.size);
	section(w, &h, MDX_S_FOLDERS, b->folders.v, (size_t)b->folders.n * b->folders.size);
	section(w, &h, MDX_S_PLAYLISTS, b->playlists.v, (size_t)b->playlists.n * b->playlists.size);
	section(w, &h, MDX_S_VIDEOS, b->videos.v, (size_t)b->videos.n * b->videos.size);

	/* Path hash: about two buckets per track. */
	md_free(out);
	out = NULL;
	uint32_t buckets = 0;
	if (n) {
		buckets = 16;
		while (buckets < n + n / 2)
			buckets *= 2;
	}
	md_free(v);
	v = md_calloc(buckets ? buckets : 1, 4);
	if (!v)
		goto done;
	for (i = 0; i < n; i++) {
		const struct mdx_track *t = T(b, i);
		uint32_t hv = mdx_path_hash(
		        S(b, AT(b->folders, struct mdx_folder, t->folder)->path), MDX_HASH_INIT);
		hv = mdx_path_hash("/", hv);
		hv = mdx_path_hash(S(b, t->name), hv);
		while (v[hv & (buckets - 1)])
			hv++;
		v[hv & (buckets - 1)] = i + 1;
	}
	if (remap && remap_queue(b, v, buckets, remap))
		goto done;
	section(w, &h, MDX_S_PATH_HASH, v, (size_t)buckets * 4);

	section(w, &h, MDX_S_STRINGS, NULL, 0);
	for (i = 0; i < b->pool.n; i++)
		wr(w, b->pool.chunk[i], i + 1 < b->pool.n ? POOL_CHUNK : b->pool.used);
	h.sec[MDX_S_STRINGS].size = (b->pool.n - 1) * POOL_CHUNK + b->pool.used;

	wr_flush(w);
	if (!w->err && pwrite(w->fd, &h, sizeof(h), 0) == (ssize_t)sizeof(h))
		ret = safefile_commit(&f) == 0 ? 0 : -1;
done:
	if (f.fd >= 0)
		safefile_abort(&f);
	md_free(w);
	md_free(v);
	md_free(out);
	return ret;
}

const uint32_t *mdxb_covers(struct mdxb *b, uint32_t *n) {
	uint32_t i, k = 0;

	md_free(b->covers);
	b->covers = md_alloc(((size_t)b->n_tracks + 1) * 4);
	if (!b->covers) {
		*n = 0;
		return NULL;
	}
	for (i = 0; i < b->n_tracks; i++) {
		if (T(b, i)->cover)
			b->covers[k++] = T(b, i)->cover;
	}
	sort_ids(b->covers, k, cmp_raw, b);
	uint32_t u = 0;
	for (i = 0; i < k; i++) {
		if (u == 0 || b->covers[u - 1] != b->covers[i])
			b->covers[u++] = b->covers[i];
	}
	*n = b->n_covers = u;
	return b->covers;
}
