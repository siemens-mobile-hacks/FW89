/* SPDX-License-Identifier: MIT */
/*
 * mediad's core on the host without audio files: a synthetic 5,000-track index built, sorted,
 * paged and looked up; the queue (shuffle, repeat, gapless preload, persistence, remapping);
 * bus messages, also through lib/bus; playlist paths; a power cut (cut.h) at every step of each
 * file mediad replaces on /data. Prints the memory figures of doc/mediad.md.
 * Usage: test_mediad WORKDIR
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cut.h"
#include "service.h"
#include "text/text.h"

#define N_TRACKS 5000

static int failures;

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

static char work[200];

static const char *wpath(const char *fmt, ...) {
	static char buf[4][MDX_PATH_MAX];
	static int k;
	char rel[256];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(rel, sizeof(rel), fmt, ap);
	va_end(ap);
	k = (k + 1) % 4;
	snprintf(buf[k], sizeof(buf[k]), "%s/%s", work, rel);
	return buf[k];
}

/* Synthetic library */

static const char *const genres[] = {"Rock", "pop", "Jazz", "Électro", "Классика", "Folk", "metal",
        "Ambient", "Hip-Hop", "Blues", "Soul", "Reggae"};

static uint32_t rng = 0x89898989u;

static uint32_t rnd(void) {
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

static void artist_name(char *buf, size_t cap, uint32_t a) {
	switch (a % 5) {
		case 0:
			snprintf(buf, cap, "Artist %u", a);
			break;
		case 1:
			snprintf(buf, cap, "artist %u b", a);
			break;
		case 2:
			snprintf(buf, cap, "Émile %u", a);
			break;
		case 3:
			snprintf(buf, cap, "Борис %u", a);
			break;
		default:
			snprintf(buf, cap, "Ωmega %u", a);
			break;
	}
}

static int build(
        const char *path, uint32_t n, uint32_t skip_mod, uint32_t generation, size_t *peak, struct mdxb_remap *remap) {
	struct mdxb *b;
	size_t cur;
	char folder[64], name[64], title[64], artist[64], album[64];
	int r = 0;

	rng = 0x89898989u;
	mediad_mem_reset_peak();
	b = mdxb_new(N_TRACKS);
	if (!b)
		return -1;
	for (uint32_t i = 0; i < n && r == 0; i++) {
		uint32_t al = i / 10, a = al / 2, x = rnd();
		if (skip_mod && i % skip_mod == 0)
			continue;
		snprintf(folder, sizeof(folder), "/card/Music/A%03u/B%04u", a, al);
		snprintf(name, sizeof(name), "%02u - x%u.mp3", i % 10 + 1, i);
		if (i % 53 == 7)
			title[0] = '\0';
		else
			snprintf(title, sizeof(title), "%s %u", i % 3 ? "Track" : "трек", x % 2000);
		if (i % 37 == 5)
			artist[0] = '\0';
		else
			artist_name(artist, sizeof(artist), a);
		if (al % 101 == 3)
			album[0] = '\0';
		else
			snprintf(album, sizeof(album), "Album %u", al % 300);
		struct mdxb_entry e = {
		        .folder = folder,
		        .name = name,
		        .title = title,
		        .artist = artist,
		        .album_artist = al % 17 == 0 ? "Various Artists" : "",
		        .album = album,
		        .genre = i % 13 == 0 ? "" : genres[al % 12],
		        .size = 1000 + i,
		        .mtime = 1700000000 + i,
		        .duration_ms = 180000 + x % 60000,
		        .cover = al % 4 ? 0x1000 + al : 0,
		        .year = (uint16_t)(al % 7 ? 1960 + al % 60 : 0),
		        .bitrate_kbps = 192,
		        .track_no = (uint16_t)(i % 10 == 9 ? 0 : 10 - i % 10),
		        .disc_no = (uint8_t)(i % 20 >= 10),
		        .format = TAGS_FMT_MP3,
		};
		r = mdxb_add(b, &e);
	}
	if (r == 0) {
		mdxb_add_playlist(b, "/card/Playlists", "Zebra.m3u8");
		mdxb_add_playlist(b, "/card/Playlists", "alpha.m3u");
		r = mdxb_write(b, path, generation, remap);
	}
	mdxb_free(b);
	mediad_mem_stats(&cur, peak);
	return r;
}

/* Strings in index order: empty last, else tx_collate. */
static int cmp_names(struct mdx *x, uint32_t p, uint32_t q) {
	char a[300], b[300];

	mdx_string(x, p, a, sizeof(a));
	mdx_string(x, q, b, sizeof(b));
	if (!a[0] || !b[0])
		return a[0] ? -1 : b[0] ? 1 : 0;
	return tx_collate(a, b);
}

static uint32_t *read_view(struct mdx *x, enum mdx_view v, uint32_t parent, uint32_t *n) {
	*n = mdx_view_count(x, v, parent);
	uint32_t *ids = malloc((*n + 1) * sizeof(uint32_t));
	CHECK(mdx_view_page(x, v, parent, 0, *n, ids) == *n);
	/* The same in pages of MEDIAD_PAGE_MAX. */
	for (uint32_t off = 0; off < *n; off += MEDIAD_PAGE_MAX) {
		uint32_t page[MEDIAD_PAGE_MAX];
		uint32_t k = mdx_view_page(x, v, parent, off, MEDIAD_PAGE_MAX, page);
		CHECK(k == (*n - off < MEDIAD_PAGE_MAX ? *n - off : MEDIAD_PAGE_MAX));
		CHECK(memcmp(page, ids + off, k * sizeof(uint32_t)) == 0);
	}
	CHECK(mdx_view_page(x, v, parent, *n, 5, ids + *n) == 0);
	return ids;
}

static uint32_t track_title(struct mdx *x, uint32_t id) {
	struct mdx_track t;
	mdx_track(x, id, &t);
	return t.title;
}

static void test_index(void) {
	struct mdx x;
	struct stat st;
	size_t peak;
	uint32_t n, *v;
	char path[MDX_PATH_MAX];

	CHECK(build(wpath("big.idx"), N_TRACKS, 0, 7, &peak, NULL) == 0);
	CHECK(stat(wpath("big.idx"), &st) == 0);
	printf("index: %u tracks, file %lld bytes, builder peak %zu bytes\n", N_TRACKS,
	        (long long)st.st_size, peak);
	CHECK(mdx_open(&x, wpath("big.idx")) == MDX_OK);
	CHECK(x.h.generation == 7);
	CHECK(mdx_count(&x, MDX_T_TRACKS) == N_TRACKS);

	/* Songs by title */
	v = read_view(&x, MDX_V_SONGS, MDX_NONE, &n);
	CHECK(n == N_TRACKS);
	uint8_t *seen = calloc(N_TRACKS, 1);
	for (uint32_t i = 0; i < n; i++) {
		CHECK(v[i] < N_TRACKS && !seen[v[i]]);
		if (v[i] < N_TRACKS)
			seen[v[i]] = 1;
		if (i)
			CHECK(cmp_names(&x, track_title(&x, v[i - 1]), track_title(&x, v[i])) <= 0);
	}
	free(seen);
	/* Untitled tracks are titled from the file name. */
	struct mdx_track t;
	CHECK(mdx_track(&x, 7, &t) == MDX_OK);
	CHECK(t.flags & MDX_TF_TITLE_FROM_NAME);
	CHECK(mdx_string(&x, t.title, path, sizeof(path)) > 0 && !strcmp(path, "08 - x7"));
	free(v);

	/* Artists: by name, unknown last; their albums contain each of their tracks' albums. */
	v = read_view(&x, MDX_V_ARTISTS, MDX_NONE, &n);
	uint32_t sum = 0;
	for (uint32_t i = 0; i < n; i++) {
		struct mdx_artist a, b;
		CHECK(mdx_artist(&x, v[i], &a) == MDX_OK);
		sum += a.tracks;
		if (i) {
			mdx_artist(&x, v[i - 1], &b);
			CHECK(cmp_names(&x, b.name, a.name) < 0);
		}
	}
	CHECK(sum == N_TRACKS);
	{
		struct mdx_artist a;
		mdx_artist(&x, v[n - 1], &a);
		CHECK(v[n - 1] == 0 && a.name == 0);
	}
	free(v);
	for (uint32_t i = 0; i < N_TRACKS; i += 97) {
		uint32_t k, *al;
		mdx_track(&x, i, &t);
		al = read_view(&x, MDX_V_ARTIST_ALBUMS, t.artist, &k);
		bool found = false;
		for (uint32_t j = 0; j < k; j++) {
			found |= al[j] == t.album;
			if (j) {
				struct mdx_album p, q;
				mdx_album(&x, al[j - 1], &p);
				mdx_album(&x, al[j], &q);
				CHECK(!q.year || (p.year && p.year <= q.year));
			}
		}
		CHECK(found);
		free(al);
	}

	/* Albums: each album's tracks by disc, then track number (0 last). */
	v = read_view(&x, MDX_V_ALBUMS, MDX_NONE, &n);
	sum = 0;
	for (uint32_t i = 0; i < n; i++) {
		struct mdx_album a;
		uint32_t k, *tr;
		CHECK(mdx_album(&x, v[i], &a) == MDX_OK);
		tr = read_view(&x, MDX_V_ALBUM_TRACKS, v[i], &k);
		CHECK(k == a.count);
		sum += k;
		for (uint32_t j = 0; j < k; j++) {
			struct mdx_track p, q;
			mdx_track(&x, tr[j], &q);
			CHECK(q.album == v[i]);
			if (j) {
				mdx_track(&x, tr[j - 1], &p);
				CHECK(p.disc_no < q.disc_no ||
				        (p.disc_no == q.disc_no &&
				                (!q.track_no || (p.track_no && p.track_no <= q.track_no))));
			}
		}
		free(tr);
		if (i) {
			struct mdx_album p;
			mdx_album(&x, v[i - 1], &p);
			CHECK(cmp_names(&x, p.name, a.name) <= 0);
		}
	}
	CHECK(sum == N_TRACKS);
	/* "Album 5" exists for several album artists: one entry each. */
	free(v);

	/* Genres and folders cover every track once. */
	v = read_view(&x, MDX_V_GENRES, MDX_NONE, &n);
	CHECK(n == 13);
	sum = 0;
	for (uint32_t i = 0; i < n; i++) {
		struct mdx_genre g;
		mdx_genre(&x, v[i], &g);
		sum += g.count;
	}
	CHECK(sum == N_TRACKS && v[n - 1] == 0);
	free(v);
	v = read_view(&x, MDX_V_FOLDERS, MDX_NONE, &n);
	CHECK(n == N_TRACKS / 10);
	sum = 0;
	for (uint32_t i = 0; i < n; i++) {
		struct mdx_folder f, g;
		mdx_folder(&x, v[i], &f);
		sum += f.count;
		if (i) {
			mdx_folder(&x, v[i - 1], &g);
			CHECK(cmp_names(&x, g.path, f.path) < 0);
		}
	}
	CHECK(sum == N_TRACKS);
	free(v);
	v = read_view(&x, MDX_V_PLAYLISTS, MDX_NONE, &n);
	CHECK(n == 2);
	{
		struct mdx_playlist p;
		mdx_playlist(&x, v[0], &p);
		mdx_string(&x, p.name, path, sizeof(path));
		CHECK(!strcmp(path, "alpha"));
	}
	free(v);

	/* Every path is found by its hash. */
	for (uint32_t i = 0; i < N_TRACKS; i++) {
		uint32_t id = MDX_NONE;
		CHECK(mdx_track_path(&x, i, path, sizeof(path)) > 0);
		CHECK(mdx_find_path(&x, path, &id) == MDX_OK && id == i);
	}
	CHECK(mdx_find_path(&x, "/card/Music/none.mp3", &n) != MDX_OK);
	uint32_t id;
	CHECK(mdx_track_path(&x, 0, path, sizeof(path)) > 0);
	memcpy(path + 6, "mUSIC", 5);
	CHECK(mdx_find_path(&x, path, &id) == MDX_OK && id == 0);
	CHECK(mdx_view_count(&x, MDX_V_ALBUM_TRACKS, 999999) == 0);
	CHECK(mdx_track(&x, N_TRACKS, &t) != MDX_OK);
	mdx_close(&x);
}

/* A corrupt or truncated index is refused, never read out of bounds. */
static void test_index_damage(void) {
	FILE *f = fopen(wpath("big.idx"), "rb");
	struct stat st;
	uint8_t *data;
	struct mdx x;

	CHECK(f && stat(wpath("big.idx"), &st) == 0);
	data = malloc((size_t)st.st_size);
	CHECK(fread(data, 1, (size_t)st.st_size, f) == (size_t)st.st_size);
	fclose(f);
	static const size_t cuts[] = {0, 8, 60, 200, 4096};
	for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); i++) {
		FILE *g = fopen(wpath("cut.idx"), "wb");
		fwrite(data, 1, cuts[i], g);
		fclose(g);
		CHECK(mdx_open(&x, wpath("cut.idx")) != MDX_OK);
	}
	rng = 1;
	for (int k = 0; k < 200; k++) {
		uint8_t *d = malloc((size_t)st.st_size);
		memcpy(d, data, (size_t)st.st_size);
		for (int j = 0; j < 4; j++)
			d[rnd() % sizeof(struct mdx_header)] ^= (uint8_t)(1u << (rnd() % 8));
		FILE *g = fopen(wpath("cut.idx"), "wb");
		fwrite(d, 1, (size_t)st.st_size, g);
		fclose(g);
		free(d);
		if (mdx_open(&x, wpath("cut.idx")) == MDX_OK) {
			char p[MDX_PATH_MAX];
			uint32_t ids[16], id;
			for (uint32_t v = 0; v < MDX_V_COUNT; v++)
				mdx_view_page(
				        &x, (enum mdx_view)v, v >= MDX_V_ARTIST_ALBUMS ? 1 : MDX_NONE, 0, 16, ids);
			for (uint32_t i = 0; i < 50; i++) {
				mdx_track_path(&x, i * 97, p, sizeof(p));
				mdx_find_path(&x, p, &id);
			}
			mdx_close(&x);
		}
	}
	free(data);
}

/* Queue */

struct player {
	uint32_t played, preloaded, plays, stops, start_ms;
	uint32_t events;
};

static void p_play(void *ctx, uint32_t track, const char *path, uint32_t start_ms) {
	struct player *p = ctx;
	(void)path;
	p->played = track;
	p->start_ms = start_ms;
	p->plays++;
}
static void p_preload(void *ctx, uint32_t track, const char *path) {
	struct player *p = ctx;
	CHECK(track == MDX_NONE ? path[0] == '\0' : path[0] == '/');
	p->preloaded = track;
}
static void p_stop(void *ctx) {
	((struct player *)ctx)->stops++;
}
static void e_now(void *ctx, const struct mediad_now *now) {
	(void)now;
	((struct player *)ctx)->events++;
}

static const struct mediad_player_ops player_ops = {p_play, p_preload, p_stop};
static const struct mediad_events event_ops = {NULL, e_now};

static struct mediad *open_md_in(struct player *p, const char *cache) {
	struct mediad_config cfg;

	mediad_config_default(&cfg);
	cfg.cache_dir = cache;
	cfg.playlist_dir = wpath("lists");
	cfg.seed = 1234;
	cfg.queue_max = N_TRACKS + 100;
	cfg.player = &player_ops;
	cfg.player_ctx = p;
	cfg.events = &event_ops;
	cfg.events_ctx = p;
	return mediad_create(&cfg);
}

static struct mediad *open_md(struct player *p) {
	return open_md_in(p, wpath("cache"));
}

static uint32_t at(struct mediad *md, uint32_t pos) {
	uint32_t id = MDX_NONE;
	mediad_view_page(md, MEDIAD_V_QUEUE, 0, pos, 1, &id);
	return id;
}

static void test_torn_cover(void) {
	struct mediad_config cfg;
	mediad_config_default(&cfg);
	const char *path = wpath("torn.pack");
	uint16_t px[36 * 36] = {0};
	struct mdt t;
	unlink(path);
	for (unsigned i = 1; i <= 2; i++)
		CHECK(mdt_append(path, cfg.thumb_sizes, i, px, 36 * 36) == MDT_OK);
	struct stat st;
	CHECK(stat(path, &st) == 0 && truncate(path, st.st_size - 1) == 0);
	CHECK(mdt_open(&t, path) == MDT_OK && t.n == 1 && !mdt_complete(path));
	CHECK(mdt_prepare_append(&t, path));
	mdt_close(&t);
	CHECK(mdt_append(path, cfg.thumb_sizes, 3, px, 36 * 36) == MDT_OK);
	CHECK(mdt_complete(path) && mdt_open(&t, path) == MDT_OK);
	CHECK(t.n == 2 && mdt_mask(&t, 1) && mdt_mask(&t, 3));
	mdt_close(&t);
}

static void test_failed_scan(void) {
	struct mediad_config cfg;
	size_t peak;
	mediad_config_default(&cfg);
	cfg.cache_dir = wpath("scan-cache");
	mkdir(cfg.cache_dir, 0755);
	char path[MDX_PATH_MAX];
	snprintf(path, sizeof(path), "%s/library.idx", cfg.cache_dir);
	CHECK(build(path, 40, 0, 7, &peak, NULL) == 0);
	cfg.roots[0] = path; /* opendir fails with ENOTDIR */
	struct mediad *md = mediad_create(&cfg);
	CHECK(md && md->generation == 7);
	CHECK(md_scan_start(md) == MEDIAD_EOK);
	CHECK(md_scan_step(md, 1) == MEDIAD_EIO);
	CHECK(!md->scan && md->generation == 7);
	mediad_destroy(md);
	md = mediad_create(&cfg);
	CHECK(md && md->generation == 7);
	mediad_destroy(md);
}

/* NuttX's stat refuses a path of CONFIG_PATH_MAX (256) characters. */
static size_t stat_limit;
static int stat_zone; /* minutes: file times are read as local time */
int __real_stat(const char *path, struct stat *st);
int __wrap_stat(const char *path, struct stat *st);
int __wrap_stat(const char *path, struct stat *st) {
	if (stat_limit && strlen(path) >= stat_limit) {
		errno = ENAMETOOLONG;
		return -1;
	}
	int ret = __real_stat(path, st);
	st->st_mtime -= stat_zone * 60;
	return ret;
}

/* Reads of the file with inode bad_ino fail from bad_from on. */
static ino_t bad_ino;
static off_t bad_from;
ssize_t __real_read(int fd, void *buf, size_t n);
ssize_t __real_pread(int fd, void *buf, size_t n, off_t off);
ssize_t __wrap_read(int fd, void *buf, size_t n);
ssize_t __wrap___read_chk(int fd, void *buf, size_t n, size_t size);
ssize_t __wrap_pread(int fd, void *buf, size_t n, off_t off);
static bool bad_read(int fd, off_t off) {
	struct stat st;
	if (!bad_ino || fstat(fd, &st) || st.st_ino != bad_ino || off < bad_from)
		return false;
	errno = EIO;
	return true;
}
ssize_t __wrap_read(int fd, void *buf, size_t n) {
	return bad_read(fd, bad_ino ? lseek(fd, 0, SEEK_CUR) : 0) ? -1 : __real_read(fd, buf, n);
}
ssize_t __wrap___read_chk(int fd, void *buf, size_t n, size_t size) {
	CHECK(n <= size);
	return __wrap_read(fd, buf, n);
}
ssize_t __wrap_pread(int fd, void *buf, size_t n, off_t off) {
	return bad_read(fd, off) ? -1 : __real_pread(fd, buf, n, off);
}
ssize_t __wrap___pread_chk(int fd, void *buf, size_t n, off_t off, size_t size);
ssize_t __wrap___pread_chk(int fd, void *buf, size_t n, off_t off, size_t size) {
	CHECK(n <= size);
	return __wrap_pread(fd, buf, n, off);
}
static void break_file(const char *path, off_t from) {
	struct stat st = {0};
	CHECK(stat(path, &st) == 0);
	bad_ino = st.st_ino;
	bad_from = from;
}

/* The allocation numbered fail_at (from 0) fails. */
static long fail_at = -1, allocs;
void *__real_md_alloc(size_t n);
void *__real_md_calloc(size_t n, size_t size);
void *__real_md_realloc(void *q, size_t n);
void *__wrap_md_alloc(size_t n);
void *__wrap_md_calloc(size_t n, size_t size);
void *__wrap_md_realloc(void *q, size_t n);
static bool alloc_fails(void) {
	return fail_at >= 0 && allocs++ == fail_at;
}
void *__wrap_md_alloc(size_t n) {
	return alloc_fails() ? NULL : __real_md_alloc(n);
}
void *__wrap_md_calloc(size_t n, size_t size) {
	return alloc_fails() ? NULL : __real_md_calloc(n, size);
}
void *__wrap_md_realloc(void *q, size_t n) {
	return alloc_fails() ? NULL : __real_md_realloc(q, n);
}

static void touch(const char *dir, const char *name) {
	char path[MDX_PATH_MAX];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	FILE *f = fopen(path, "w");
	CHECK(f != NULL);
	if (f)
		fclose(f);
}

/* A library of its own: the songs and playlists are in <name>, the cache in <name>-cache. */
static struct mediad *open_root(struct player *p, const char *name, uint32_t queue_max) {
	struct mediad_config cfg;
	char cache[MDX_PATH_MAX];
	mediad_config_default(&cfg);
	snprintf(cache, sizeof(cache), "%s-cache", wpath("%s", name));
	mkdir(cache, 0755);
	mkdir(wpath("%s", name), 0755);
	cfg.roots[0] = cfg.playlist_dir = wpath("%s", name);
	cfg.cache_dir = cache;
	cfg.seed = 1234;
	cfg.queue_max = queue_max;
	cfg.player = &player_ops;
	cfg.player_ctx = p;
	return mediad_create(&cfg);
}

static int scan(struct mediad *md) {
	int r = mediad_scan_start(md);
	while (r == MEDIAD_EOK && (r = mediad_scan_step(md, 16)) > 0)
		r = MEDIAD_EOK;
	return r;
}

static uint32_t songs(struct mediad *md) {
	return mediad_view_count(md, MDX_V_SONGS, MDX_NONE);
}

/* A path the system doesn't take is passed over, and the rest of the card is indexed. */
static void test_long_path(void) {
	struct player p = {0};
	char dir[MDX_PATH_MAX], name[121];
	struct mediad *md = open_root(&p, "long", 100);
	CHECK(md != NULL);
	touch(wpath("long"), "a.mp3");
	touch(wpath("long"), "z.mp3");
	memset(name, 'n', sizeof(name) - 1);
	name[sizeof(name) - 1] = '\0';
	snprintf(dir, sizeof(dir), "%s/%s", wpath("long"), name);
	mkdir(dir, 0755);
	touch(dir, "in.mp3");
	touch(dir, name); /* not even music */
	stat_limit = strlen(dir) + 20;
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 3);
	stat_limit = strlen(dir); /* and the directory itself */
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 2);
	stat_limit = 0;
	mediad_destroy(md);
}

/* A scan that runs out of memory leaves the library as it was, and the request to read every
   file again to the next scan. */
static void test_scan_memory(void) {
	struct player p = {0};
	char name[220];
	enum { LISTS = 45 }; /* more names than the builder's first block of strings holds */
	struct mediad *md = open_root(&p, "memory", 100);
	CHECK(md != NULL);
	for (unsigned i = 0; i < LISTS; i++) {
		snprintf(name, sizeof(name), "%02u%0*u.m3u", i, 200, 0u);
		touch(wpath("memory"), name);
	}
	for (unsigned i = 0; i < 3; i++) {
		snprintf(name, sizeof(name), "%u.mp3", i);
		touch(wpath("memory"), name);
	}
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 3);
	CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 1) == MEDIAD_EOK);
	unsigned failed = 0;
	int before = failures;
	for (long i = 0;; i++) {
		mediad_set_legacy(md, md->cfg.legacy, true);
		allocs = 0;
		fail_at = i;
		int r = scan(md);
		bool hit = allocs > i;
		fail_at = -1;
		failed += r != MEDIAD_EOK;
		CHECK(songs(md) == 3 && md->qlen == 3);
		CHECK(mediad_view_count(md, MDX_V_PLAYLISTS, MDX_NONE) == LISTS);
		CHECK(md->reparse == (r != MEDIAD_EOK));
		if (!hit || failures > before)
			break;
	}
	CHECK(failed > 15);
	mediad_destroy(md);
}

/* A 2 x 2 PNG. */
static const uint8_t cover_png[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x02, 0x00, 0x00, 0x00, 0xFD, 0xD4, 0x9A,
        0x73, 0x00, 0x00, 0x00, 0x11, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0xF8, 0xCF, 0xC0, 0x00,
        0x44, 0x0C, 0x60, 0xF2, 0x3F, 0x00, 0x1B, 0xF2, 0x03, 0xFD, 0x8E, 0x08, 0xD4, 0xAF, 0x00, 0x00,
        0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};

/* An MP3's tag alone: album "A", and the first n bytes of cover_png as its picture. */
static void song_with_cover(const char *path, size_t n) {
	static const uint8_t apic[] = {0, 'i', 'm', 'a', 'g', 'e', '/', 'p', 'n', 'g', 0, 3, 0};
	uint32_t frame = (uint32_t)(sizeof(apic) + n), tag = frame + 22;
	uint8_t h[32] = {'I', 'D', '3', 3, 0, 0, 0, 0, (uint8_t)(tag >> 7), (uint8_t)(tag & 127), 'T',
	        'A', 'L', 'B', 0, 0, 0, 2, 0, 0, 0, 'A', 'A', 'P', 'I', 'C', 0, 0,
	        (uint8_t)(frame >> 8), (uint8_t)frame, 0, 0};
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL);
	if (!f)
		return;
	fwrite(h, 1, sizeof(h), f);
	fwrite(apic, 1, sizeof(apic), f);
	fwrite(cover_png, 1, n, f);
	fclose(f);
}

static struct mdx_track song(struct mediad *md, uint32_t at_) {
	struct mdx_track t = {0};
	uint32_t id;
	CHECK(mediad_view_page(md, MDX_V_SONGS, MDX_NONE, at_, 1, &id) == 1);
	CHECK(mdx_track(&md->idx, id, &t) == MDX_OK);
	return t;
}

/* A cover that failed for want of memory or of room in the pack is read again by the next scan,
   for every song of the album; one that can't be decoded is not. */
static void test_cover_retry(void) {
	struct player p = {0};
	struct mediad *md = open_root(&p, "covers", 100);
	CHECK(md != NULL);
	song_with_cover(wpath("covers/a.mp3"), sizeof(cover_png));
	song_with_cover(wpath("covers/b.mp3"), sizeof(cover_png));
	mediad_destroy(md);
	unsigned lost = 0, both = 0;
	for (long i = 0; i < 1000; i++) {
		unlink(wpath("covers-cache/library.idx"));
		rmdir(wpath("covers-cache/thumbs.pack"));
		unlink(wpath("covers-cache/thumbs.pack"));
		md = open_root(&p, "covers", 100);
		allocs = 0;
		fail_at = i;
		int r = scan(md);
		bool hit = allocs > i;
		fail_at = -1;
		if (r == MEDIAD_EOK && !song(md, 0).cover) {
			lost++;
			both += !song(md, 1).cover;
			CHECK(scan(md) == MEDIAD_EOK && md->stats.parsed > 0);
			CHECK(song(md, 0).cover && song(md, 1).cover == song(md, 0).cover);
			CHECK(scan(md) == MEDIAD_EOK && md->stats.parsed == 0);
		}
		mediad_destroy(md);
		if (!hit)
			break;
	}
	CHECK(lost > 3 && both > 3);

	unlink(wpath("covers-cache/library.idx"));
	unlink(wpath("covers-cache/thumbs.pack"));
	md = open_root(&p, "covers", 100);
	mkdir(wpath("covers-cache/thumbs.pack"), 0755);
	CHECK(scan(md) == MEDIAD_EOK && !song(md, 0).cover);
	rmdir(wpath("covers-cache/thumbs.pack"));
	CHECK(scan(md) == MEDIAD_EOK && song(md, 0).cover);

	song_with_cover(wpath("covers/a.mp3"), sizeof(cover_png) / 2);
	song_with_cover(wpath("covers/b.mp3"), sizeof(cover_png) / 2);
	CHECK(scan(md) == MEDIAD_EOK && md->stats.parsed == 2 && !song(md, 0).cover);
	CHECK(scan(md) == MEDIAD_EOK && md->stats.parsed == 0);
	mediad_destroy(md);
}

/* Lists around the size of the index's cache, from every place in it. */
static void test_page_sizes(void) {
	struct mdx x;
	struct mdxb *b = mdxb_new(N_TRACKS);
	char folder[32], name[32];
	CHECK(b != NULL);
	for (uint32_t n = 100; n <= 140; n++) {
		snprintf(folder, sizeof(folder), "/card/%u", n);
		for (uint32_t i = 0; i < n; i++) {
			snprintf(name, sizeof(name), "%u.mp3", i);
			struct mdxb_entry e = {.folder = folder, .name = name, .title = "", .artist = "",
			        .album_artist = "", .album = "", .genre = ""};
			CHECK(mdxb_add(b, &e) == 0);
		}
	}
	CHECK(mdxb_write(b, wpath("pages.idx"), 1, NULL) == 0);
	mdxb_free(b);
	CHECK(mdx_open(&x, wpath("pages.idx")) == MDX_OK);
	uint32_t folders, *f = read_view(&x, MDX_V_FOLDERS, MDX_NONE, &folders);
	CHECK(folders == 41);
	for (uint32_t i = 0; i < folders; i++) {
		uint32_t n, *t = read_view(&x, MDX_V_FOLDER_TRACKS, f[i], &n);
		CHECK(n == 100 + i);
		free(t);
	}
	free(f);
	mdx_close(&x);
}

/* The songs that can't be played are counted since the last one that was. */
static void test_bad_songs(void) {
	struct player p = {0};
	char name[16];
	struct mediad *md = open_root(&p, "bad", 100);
	CHECK(md != NULL);
	for (unsigned i = 0; i < 4; i++) {
		snprintf(name, sizeof(name), "%u.mp3", i);
		touch(wpath("bad"), name);
	}
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 4);
	mediad_set_repeat(md, MEDIAD_REPEAT_ALL);
	for (int gapless = 0; gapless < 2; gapless++) {
		CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 0) == MEDIAD_EOK);
		for (unsigned i = 0; i < 12; i++) {
			mediad_player_event(md, MEDIAD_PE_FAILED, 0);
			mediad_player_event(md, gapless ? MEDIAD_PE_ENDED : MEDIAD_PE_POSITION, 0);
		}
		CHECK(md->state == MEDIAD_PLAYING);
	}
	for (unsigned i = 0; i < 4; i++) {
		CHECK(md->state == MEDIAD_PLAYING);
		mediad_player_event(md, MEDIAD_PE_FAILED, 0);
	}
	CHECK(md->state == MEDIAD_STOPPED);
	mediad_destroy(md);
}

/* The paused song's file goes: the one after it starts at its beginning. */
static void test_song_gone(void) {
	struct player p = {0};
	struct mediad_now now;
	struct mediad *md = open_root(&p, "gone", 100);
	CHECK(md != NULL);
	touch(wpath("gone"), "1.mp3");
	touch(wpath("gone"), "2.mp3");
	touch(wpath("gone"), "3.mp3");
	CHECK(scan(md) == MEDIAD_EOK);
	CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 1) == MEDIAD_EOK);
	mediad_player_event(md, MEDIAD_PE_PAUSED, 123456);
	unlink(wpath("gone/1.mp3"));
	CHECK(scan(md) == MEDIAD_EOK);
	mediad_now(md, &now);
	CHECK(now.len == 2 && now.pos == 0 && now.position_ms == 123456);
	unlink(wpath("gone/2.mp3"));
	CHECK(scan(md) == MEDIAD_EOK);
	mediad_now(md, &now);
	CHECK(now.len == 1 && now.pos == 0 && now.position_ms == 0);
	CHECK(mediad_resume(md) == MEDIAD_EOK && p.start_ms == 0);
	mediad_destroy(md);
}

/* A song that couldn't be read is read again by the next scan. */
static void test_song_read_error(void) {
	struct player p = {0};
	struct mediad *md = open_root(&p, "eio", 100);
	CHECK(md != NULL);
	song_with_cover(wpath("eio/a.mp3"), sizeof(cover_png));
	break_file(wpath("eio/a.mp3"), 0);
	CHECK(scan(md) == MEDIAD_EOK && (song(md, 0).flags & MDX_TF_UNREADABLE));
	bad_ino = 0;
	CHECK(scan(md) == MEDIAD_EOK && md->stats.parsed == 1);
	CHECK(song(md, 0).cover && !(song(md, 0).flags & (MDX_TF_UNREADABLE | MDX_TF_RETRY)));
	CHECK(scan(md) == MEDIAD_EOK && md->stats.parsed == 0);
	mediad_destroy(md);
}

static size_t atom(uint8_t *to, const char *type, size_t n) {
	const uint8_t h[8] = {0, 0, (uint8_t)((n + 8) >> 8), (uint8_t)(n + 8), (uint8_t)type[0],
	        (uint8_t)type[1], (uint8_t)type[2], (uint8_t)type[3]};
	memmove(to + 8, to, n);
	memcpy(to, h, 8);
	return n + 8;
}

/* An MP4 of one track for each handler: "soun", "vide". */
static void mp4_file(const char *name, const char *first, const char *second) {
	uint8_t b[256] = {0};
	size_t n = 0;
	const char *const kinds[] = {first, second};
	for (int i = 0; i < 2 && kinds[i]; i++) {
		uint8_t *t = b + n;
		memcpy(t + 8, kinds[i], 4);
		n += atom(t, "trak", atom(t, "mdia", atom(t, "hdlr", 24)));
	}
	n = atom(b, "moov", n);
	FILE *f = fopen(wpath("videos/%s", name), "wb");
	CHECK(f && fwrite(b, 1, n, f) == n);
	if (f)
		fclose(f);
}

/* An .mp4 is a song only without a picture, and is opened once to tell. */
static void test_videos(void) {
	struct player p = {0};
	struct mediad *md = open_root(&p, "videos", 100);
	CHECK(md != NULL);
	mp4_file("clip.mp4", "soun", "vide");
	mp4_file("mute.mp4", "vide", NULL);
	mp4_file("song.MP4", "soun", NULL);
	touch(wpath("videos"), "cut.mp4");
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 1 && md->stats.looked == 4);
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 1 && md->stats.looked == 0);
	mediad_destroy(md);
	/* One changes, one can't be read for now. */
	md = open_root(&p, "videos", 100);
	mp4_file("cut.mp4", "soun", NULL);
	mp4_file("mute.mp4", "vide", "vide");
	break_file(wpath("videos/mute.mp4"), 0);
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 2 && md->stats.looked == 2);
	bad_ino = 0;
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 2 && md->stats.looked == 1);
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 2 && md->stats.looked == 0);
	mediad_destroy(md);
	/* The index of a firmware that took videos for songs is made anew. */
	int fd = open(wpath("videos-cache/library.idx"), O_WRONLY);
	const uint32_t version = 2;
	CHECK(pwrite(fd, &version, 4, offsetof(struct mdx_header, version)) == 4);
	close(fd);
	md = open_root(&p, "videos", 100);
	CHECK(songs(md) == 0);
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 2 && md->stats.looked == 4);
	mediad_destroy(md);
}

/* After a change of the time zone the card's songs have other times, but aren't read again. */
static time_t local_time(time_t utc) {
	return utc + stat_zone * 60;
}
static void test_zone(void) {
	struct player p = {0};
	struct mediad *md = open_root(&p, "zone", 100);
	CHECK(md != NULL);
	touch(wpath("zone"), "a.mp3");
	CHECK(scan(md) == MEDIAD_EOK && md->stats.parsed == 1);
	md->cfg.local_root = md->roots[0];
	md->cfg.local_time = local_time;
	stat_zone = 180;
	CHECK(scan(md) == MEDIAD_EOK && md->stats.parsed == 0 && md->stats.reused == 1);
	stat_zone = -300;
	CHECK(scan(md) == MEDIAD_EOK && md->stats.parsed == 0);
	md->cfg.local_root = NULL;
	CHECK(scan(md) == MEDIAD_EOK && md->stats.parsed == 1);
	stat_zone = 0;
	mediad_destroy(md);
}

/* The saved queue waits for the first index when there is none to load it with, and for the next
   try when it can't be read; nothing empty is saved over it. */
static void test_queue_waits(void) {
	struct player p = {0};
	struct mediad_now now;
	char name[80];
	struct mediad *md = open_root(&p, "waits", 100);
	CHECK(md != NULL);
	for (unsigned i = 0; i < 20; i++) {
		snprintf(name, sizeof(name), "%02u-a-name-long-enough-for-two-reads-of-the-list.mp3", i);
		touch(wpath("waits"), name);
	}
	CHECK(scan(md) == MEDIAD_EOK);
	CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 7) == MEDIAD_EOK);
	mediad_player_event(md, MEDIAD_PE_PAUSED, 4321);
	mediad_destroy(md);
	char idx[MDX_PATH_MAX]; /* wpath reuses its buffers */
	snprintf(idx, sizeof(idx), "%s", wpath("waits-cache/library.idx"));
	for (unsigned i = 0; i < 4; i++) {
		if (i == 1)
			CHECK(truncate(idx, 10) == 0);
		else if (i == 2)
			CHECK(unlink(idx) == 0);
		else
			break_file(wpath("waits-cache/queue.m3u8"), 512);
		md = open_root(&p, "waits", 100);
		CHECK(md && md->qlen == 0);
		bad_ino = 0;
		if (i == 3) { /* the first song asked for next: a new queue */
			CHECK(mediad_queue_add(md, 0, true) == MEDIAD_EOK);
			CHECK(scan(md) == MEDIAD_EOK && md->qlen == 1);
			mediad_destroy(md);
			break;
		}
		CHECK(mediad_resume(md) == MEDIAD_ERANGE && mediad_save_state(md) == MEDIAD_EOK);
		CHECK(scan(md) == MEDIAD_EOK);
		mediad_now(md, &now);
		CHECK(now.len == 20 && now.pos == 7 && now.position_ms == 4321);
		CHECK(mediad_save_state(md) == MEDIAD_EOK);
		mediad_destroy(md);
	}
	md = open_root(&p, "waits", 100);
	CHECK(md && md->qlen == 1);
	mediad_destroy(md);
	/* Cleared before it could be loaded: it stays empty. */
	CHECK(truncate(idx, 10) == 0);
	md = open_root(&p, "waits", 100);
	CHECK(md && mediad_queue_clear(md) == MEDIAD_EOK && mediad_save_state(md) == MEDIAD_EOK);
	CHECK(scan(md) == MEDIAD_EOK && md->qlen == 0);
	mediad_destroy(md);
}

/* A save of the position alone leaves the queue's list, which can be long, as it is. */
static void test_save_position(void) {
	struct player p = {0};
	struct stat a, b;
	struct mediad *md = open_root(&p, "position", 100);
	CHECK(md != NULL);
	touch(wpath("position"), "1.mp3");
	touch(wpath("position"), "2.mp3");
	CHECK(scan(md) == MEDIAD_EOK);
	CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 0) == MEDIAD_EOK);
	CHECK(mediad_save_state(md) == MEDIAD_EOK);
	const char *list = wpath("position-cache/queue.m3u8");
	int fd = open(list, O_RDONLY); /* keeps the inode's number taken */
	CHECK(fd >= 0 && stat(list, &a) == 0);
	mediad_player_event(md, MEDIAD_PE_POSITION, 5000);
	CHECK(mediad_save_state(md) == MEDIAD_EOK);
	CHECK(stat(list, &b) == 0 && a.st_ino == b.st_ino);
	CHECK(mediad_queue_remove(md, 1) == MEDIAD_EOK && mediad_save_state(md) == MEDIAD_EOK);
	CHECK(stat(list, &b) == 0 && a.st_ino != b.st_ino);
	close(fd);
	CHECK(md_writer_wait(&md->state_writer));
	unlink(list);
	CHECK(mediad_save_state(md) == MEDIAD_EOK && stat(list, &b) == 0);
	mediad_destroy(md);
	md = open_root(&p, "position", 100);
	CHECK(md && md->qlen == 1 && md->position_ms == 5000);
	mediad_destroy(md);
}

/* A view longer than the queue: the queue is the part around the chosen song. */
static void test_queue_window(void) {
	struct player p = {0};
	struct mediad_now now;
	size_t peak;
	struct mediad *md = open_root(&p, "window", 100);
	CHECK(md != NULL);
	mediad_destroy(md);
	CHECK(build(wpath("window-cache/library.idx"), 1000, 0, 1, &peak, NULL) == 0);
	md = open_root(&p, "window", 100);
	CHECK(md && songs(md) == 1000);
	static const uint32_t starts[][2] = {{0, 0}, {49, 49}, {99, 50}, {500, 50}, {949, 50},
	        {950, 50}, {999, 99}}; /* the song, its place in the queue */
	for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
		uint32_t want = MDX_NONE;
		mediad_view_page(md, MDX_V_SONGS, MDX_NONE, starts[i][0], 1, &want);
		CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, starts[i][0]) == MEDIAD_EOK);
		mediad_now(md, &now);
		CHECK(p.played == want && now.track == want && now.pos == starts[i][1] && now.len == 100);
	}
	mediad_destroy(md);
}

/* Names that a playlist's line would lose as a comment, a space or a drive letter. */
static void test_saved_names(void) {
	struct player p = {0};
	struct mediad *md = open_root(&p, "names", 100);
	static const char *const names[] = {"#1 hit.mp3", " lead.mp3", "a:b.mp3", "plain.mp3"};
	CHECK(md != NULL);
	unlink(wpath("names/mine.m3u8"));
	for (size_t i = 0; i < 4; i++)
		touch(wpath("names"), names[i]);
	CHECK(scan(md) == MEDIAD_EOK && songs(md) == 4);
	CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 0) == MEDIAD_EOK);
	CHECK(mediad_queue_save(md, "mine") == MEDIAD_EOK);
	CHECK(scan(md) == MEDIAD_EOK);
	/* A transient read error must not cache an empty playlist for the whole generation. */
	CHECK(!rename(wpath("names/mine.m3u8"), wpath("names/away")));
	CHECK(mediad_view_count(md, MEDIAD_V_PLAYLIST_TRACKS, 0) == 0);
	CHECK(!rename(wpath("names/away"), wpath("names/mine.m3u8")));
	CHECK(mediad_view_count(md, MEDIAD_V_PLAYLIST_TRACKS, 0) == 4);
	char text[1024] = "";
	FILE *f = fopen(wpath("names/mine.m3u8"), "r");
	CHECK(f && fread(text, 1, sizeof(text) - 1, f) > 0);
	if (f)
		fclose(f);
	CHECK(strstr(text, "\nplain.mp3\n") && strstr(text, "\n./#1 hit.mp3\n"));
	mediad_destroy(md);
}

static void test_queue(size_t *resident) {
	struct player p = {0};
	struct mediad *md;
	struct mediad_now now;
	uint32_t album, album_n, ids[16], cur;
	size_t base, peak;

	mkdir(wpath("cache"), 0755);
	mkdir(wpath("lists"), 0755);
	static const char *const stale[] = {
	        "cache/queue.m3u8", "cache/queue.state", "cache/queue.state2",
	        "cache/thumbs.pack", "lists/Saved.m3u8"};
	for (size_t i = 0; i < sizeof(stale) / sizeof(stale[0]); i++)
		unlink(wpath("%s", stale[i]));
	CHECK(build(wpath("cache/library.idx"), N_TRACKS, 0, 1, &peak, NULL) == 0);
	mediad_mem_stats(&base, &peak);
	md = open_md(&p);
	CHECK(md != NULL);
	if (!md)
		return;

	/* An album from track 2 */
	CHECK(mediad_view_page(md, MDX_V_ALBUMS, MDX_NONE, 10, 1, &album) == 1);
	album_n = mediad_view_count(md, MDX_V_ALBUM_TRACKS, album);
	CHECK(album_n >= 5);
	mediad_view_page(md, MDX_V_ALBUM_TRACKS, album, 0, 16, ids);
	CHECK(mediad_queue_set(md, MDX_V_ALBUM_TRACKS, album, 2) == MEDIAD_EOK);
	CHECK(p.played == ids[2] && p.preloaded == ids[3]);
	mediad_now(md, &now);
	CHECK(now.track == ids[2] && now.pos == 2 && now.len == album_n && now.state == MEDIAD_PLAYING);

	/* Gapless: the player ends the track and continues with the preloaded one by itself. */
	uint32_t plays = p.plays;
	mediad_player_event(md, MEDIAD_PE_ENDED, 0);
	mediad_now(md, &now);
	CHECK(now.track == ids[3] && p.plays == plays && p.preloaded == ids[4]);

	/* prev within 3 s goes back, after 3 s restarts */
	mediad_player_event(md, MEDIAD_PE_POSITION, 1000);
	CHECK(mediad_prev(md) == MEDIAD_EOK && p.played == ids[2]);
	mediad_player_event(md, MEDIAD_PE_POSITION, 5000);
	CHECK(mediad_prev(md) == MEDIAD_EOK && p.played == ids[2] && p.start_ms == 0);

	/* Repeat: at the end, off stops, all wraps, one repeats. */
	CHECK(mediad_queue_jump(md, album_n - 1) == MEDIAD_EOK);
	CHECK(mediad_upcoming(md) == MDX_NONE && p.preloaded == MDX_NONE);
	CHECK(mediad_next(md) == MEDIAD_ERANGE);
	mediad_set_repeat(md, MEDIAD_REPEAT_ALL);
	CHECK(mediad_upcoming(md) == 0 && p.preloaded == ids[0]);
	mediad_player_event(md, MEDIAD_PE_PAUSED, 500);
	mediad_set_repeat(md, MEDIAD_REPEAT_OFF);
	CHECK(mediad_upcoming(md) == MDX_NONE && p.preloaded == MDX_NONE);
	mediad_player_event(md, MEDIAD_PE_PLAYING, 500);
	mediad_set_repeat(md, MEDIAD_REPEAT_ONE);
	CHECK(mediad_upcoming(md) == album_n - 1 && p.preloaded == ids[album_n - 1]);
	mediad_player_event(md, MEDIAD_PE_ENDED, 0);
	mediad_now(md, &now);
	CHECK(now.pos == album_n - 1 && now.state == MEDIAD_PLAYING);
	/* "next" is a user action: it moves on even with repeat one, and wraps. */
	mediad_set_repeat(md, MEDIAD_REPEAT_ALL);
	CHECK(mediad_next(md) == MEDIAD_EOK && p.played == ids[0]);
	mediad_set_repeat(md, MEDIAD_REPEAT_OFF);
	CHECK(mediad_queue_jump(md, album_n - 1) == MEDIAD_EOK);
	mediad_player_event(md, MEDIAD_PE_ENDED, 0);
	mediad_now(md, &now);
	CHECK(now.state == MEDIAD_STOPPED);

	/* Removing the paused song must not leave that file or its offset active. */
	CHECK(mediad_queue_jump(md, 0) == MEDIAD_EOK);
	mediad_player_event(md, MEDIAD_PE_PAUSED, 600);
	uint32_t stops = p.stops;
	CHECK(mediad_queue_remove(md, 0) == MEDIAD_EOK);
	mediad_now(md, &now);
	CHECK(now.track == ids[1] && now.state == MEDIAD_STOPPED && p.stops == stops + 1);
	CHECK(mediad_resume(md) == MEDIAD_EOK && p.played == ids[1] && p.start_ms == 0);

	/* All songs, shuffled: a permutation that starts with the chosen song. */
	uint32_t total = mediad_view_count(md, MDX_V_SONGS, MDX_NONE), first;
	CHECK(total == N_TRACKS);
	mediad_view_page(md, MDX_V_SONGS, MDX_NONE, 100, 1, &first);
	CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 100) == MEDIAD_EOK);
	mediad_set_shuffle(md, true);
	mediad_now(md, &now);
	CHECK(now.pos == 0 && now.track == first && now.len == N_TRACKS && now.shuffle);
	uint8_t *seen = calloc(N_TRACKS, 1);
	uint32_t in_order = 0, *q = malloc((N_TRACKS + 16) * sizeof(uint32_t));
	CHECK(mediad_view_page(md, MEDIAD_V_QUEUE, 0, 0, N_TRACKS, q) == N_TRACKS);
	for (uint32_t i = 0; i < N_TRACKS; i++) {
		CHECK(q[i] < N_TRACKS && !seen[q[i]]);
		if (q[i] < N_TRACKS)
			seen[q[i]] = 1;
		if (i && q[i] == q[i - 1] + 1)
			in_order++;
	}
	CHECK(in_order < 50);
	free(seen);
	CHECK(mediad_next(md) == MEDIAD_EOK && p.played == q[1] && p.preloaded == q[2]);
	/* Shuffle off: sequential again from the current song. */
	cur = q[1];
	mediad_set_shuffle(md, false);
	mediad_now(md, &now);
	CHECK(now.track == cur && !now.shuffle);
	CHECK(at(md, now.pos + 1) == p.preloaded);

	/* Play next / add / remove */
	CHECK(mediad_queue_add(md, 42, true) == MEDIAD_EOK);
	CHECK(at(md, now.pos + 1) == 42 && p.preloaded == 42);
	CHECK(mediad_queue_add(md, 43, false) == MEDIAD_EOK);
	mediad_now(md, &now);
	CHECK(now.len == N_TRACKS + 2);
	CHECK(mediad_queue_add(md, N_TRACKS + 5, false) == MEDIAD_ERANGE);
	CHECK(mediad_queue_remove(md, now.pos) == MEDIAD_EOK && p.played == 42);

	/* A whole view: the artist's albums one after the other, next and at the end. */
	uint32_t artist = MDX_NONE, albums = 0, songs, before, want[64], n = 0;
	for (uint32_t i = 0; i < mediad_view_count(md, MDX_V_ARTISTS, MDX_NONE) && albums < 2; i++) {
		mediad_view_page(md, MDX_V_ARTISTS, MDX_NONE, i, 1, &artist);
		albums = mediad_view_count(md, MDX_V_ARTIST_ALBUMS, artist);
	}
	CHECK(albums >= 2);
	for (uint32_t i = 0; i < albums; i++) {
		mediad_view_page(md, MDX_V_ARTIST_ALBUMS, artist, i, 1, &album);
		if (n < 64)
			n += mediad_view_page(md, MDX_V_ALBUM_TRACKS, album, 0, 64 - n, want + n);
	}
	songs = mediad_view_count(md, MEDIAD_V_ARTIST_TRACKS, artist);
	CHECK(songs >= n && n > 3);
	uint32_t got[64];
	CHECK(mediad_view_page(md, MEDIAD_V_ARTIST_TRACKS, artist, 0, n, got) == n &&
	        !memcmp(got, want, n * sizeof(uint32_t)));
	CHECK(mediad_view_page(md, MEDIAD_V_ARTIST_TRACKS, artist, n - 2, 2, got) == 2 &&
	        !memcmp(got, want + n - 2, 2 * sizeof(uint32_t)));
	CHECK(mediad_view_page(md, MEDIAD_V_ARTIST_TRACKS, artist, songs, 1, got) == 0);
	for (int shuffle = 0; shuffle < 2; shuffle++) {
		mediad_set_shuffle(md, shuffle);
		mediad_now(md, &now);
		cur = now.track;
		before = now.len;
		uint32_t after = at(md, now.pos + 1);
		CHECK(mediad_queue_add_view(md, MEDIAD_V_ARTIST_TRACKS, artist, true) == MEDIAD_EOK);
		mediad_now(md, &now);
		CHECK(now.track == cur && now.len == before + songs && p.preloaded == want[0]);
		for (uint32_t i = 0; i < n; i++)
			CHECK(at(md, now.pos + 1 + i) == want[i]);
		CHECK(at(md, now.pos + 1 + songs) == after);
		CHECK(mediad_queue_add_view(md, MEDIAD_V_ARTIST_TRACKS, artist, false) == MEDIAD_EOK);
		for (uint32_t i = 0; i < n; i++)
			CHECK(at(md, before + songs + i) == want[i]);
		/* Every place of the queue is there once. */
		mediad_now(md, &now);
		uint32_t len = now.len, sum[2] = {0, 0};
		mediad_set_shuffle(md, false);
		for (uint32_t i = 0; i < len; i++)
			sum[0] += at(md, i) * 2654435761u;
		mediad_set_shuffle(md, true);
		for (uint32_t i = 0; i < len; i++)
			sum[1] += at(md, i) * 2654435761u;
		CHECK(sum[0] == sum[1]);
		mediad_set_shuffle(md, shuffle);
		mediad_now(md, &now);
		for (uint32_t i = now.len; i-- > before;)
			CHECK(mediad_queue_remove(md, i == now.pos ? 0 : i) == MEDIAD_EOK);
	}
	mediad_set_shuffle(md, false);
	CHECK(mediad_queue_add_view(md, MEDIAD_V_ARTIST_TRACKS, 0xFFFFFFF0u, false) == MEDIAD_ERANGE);
	CHECK(mediad_queue_add_view(md, MEDIAD_V_QUEUE, 0, false) == MEDIAD_ERANGE);

	/* A track that can't be played is skipped. */
	mediad_now(md, &now);
	uint32_t nxt = at(md, now.pos + 1);
	mediad_player_event(md, MEDIAD_PE_FAILED, 0);
	CHECK(p.played == nxt);

	mediad_mem_stats(resident, &peak);
	*resident -= base;
	printf("mediad resident with a %u-track index and a %u-track queue: %zu bytes\n", N_TRACKS,
	        now.len, *resident);

	/* Bus messages */
	struct mediad_msg req, rep;
	CHECK(sizeof(struct mediad_msg) <= MEDIAD_MSG_MAX);
	memset(&req, 0, sizeof(req));
	req.type = MEDIAD_REQ_PAGE;
	req.u.query.view = MDX_V_ARTISTS;
	req.u.query.parent = MDX_NONE;
	req.u.query.offset = 3;
	req.u.query.n = 100;
	mediad_handle(md, &req, &rep);
	CHECK(rep.status == 0 && rep.u.page.n == MEDIAD_PAGE_MAX && rep.u.page.offset == 3);
	CHECK(rep.u.page.total == mediad_view_count(md, MDX_V_ARTISTS, MDX_NONE));
	mediad_view_page(md, MDX_V_ARTISTS, MDX_NONE, 3, MEDIAD_PAGE_MAX, ids);
	CHECK(memcmp(ids, rep.u.page.ids, sizeof(rep.u.page.ids)) == 0);
	req.u.query.offset = rep.u.page.total - 2;
	mediad_handle(md, &req, &rep);
	CHECK(rep.u.page.n == 2);
	req.type = MEDIAD_REQ_NOW;
	mediad_handle(md, &req, &rep);
	mediad_now(md, &now);
	CHECK(rep.status == 0 && rep.u.now.track == now.track && rep.u.now.len == now.len);
	req.type = 999;
	mediad_handle(md, &req, &rep);
	CHECK(rep.status == MEDIAD_EINVAL);
	req.type = MEDIAD_REQ_REPEAT;
	req.u.item.flag = 7;
	mediad_handle(md, &req, &rep);
	CHECK(rep.status == MEDIAD_EINVAL);
	req.type = MEDIAD_REQ_QUEUE_SAVE;
	memset(req.u.name, 'x', sizeof(req.u.name));
	mediad_handle(md, &req, &rep);
	CHECK(rep.status == MEDIAD_EINVAL);
	strcpy(req.u.name, "../evil");
	mediad_handle(md, &req, &rep);
	CHECK(rep.status == MEDIAD_EINVAL);
	strcpy(req.u.name, "Saved");
	mediad_handle(md, &req, &rep);
	CHECK(rep.status == MEDIAD_EOK);
	struct stat st;
	CHECK(stat(wpath("lists/Saved.m3u8"), &st) == 0 && st.st_size > 0);

	/* The same handler behind lib/bus: the UI asks, mediad's loop answers. */
	struct bus *ui = bus_open(BUS_EP_UI, 0), *svc = bus_open(BUS_EP_MEDIAD, 0);
	struct bus_msg m;
	CHECK(ui && svc);
	if (ui && svc) {
		memset(&req, 0, sizeof(req));
		req.type = MEDIAD_REQ_NOW;
		int seq = bus_request(ui, BUS_EP_MEDIAD, req.type, &req, sizeof(req));
		CHECK(seq >= 0);
		CHECK(bus_poll(svc, &m) == (int)sizeof(req) && m.h.type == MEDIAD_REQ_NOW);
		memcpy(&req, m.data, sizeof(req));
		mediad_handle(md, &req, &rep);
		CHECK(bus_reply(svc, &m, rep.status, &rep, sizeof(rep)) == 0);
		CHECK(bus_poll(ui, &m) == (int)sizeof(rep) && m.h.seq == seq);
		memcpy(&rep, m.data, sizeof(rep));
		CHECK(m.h.kind == BUS_K_REPLY && m.h.type == MEDIAD_REQ_NOW && m.h.status == 0);
		CHECK(rep.u.now.track == now.track && rep.u.now.len == now.len);
	}
	bus_close(ui);
	bus_close(svc);

	/* Persistence: shuffle on, a position, then a restart. */
	mediad_set_shuffle(md, true);
	mediad_set_repeat(md, MEDIAD_REPEAT_ALL);
	CHECK(mediad_next(md) == MEDIAD_EOK);
	mediad_player_event(md, MEDIAD_PE_POSITION, 61234);
	mediad_now(md, &now);
	CHECK(mediad_view_page(md, MEDIAD_V_QUEUE, 0, 0, N_TRACKS + 16, q) == now.len);
	mediad_destroy(md);
	md = open_md(&p);
	struct mediad_now again;
	mediad_now(md, &again);
	CHECK(again.track == now.track && again.pos == now.pos && again.len == now.len);
	CHECK(again.shuffle && again.repeat == MEDIAD_REPEAT_ALL && again.position_ms == 61234);
	CHECK(again.state == MEDIAD_STOPPED);
	uint32_t *q2 = malloc((N_TRACKS + 16) * sizeof(uint32_t));
	CHECK(mediad_view_page(md, MEDIAD_V_QUEUE, 0, 0, N_TRACKS + 16, q2) == now.len);
	CHECK(memcmp(q, q2, now.len * sizeof(uint32_t)) == 0);
	CHECK(mediad_resume(md) == MEDIAD_EOK && p.played == now.track && p.start_ms == 61234);

	/* A new index without every 3rd track: the queue keeps the rest, by path. */
	struct mdx newer;
	char pa[MDX_PATH_MAX], pb[MDX_PATH_MAX];
	mdx_track_path(&md->idx, now.track, pa, sizeof(pa));
	uint32_t kept = 0;
	for (uint32_t i = 0; i < now.len; i++) {
		mdx_track_path(&md->idx, q[i], pb, sizeof(pb));
		kept += atoi(strrchr(pb, 'x') + 1) % 3 != 0;
	}
	struct mdxb_remap remap = {&md->idx, md->items, md->qlen, q2};
	CHECK(build(wpath("cache/library.idx"), N_TRACKS, 3, 2, &peak, &remap) == 0);
	CHECK(mdx_open(&newer, wpath("cache/library.idx")) == MDX_OK);
	mdx_close(&md->idx);
	md->idx = newer;
	md->generation = 2;
	md_queue_remap(md, q2);
	mediad_now(md, &again);
	CHECK(again.len == kept);
	CHECK(again.track != MDX_NONE);
	mdx_track_path(&md->idx, again.track, pb, sizeof(pb));
	if (strstr(pa, "x") && atoi(strrchr(pa, 'x') + 1) % 3 != 0)
		CHECK(!strcmp(pa, pb));
	for (uint32_t i = 0; i < again.len; i++) {
		uint32_t id = at(md, i);
		CHECK(mdx_track_path(&md->idx, id, pb, sizeof(pb)) > 0);
		CHECK(atoi(strrchr(pb, 'x') + 1) % 3 != 0);
	}

	CHECK(mediad_queue_clear(md) == MEDIAD_EOK);
	mediad_now(md, &now);
	CHECK(now.len == 0 && now.track == MDX_NONE && mediad_next(md) == MEDIAD_ERANGE);
	free(q);
	free(q2);
	mediad_destroy(md);
	CHECK(p.events > 0);
}

static int collect(void *ctx, const char *path) {
	char *out = ctx;
	strcat(out, path);
	strcat(out, "|");
	return 0;
}

static void test_paths(void) {
	static const struct {
		const char *in, *out;
	} norm[] = {
	        {"/a/b/../c", "/a/c"},
	        {"/a//b/./c/", "/a/b/c"},
	        {"/", "/"},
	        {"/..", NULL},
	        {"/a/../..", NULL},
	        {"rel/x", NULL},
	        {"/a/b/..", "/a"},
	        {"/a/..", "/"},
	};
	char buf[1024];

	for (size_t i = 0; i < sizeof(norm) / sizeof(norm[0]); i++) {
		strcpy(buf, norm[i].in);
		bool ok = md_path_normalize(buf);
		CHECK(ok == (norm[i].out != NULL));
		if (ok && norm[i].out)
			CHECK(!strcmp(buf, norm[i].out));
	}

	FILE *f = fopen(wpath("lists/t.m3u"), "wb");
	/* BOM-less cp1251 "Песня", a drive letter, a URL, a comment, an over-long line */
	fputs("#EXTM3U\r\n\xcf\xe5\xf1\xed\xff.mp3\r\nC:\\Music\\a.mp3\r\nhttp://x/y.mp3\r\n", f);
	fputs("# comment\r\n  ..\\up\\b.mp3  \r\n/abs/c.mp3\r\n", f);
	for (int i = 0; i < 1100; i++)
		fputc('z', f);
	fputs("\nlast.flac", f);
	fclose(f);
	char out[4096] = "";
	CHECK(md_playlist_read(wpath("lists/t.m3u"), TAGS_LEGACY_CP1251, collect, out) == 4);
	snprintf(buf, sizeof(buf), "%s/lists/Песня.mp3|%s/up/b.mp3|/abs/c.mp3|%s/lists/last.flac|",
	        work, work, work);
	CHECK(!strcmp(out, buf));
	if (strcmp(out, buf))
		fprintf(stderr, "got  %s\nwant %s\n", out, buf);

	f = fopen(wpath("lists/u.m3u8"), "wb");
	fputs("\xef\xbb\xbf/a/\xc3\xa9.mp3\nb.mp3", f);
	fclose(f);
	out[0] = '\0';
	CHECK(md_playlist_read(wpath("lists/u.m3u8"), TAGS_LEGACY_CP1251, collect, out) == 2);
	snprintf(buf, sizeof(buf), "/a/é.mp3|%s/lists/b.mp3|", work);
	CHECK(!strcmp(out, buf));
	CHECK(md_playlist_read(wpath("lists/none.m3u"), 0, collect, out) < 0);
}

/* Power cuts */

struct snap {
	char *data;
	size_t n;
};

static struct snap slurp(const char *path) {
	struct snap sn = {NULL, 0};
	FILE *f = fopen(path, "rb");

	if (!f)
		return sn;
	fseek(f, 0, SEEK_END);
	sn.n = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	sn.data = malloc(sn.n + 1);
	if (fread(sn.data, 1, sn.n, f) != sn.n)
		sn.n = 0;
	fclose(f);
	return sn;
}

static void put_back(const char *path, const struct snap *sn) {
	FILE *f = fopen(path, "wb");
	CHECK(f && fwrite(sn->data, 1, sn->n, f) == sn->n);
	if (f)
		fclose(f);
}

static bool same(const struct snap *a, const struct snap *b) {
	return a->data && b->data && a->n == b->n && !memcmp(a->data, b->data, a->n);
}

#define CUT_FILES 2

struct cut_case {
	const char *name;
	char cache[200];
	const char *files[CUT_FILES]; /* names in the cache directory, NULL after the last */
	int (*fn)(void *ctx);
	void *ctx;
	/* After the reader's mediad_create: 0 = the old state, 1 = the new one, -1 = neither. */
	int (*state)(struct mediad *md);
};

static char *cache_file(const struct cut_case *c, const char *name, const char *suffix) {
	static char buf[2][MDX_PATH_MAX];
	static int k;
	k ^= 1;
	snprintf(buf[k], sizeof(buf[k]), "%s/%s%s", c->cache, name, suffix);
	return buf[k];
}

/*
 * The files of c hold the old version. Takes the new version from an uncut run of c->fn, then
 * runs it with a cut, a cut inside a write, and a failing call at every step. Each time a fresh
 * mediad must recover every file to its old or its new version and leave no .tmp.
 */
static void run_cut_case(struct cut_case *c) {
	struct snap old[CUT_FILES] = {{0}}, now[CUT_FILES] = {{0}};
	static const enum cut_mode modes[] = {CUT_STOP, CUT_HALF, CUT_FAIL};
	unsigned runs = 0, renamed_from_tmp = 0, kept_new = 0;
	struct player p = {0};
	int ret;

	for (int i = 0; i < CUT_FILES && c->files[i]; i++)
		old[i] = slurp(cache_file(c, c->files[i], ""));
	CHECK(cut_run(100000, CUT_STOP, c->fn, c->ctx, &ret) == CUT_NOT_REACHED && ret == 0);
	for (int i = 0; i < CUT_FILES && c->files[i]; i++) {
		now[i] = slurp(cache_file(c, c->files[i], ""));
		CHECK(old[i].data && now[i].data && !same(&old[i], &now[i]));
	}
	for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
		for (unsigned n = 1;; n++) {
			bool only_tmp = false;
			for (int i = 0; i < CUT_FILES && c->files[i]; i++) {
				put_back(cache_file(c, c->files[i], ""), &old[i]);
				unlink(cache_file(c, c->files[i], ".tmp"));
			}
			enum cut_result r = cut_run(n, modes[m], c->fn, c->ctx, &ret);
			CHECK(r != CUT_ERROR);
			for (int i = 0; i < CUT_FILES && c->files[i]; i++) {
				struct stat st;
				only_tmp |= stat(cache_file(c, c->files[i], ""), &st) != 0;
			}
			struct mediad *md = open_md_in(&p, c->cache);
			CHECK(md != NULL);
			int state = md ? c->state(md) : -1;
			bool all_new = true;
			for (int i = 0; i < CUT_FILES && c->files[i]; i++) {
				struct snap got = slurp(cache_file(c, c->files[i], ""));
				struct stat st;
				if (!same(&got, &old[i]) && !same(&got, &now[i]))
					fprintf(stderr, "%s: mode %zu step %u: %s is neither version\n", c->name, m, n,
					        c->files[i]);
				CHECK(same(&got, &old[i]) || same(&got, &now[i]));
				all_new &= same(&got, &now[i]);
				CHECK(stat(cache_file(c, c->files[i], ".tmp"), &st) != 0);
				free(got.data);
			}
			CHECK(state == 0 || state == 1);
			if (md) {
				md->qlen = 0; /* no save at destroy */
				mediad_destroy(md);
			}
			if (r == CUT_NOT_REACHED || (r == CUT_FAILED && ret == 0))
				CHECK(all_new && state == 1);
			if (r == CUT_NOT_REACHED)
				break;
			runs++;
			renamed_from_tmp += only_tmp && all_new;
			kept_new += all_new;
		}
	}
	printf("RESULT cuts %s runs=%u new=%u new_from_tmp=%u\n", c->name, runs, kept_new,
	        renamed_from_tmp);
	CHECK(runs > 3 && renamed_from_tmp > 0);
	for (int i = 0; i < CUT_FILES; i++) {
		free(old[i].data);
		free(now[i].data);
	}
}

static uint32_t cut_len[2];

static int queue_state(struct mediad *md) {
	struct mediad_now now;
	mediad_now(md, &now);
	return now.len == cut_len[0] ? 0 : now.len == cut_len[1] ? 1 : -1;
}

static int cut_save_state(void *ctx) {
	struct mediad *md = ctx;
	int ret = mediad_save_state(md);
	return md_writer_wait(&md->state_writer) && ret == MEDIAD_EOK ? 0 : 1;
}

static int index_state(struct mediad *md) {
	return md->generation == 1 ? 0 : md->generation == 2 ? 1 : -1;
}

static char cut_idx[MDX_PATH_MAX];

static int cut_index(void *ctx) {
	size_t peak;
	(void)ctx;
	return build(cut_idx, 300, 3, 2, &peak, NULL) == 0 ? 0 : 1;
}

static int pack_state(struct mediad *md) {
	return md->thumbs.n == 6 ? 0 : md->thumbs.n == 2 ? 1 : -1;
}

static int cut_compact(void *ctx) {
	static const uint32_t keep[] = {2, 4};
	return mdt_compact(ctx, keep, 2) == MDT_OK ? 0 : 1;
}

static void test_cuts(void) {
	struct cut_case c;
	struct player p = {0};
	size_t peak;
	uint32_t album;

	/* The queue and its state: an album of 10, then all 40 songs from the 4th, shuffled. */
	memset(&c, 0, sizeof(c));
	c.name = "queue";
	strcpy(c.cache, wpath("cut-queue"));
	mkdir(c.cache, 0755);
	snprintf(cut_idx, sizeof(cut_idx), "%s/library.idx", c.cache);
	CHECK(build(cut_idx, 40, 0, 1, &peak, NULL) == 0);
	struct mediad *md = open_md_in(&p, c.cache);
	CHECK(md != NULL);
	if (!md)
		return;
	CHECK(mediad_view_page(md, MDX_V_ALBUMS, MDX_NONE, 1, 1, &album) == 1);
	CHECK(mediad_queue_set(md, MDX_V_ALBUM_TRACKS, album, 0) == MEDIAD_EOK);
	cut_len[0] = md->qlen;
	CHECK(mediad_save_state(md) == MEDIAD_EOK);
	md_writer_wait(&md->state_writer); /* the cases fork */
	mediad_set_shuffle(md, true);
	CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 3) == MEDIAD_EOK);
	cut_len[1] = md->qlen;
	CHECK(cut_len[1] != cut_len[0]);
	c.files[0] = "queue.m3u8";
	c.fn = cut_save_state;
	c.ctx = md;
	c.state = queue_state;
	run_cut_case(&c);
	md->qlen = 0;
	mediad_destroy(md);

	/* The library index of a scan: 300 tracks (generation 1), then 200 (generation 2). */
	memset(&c, 0, sizeof(c));
	c.name = "index";
	strcpy(c.cache, wpath("cut-index"));
	mkdir(c.cache, 0755);
	snprintf(cut_idx, sizeof(cut_idx), "%s/library.idx", c.cache);
	CHECK(build(cut_idx, 300, 0, 1, &peak, NULL) == 0);
	c.files[0] = "library.idx";
	c.fn = cut_index;
	c.state = index_state;
	run_cut_case(&c);

	/* A compaction of the thumbnail pack: 6 covers, 2 kept. */
	memset(&c, 0, sizeof(c));
	c.name = "thumbs";
	strcpy(c.cache, wpath("cut-thumbs"));
	mkdir(c.cache, 0755);
	struct mediad_config cfg;
	mediad_config_default(&cfg);
	uint16_t px[36 * 36];
	char *pack = cache_file(&c, "thumbs.pack", "");
	unlink(pack);
	for (uint32_t key = 1; key <= 6; key++) {
		for (size_t i = 0; i < sizeof(px) / sizeof(px[0]); i++)
			px[i] = (uint16_t)(key * 1000 + i);
		CHECK(mdt_append(pack, cfg.thumb_sizes, key, px, sizeof(px) / sizeof(px[0])) == MDT_OK);
	}
	static char pack_path[MDX_PATH_MAX];
	strcpy(pack_path, pack);
	c.files[0] = "thumbs.pack";
	c.fn = cut_compact;
	c.ctx = pack_path;
	c.state = pack_state;
	run_cut_case(&c);
}

/* A cut between the two files: a new queue with the state of another one as long. */
static void test_mixed_queue(void) {
	struct player p = {0};
	struct mediad_now now;
	size_t peak;
	struct mediad *md = open_root(&p, "mixed", 10);
	CHECK(md != NULL);
	mediad_destroy(md);
	CHECK(build(wpath("mixed-cache/library.idx"), 200, 0, 1, &peak, NULL) == 0);
	/* The song playing in the old queue: not in the new one, then at another place in it. */
	static const uint32_t start[2][3] = {{4, 104, 0}, {104, 106, 3}};
	for (int i = 0; i < 2; i++) {
		md = open_root(&p, "mixed", 10);
		CHECK(md && mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, start[i][0]) == MEDIAD_EOK);
		uint32_t old = p.played;
		mediad_player_event(md, MEDIAD_PE_POSITION, 61234);
		CHECK(mediad_save_state(md) == MEDIAD_EOK);
		md_writer_wait(&md->state_writer);
		struct snap state = slurp(md->state_writer.path[!md->state_writer.at]);
		CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, start[i][1]) == MEDIAD_EOK);
		mediad_destroy(md);
		put_back(wpath("mixed-cache/queue.state"), &state);
		unlink(wpath("mixed-cache/queue.state2"));
		free(state.data);
		md = open_root(&p, "mixed", 10);
		mediad_now(md, &now);
		CHECK(now.len == 10 && now.pos == start[i][2]);
		CHECK((now.track == old) == (i == 1));
		CHECK(now.position_ms == (i ? 61234u : 0u));
		mediad_destroy(md);
	}
}

/* The state's two files: a save cut or failing anywhere leaves the state before it or the new one. */
static void test_state_cuts(void) {
	static const enum cut_mode modes[] = {CUT_STOP, CUT_HALF, CUT_FAIL};
	struct player p = {0};
	struct mediad_now now;
	size_t peak;
	unsigned older = 0, newer = 0;
	int ret;
	struct mediad *md = open_root(&p, "state", 10);
	CHECK(md != NULL);
	mediad_destroy(md);
	CHECK(build(wpath("state-cache/library.idx"), 20, 0, 1, &peak, NULL) == 0);
	md = open_root(&p, "state", 10);
	CHECK(md && mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 3) == MEDIAD_EOK);
	mediad_player_event(md, MEDIAD_PE_POSITION, 1000);
	mediad_destroy(md);
	uint32_t before = 1000;
	for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
		for (unsigned n = 1;; n++) {
			/* Shorter and longer than the file it goes into. */
			uint32_t then = before + 1000;
			md = open_root(&p, "state", 10);
			mediad_player_event(md, MEDIAD_PE_POSITION, then);
			enum cut_result r = cut_run(n, modes[m], cut_save_state, md, &ret);
			CHECK(r != CUT_ERROR);
			md->qlen = 0; /* no save at destroy */
			mediad_destroy(md);
			md = open_root(&p, "state", 10);
			mediad_now(md, &now);
			CHECK(now.len == 10 && now.pos == 3);
			CHECK(now.position_ms == before || now.position_ms == then);
			if (r == CUT_NOT_REACHED)
				CHECK(ret == 0 && now.position_ms == then);
			older += now.position_ms == before;
			newer += now.position_ms == then;
			before = now.position_ms;
			md->qlen = 0;
			mediad_destroy(md);
			if (r == CUT_NOT_REACHED)
				break;
		}
	}
	CHECK(older > 2 && newer > 2);
}

/* The state of a firmware that had one file and no sum: read, and followed by both. */
static void test_state_v1(void) {
	struct player p = {0};
	struct mediad_now now;
	struct mediad *md = open_root(&p, "state", 10);
	const char *at = wpath("state-cache/queue.state");
	CHECK(md && mediad_save_state(md) == MEDIAD_EOK && md_writer_wait(&md->state_writer));
	struct snap s = slurp(md->state_writer.path[!md->state_writer.at]);
	CHECK(s.data && s.n > 16);
	if (!s.data)
		return;
	uint32_t want = md->position_ms;
	md->qlen = 0;
	mediad_destroy(md);
	uint32_t one = 1;
	memcpy(s.data + 4, &one, sizeof(one));
	s.n -= 8;
	put_back(at, &s);
	free(s.data);
	unlink(wpath("state-cache/queue.state2"));
	for (int i = 0; i < 3; i++) {
		md = open_root(&p, "state", 10);
		mediad_now(md, &now);
		CHECK(now.len == 10 && now.pos == 3 && now.position_ms == want);
		mediad_player_event(md, MEDIAD_PE_POSITION, want = 7000u + (uint32_t)i);
		mediad_destroy(md);
	}
}

int main(int argc, char **argv) {
	size_t resident = 0, cur, peak;

	if (argc != 2) {
		fprintf(stderr, "usage: test_mediad WORKDIR\n");
		return 2;
	}
	char real[4096];
	mkdir(argv[1], 0755);
	if (!realpath(argv[1], real) || strlen(real) >= sizeof(work)) {
		fprintf(stderr, "%s: no such directory, or its path is too long\n", argv[1]);
		return 2;
	}
	strcpy(work, real);
	char prefix[24];
	snprintf(prefix, sizeof(prefix), "/fw89m%d.", (int)getpid());
	bus_set_prefix(prefix);
	test_index();
	test_index_damage();
	test_torn_cover();
	test_failed_scan();
	test_long_path();
	test_scan_memory();
	test_cover_retry();
	test_page_sizes();
	test_bad_songs();
	test_song_gone();
	test_song_read_error();
	test_videos();
	test_zone();
	test_queue_waits();
	test_save_position();
	test_queue_window();
	test_saved_names();
	test_state_cuts();
	test_state_v1();
	test_mixed_queue();
	test_queue(&resident);
	test_paths();
	test_cuts();
	mediad_mem_stats(&cur, &peak);
	CHECK(cur == 0);
	CHECK(resident <= 512 * 1024);
	printf("RESULT resident_bytes=%zu target=%u leaks=%zu\n", resident, 512 * 1024, cur);
	if (failures)
		fprintf(stderr, "%d check(s) failed\n", failures);
	return failures ? 1 : 0;
}
