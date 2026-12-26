/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "service.h"

#define MAX_DEPTH  12
#define COVER_NONE 0u
#define COVER_TODO UINT32_MAX

struct album_cover {
	uint32_t album_hash, length, key;
	bool retry;
};

struct scan {
	struct mdxb *b;
	unsigned root;
	bool local; /* the root's file system keeps local time */
	int depth, cover_rank;
	struct {
		DIR *d;
		size_t len;     /* of path for this directory */
		uint32_t cover; /* folder image key: COVER_TODO until needed */
		char cover_name[64];
	} st[MAX_DEPTH];
	char path[MDX_PATH_MAX];
	struct tags tags;
	struct tags_options opt;
	bool reparse;
	uint16_t *pixels;
	struct album_cover *amap;
	uint32_t amap_n, amap_cap;
	uint32_t *newkeys;
	uint32_t newkeys_n, newkeys_cap;
	uint64_t pack_bytes;
	bool pack_writable;
	struct timespec t0;
};

/* clang-format off */
static const char *const audio_ext[] = {
        ".mp3", ".m4a", ".m4b", ".mp4", ".aac", ".wav", ".amr", ".awb", ".mid", ".midi", ".kar",
        ".srt",
#if !defined(FW89_SGOLD_FULL) || !defined(FW89_RAMBOOT)
        ".flac", ".ogg", ".oga",
#endif
};
static const char *const cover_names[] = {"cover.jpg", "folder.jpg", "front.jpg", "albumart.jpg",
        "cover.jpeg", "folder.jpeg", "cover.png", "folder.png", "front.png"};

/* A tone and subtitles have the same extension. */
static bool srt_tone(const char *path) {
	char head[6];
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0)
		return false;
	bool tone = read(fd, head, sizeof(head)) == (ssize_t)sizeof(head) &&
	            !memcmp(head, "SRTF\0", sizeof(head));
	close(fd);
	return tone;
}

static bool ext_is(const char *name, const char *ext) {
	size_t n = strlen(name), k = strlen(ext);

	if (k >= n)
		return false;
	for (size_t i = 0; i < k; i++) {
		char c = name[n - k + i];
		if (c >= 'A' && c <= 'Z')
			c = (char)(c + 32);
		if (c != ext[i])
			return false;
	}
	return true;
}

static bool name_is_nocase(const char *a, const char *b) {
	for (; *a && *b; a++, b++) {
		char c = *a;
		if (c >= 'A' && c <= 'Z')
			c = (char)(c + 32);
		if (c != *b)
			return false;
	}
	return *a == *b;
}

static uint32_t elapsed_ms(const struct timespec *t0) {
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)((t.tv_sec - t0->tv_sec) * 1000 + (t.tv_nsec - t0->tv_nsec) / 1000000);
}

/* A missing optional root is normal, and a path longer than the system takes (NuttX's
   CONFIG_PATH_MAX) is only that entry's trouble. Another error must not replace the index. */
static bool skippable(int err) {
	return err == ENOENT || err == ENAMETOOLONG;
}

static int push_dir(struct scan *s) {
	int depth = s->depth + 1;
	if (depth >= MAX_DEPTH)
		return 0;
	DIR *d = opendir(s->path);
	if (!d)
		return skippable(errno) ? 0 : -1;
	s->st[depth].d = d;
	s->st[depth].len = strlen(s->path);
	s->st[depth].cover = COVER_TODO;
	s->st[depth].cover_name[0] = '\0';
	s->cover_rank = (int)(sizeof(cover_names) / sizeof(cover_names[0]));
	s->depth = depth;
	return 1;
}

static void pop_dir(struct scan *s) {
	closedir(s->st[s->depth].d);
	s->st[s->depth].d = NULL;
	s->depth--;
	if (s->depth >= 0)
		s->path[s->st[s->depth].len] = '\0';
}

static bool key_known(struct mediad *md, struct scan *s, uint32_t key) {
	if (mdt_mask(&md->thumbs, key))
		return true;
	for (uint32_t i = 0; i < s->newkeys_n; i++)
		if (s->newkeys[i] == key)
			return true;
	return false;
}

static void key_add(struct scan *s, uint32_t key) {
	if (s->newkeys_n == s->newkeys_cap) {
		uint32_t cap = s->newkeys_cap ? s->newkeys_cap * 2 : 32;
		uint32_t *k = md_realloc(s->newkeys, cap * sizeof(*k));
		if (!k)
			return;
		s->newkeys = k;
		s->newkeys_cap = cap;
	}
	s->newkeys[s->newkeys_n++] = key;
}

/* Decodes a picture into the pack. The reader is called twice: hashing, then decoding. */
struct src {
	int kind; /* 0: picture stream, 1: file */
	struct tags_picture_stream ps;
	const struct tags_io *io;
	const struct tags_picture *pic;
	int fd;
	uint32_t left;
	bool io_error; /* the file couldn't be read, unlike a picture cut short */
	bool retry;    /* no cover now, but the picture may be fine */
};
/* clang-format on */

static uint32_t file_size(int fd) {
	struct stat st;
	return fstat(fd, &st) == 0 && (uint64_t)st.st_size <= UINT32_MAX ? (uint32_t)st.st_size : 0;
}

static long src_read(void *ctx, void *buf, size_t n) {
	struct src *r = ctx;

	if (r->kind == 0)
		return (long)tags_picture_read(&r->ps, buf, n);
	if (n > r->left)
		n = r->left;
	ssize_t k = read(r->fd, buf, n);
	if (k > 0)
		r->left -= (uint32_t)k;
	return (long)k;
}

static ssize_t song_pread(void *ctx, void *buf, size_t n, uint64_t off) {
	struct src *r = ctx;
	ssize_t got = pread(r->fd, buf, n, (off_t)off);
	if (got < 0)
		r->io_error = true;
	return got;
}

static void src_rewind(struct src *r) {
	if (r->kind == 0) {
		tags_picture_open(&r->ps, r->io, r->pic);
	} else {
		lseek(r->fd, 0, SEEK_SET);
		r->left = file_size(r->fd);
	}
}

static uint32_t cover_from(
        struct mediad *md, struct scan *s, struct src *r, int mime, uint32_t size) {
	uint8_t buf[512];
	uint32_t h = MDX_HASH_INIT;
	long n;
	int ret;

	src_rewind(r);
	while ((n = src_read(r, buf, sizeof(buf))) > 0)
		h = md_fnv(h, buf, (size_t)n);
	if (n < 0) {
		r->retry = r->io_error;
		return COVER_NONE;
	}
	if (h == 0)
		h = 1;
	if (key_known(md, s, h))
		return h;
	r->retry = true;
	if (!s->pack_writable)
		return COVER_NONE;
	if (!s->pixels) {
		s->pixels = md_alloc(md_thumb_pixels(&md->tc) * sizeof(uint16_t));
		if (!s->pixels)
			return COVER_NONE;
	}
	src_rewind(r);
	ret = md_thumb_decode(&md->tc, mime, size, src_read, r, s->pixels);
	if (ret != MDT_OK) {
		md->stats.covers_failed++;
		r->retry = ret == MDT_ERR_NOMEM || r->io_error;
		return COVER_NONE;
	}
	size_t all = md_thumb_pixels(&md->tc), n_px = all;
	if (s->pack_bytes + all * 2 > md->cfg.thumb_pack_budget)
		n_px = all - (size_t)md->tc.sizes[MDT_PLAYER] * md->tc.sizes[MDT_PLAYER];
	if (mdt_append(md->pack_path, md->tc.sizes, h, s->pixels, n_px) != MDT_OK) {
		s->pack_writable = false;
		return COVER_NONE;
	}
	r->retry = false;
	s->pack_bytes += sizeof(struct mdt_record) + n_px * 2;
	key_add(s, h);
	md->stats.covers_new++;
	return h;
}

static uint32_t folder_cover(struct mediad *md, struct scan *s) {
	char p[MDX_PATH_MAX];
	struct src r;
	uint8_t head[8];
	int mime;
	size_t len = s->st[s->depth].len;

	if (s->st[s->depth].cover != COVER_TODO)
		return s->st[s->depth].cover;
	s->st[s->depth].cover = COVER_NONE;
	if (!s->st[s->depth].cover_name[0] || len + 1 + strlen(s->st[s->depth].cover_name) >= sizeof(p))
		return COVER_NONE;
	memcpy(p, s->path, len);
	p[len] = '/';
	strcpy(p + len + 1, s->st[s->depth].cover_name);
	memset(&r, 0, sizeof(r));
	r.kind = 1;
	r.fd = open(p, O_RDONLY);
	if (r.fd < 0)
		return COVER_NONE;
	if (pread(r.fd, head, sizeof(head), 0) == (ssize_t)sizeof(head)) {
		mime = head[0] == 0xFF && head[1] == 0xD8 ? TAGS_MIME_JPEG
		       : memcmp(head, "\x89PNG", 4) == 0  ? TAGS_MIME_PNG
		                                          : TAGS_MIME_OTHER;
		if (mime != TAGS_MIME_OTHER)
			s->st[s->depth].cover = cover_from(md, s, &r, mime, file_size(r.fd));
	}
	close(r.fd);
	return s->st[s->depth].cover;
}

static uint32_t embedded_cover(
        struct mediad *md, struct scan *s, const char *path, bool *retry) {
	const struct tags *t = &s->tags;
	struct tags_io io;
	struct src r;
	uint32_t ah, key;
	int fd;

	/* The tracks of an album usually carry the same picture: decode it once. */
	ah = mdx_text_hash(t->album[0] ? t->album : s->path, MDX_HASH_INIT);
	ah = mdx_text_hash(t->album_artist[0] ? t->album_artist : t->artist, ah);
	for (uint32_t i = 0; i < s->amap_n; i++) {
		if (s->amap[i].album_hash == ah && s->amap[i].length == t->picture.length) {
			*retry = s->amap[i].retry;
			return s->amap[i].key;
		}
	}
	*retry = true;
	fd = open(path, O_RDONLY);
	if (fd < 0)
		return COVER_NONE;
	struct stat st;
	if (fstat(fd, &st) != 0) {
		close(fd);
		return COVER_NONE;
	}
	io.pread = song_pread;
	io.ctx = &r;
	io.size = (uint64_t)st.st_size;
	memset(&r, 0, sizeof(r));
	r.kind = 0;
	r.fd = fd;
	r.io = &io;
	r.pic = &t->picture;
	key = cover_from(md, s, &r, t->picture.mime, t->picture.length);
	*retry = r.retry;
	close(fd);
	if (s->amap_n == s->amap_cap) {
		uint32_t cap = s->amap_cap ? s->amap_cap * 2 : 32;
		struct album_cover *a = md_realloc(s->amap, cap * sizeof(*a));
		if (!a)
			return key;
		s->amap = a;
		s->amap_cap = cap;
	}
	s->amap[s->amap_n++] = (struct album_cover){ah, t->picture.length, key, r.retry};
	return key;
}

ssize_t md_fd_pread(void *ctx, void *buf, size_t n, uint64_t off) {
	return pread(*(int *)ctx, buf, n, (off_t)off);
}

/* Reuses what the old index knows when the file is unchanged. */
static bool reuse(struct mediad *md, struct scan *s, const char *name, const struct stat *st) {
	struct mdx *x = &md->idx;
	struct mdx_track t;
	struct mdx_artist ar;
	struct mdx_album al;
	struct mdx_genre g;
	uint32_t id;
	char title[TAGS_TEXT_MAX], artist[TAGS_TEXT_MAX], aa[TAGS_TEXT_MAX], album[TAGS_TEXT_MAX];
	char genre[TAGS_GENRE_MAX];

	if (s->reparse || !mdx_is_open(x) || mdx_find_path(x, s->path, &id) != MDX_OK ||
	        mdx_track(x, id, &t) != MDX_OK || t.size != (uint32_t)st->st_size ||
	        t.mtime != (uint32_t)st->st_mtime || (t.flags & MDX_TF_RETRY) ||
	        ((t.flags & MDX_TF_COVER_EMBEDDED) && !key_known(md, s, t.cover)))
		return false;
	if (mdx_artist(x, t.artist, &ar) || mdx_album(x, t.album, &al) || mdx_genre(x, t.genre, &g))
		return false;
	title[0] = '\0';
	if (!(t.flags & MDX_TF_TITLE_FROM_NAME))
		mdx_string(x, t.title, title, sizeof(title));
	mdx_string(x, ar.name, artist, sizeof(artist));
	mdx_string(x, al.name, album, sizeof(album));
	aa[0] = '\0';
	if (t.album) {
		struct mdx_artist a2;
		if (mdx_artist(x, al.artist, &a2) == MDX_OK)
			mdx_string(x, a2.name, aa, sizeof(aa));
	}
	mdx_string(x, g.name, genre, sizeof(genre));
	struct mdxb_entry e = {
	        .folder = s->path,
	        .name = name,
	        .title = title,
	        .artist = artist,
	        .album_artist = aa,
	        .album = album,
	        .genre = genre,
	        .size = t.size,
	        .mtime = t.mtime,
	        .duration_ms = t.duration_ms,
	        .cover = t.cover,
	        .year = t.year,
	        .bitrate_kbps = t.bitrate_kbps,
	        .track_no = t.track_no,
	        .flags = (uint16_t)(t.flags & ~MDX_TF_TITLE_FROM_NAME),
	        .tag_types = t.tag_types,
	        .disc_no = t.disc_no,
	        .format = t.format,
	};
	/* A folder image may have come or gone next to an unchanged file. */
	if (!(e.flags & MDX_TF_COVER_EMBEDDED)) {
		e.flags &= (uint16_t)~MDX_TF_COVER_FOLDER;
		e.cover = folder_cover(md, s);
		if (e.cover)
			e.flags |= MDX_TF_COVER_FOLDER;
	}
	/* folder is the directory part of s->path */
	size_t len = s->st[s->depth].len;
	char saved = s->path[len];
	s->path[len] = '\0';
	int r = mdxb_add(s->b, &e);
	s->path[len] = saved;
	if (r == 0)
		md->stats.reused++;
	return r == 0;
}

static void audio_file(struct mediad *md, struct scan *s, const char *name, const struct stat *st) {
	struct tags *t = &s->tags;
	uint16_t flags = 0;
	uint32_t cover = 0;
	size_t len = s->st[s->depth].len;

	md->stats.audio++;
	if (reuse(md, s, name, st))
		return;
	int r = tags_read_path(s->path, &s->opt, t);
	md->stats.parsed++;
	if (r != TAGS_OK) {
		flags |= MDX_TF_UNREADABLE;
		md->stats.unreadable++;
		if (r == TAGS_ERR_IO)
			flags |= MDX_TF_RETRY;
	}
	if (t->damaged)
		flags |= MDX_TF_DAMAGED;
	if (t->has_picture) {
		bool retry;
		cover = embedded_cover(md, s, s->path, &retry);
		if (cover)
			flags |= MDX_TF_COVER_EMBEDDED;
		else if (retry)
			flags |= MDX_TF_RETRY;
	}
	if (!cover) {
		cover = folder_cover(md, s);
		if (cover)
			flags |= MDX_TF_COVER_FOLDER;
	}
	s->path[len] = '\0';
	struct mdxb_entry e = {
	        .folder = s->path,
	        .name = name,
	        .title = t->title,
	        .artist = t->artist,
	        .album_artist = t->album_artist,
	        .album = t->album,
	        .genre = t->genre,
	        .size = (uint32_t)st->st_size,
	        .mtime = (uint32_t)st->st_mtime,
	        .duration_ms = t->duration_ms,
	        .cover = cover,
	        .year = t->year,
	        .bitrate_kbps = (uint16_t)(t->bitrate / 1000 > 0xFFFF ? 0xFFFF : t->bitrate / 1000),
	        .track_no = t->track,
	        .flags = flags,
	        .tag_types = t->tag_types,
	        .disc_no = (uint8_t)(t->disc > 255 ? 255 : t->disc),
	        .format = t->format,
	};
	mdxb_add(s->b, &e);
	s->path[len] = '/';
}

int md_scan_start(struct mediad *md) {
	struct scan *s;

	if (md->scan)
		return MEDIAD_EBUSY;
	s = md_calloc(1, sizeof(*s));
	if (!s)
		return MEDIAD_ENOMEM;
	s->b = mdxb_new(md->cfg.max_tracks);
	if (!s->b) {
		md_free(s);
		return MEDIAD_ENOMEM;
	}
	s->depth = -1;
	tags_options_default(&s->opt);
	s->opt.legacy = md->cfg.legacy;
	s->reparse = md->reparse;
	md->reparse = false;
	s->opt.max_picture = md->cfg.thumb_max_input;
	s->pack_writable = mdt_prepare_append(&md->thumbs, md->pack_path);
	s->pack_bytes = md->thumbs.file_size;
	clock_gettime(CLOCK_MONOTONIC, &s->t0);
	memset(&md->stats, 0, sizeof(md->stats));
	md->stats.running = true;
	md->scan = s;
	return MEDIAD_EOK;
}

static void scan_free(struct mediad *md) {
	struct scan *s = md->scan;

	while (s->depth >= 0)
		pop_dir(s);
	mdxb_free(s->b);
	md_free(s->pixels);
	md_free(s->amap);
	md_free(s->newkeys);
	md_free(s);
	md->scan = NULL;
	md->stats.running = false;
}

/* Ends a scan without a new index: the next one still has to do what this one was asked to. */
static int scan_failed(struct mediad *md, int err) {
	md->reparse |= md->scan->reparse;
	scan_free(md);
	return err;
}

void md_scan_abort(struct mediad *md) {
	if (md->scan)
		scan_failed(md, 0);
}

static int finish(struct mediad *md) {
	struct scan *s = md->scan;
	struct mdx now;
	uint32_t n_covers;
	const uint32_t *covers;

	struct mdxb_remap remap = {&md->idx, md->items, md->qlen, NULL};
	if (md->qlen)
		remap.ids = md_alloc(md->qlen * sizeof(*remap.ids));
	if ((md->qlen && !remap.ids) || mdxb_write(s->b, md->idx_path, md->generation + 1, &remap)) {
		md_free(remap.ids);
		return scan_failed(md, MEDIAD_EIO);
	}
	covers = mdxb_covers(s->b, &n_covers);
	mdt_close(&md->thumbs);
	mdt_open(&md->thumbs, md->pack_path);
	if (covers && md->thumbs.n > 0 &&
	        mdt_garbage(&md->thumbs, covers, n_covers) * 2 > md->thumbs.file_size) {
		mdt_close(&md->thumbs);
		mdt_compact(md->pack_path, covers, n_covers);
		mdt_open(&md->thumbs, md->pack_path);
	}
	md->stats.elapsed_ms = elapsed_ms(&s->t0);
	bool reparse = s->reparse;
	scan_free(md);

	if (mdx_open(&now, md->idx_path) != MDX_OK) {
		md->reparse |= reparse;
		md_free(remap.ids);
		return MEDIAD_EIO;
	}
	mdx_close(&md->idx);
	md->idx = now;
	md->generation = now.h.generation;
	md_queue_remap(md, remap.ids);
	md_free(remap.ids);
	/* There was no index to find its songs in at the start, or their drive was out. */
	if ((md->queue_unread || (md->queue_held && md_queue_back(md))) &&
	        md_queue_load(md) == MEDIAD_EOK)
		md_notify_now(md);
	if (md->cfg.events && md->cfg.events->library_changed)
		md->cfg.events->library_changed(
		        md->cfg.events_ctx, md->generation, now.h.count[MDX_T_TRACKS]);
	return MEDIAD_EOK;
}

int md_scan_step(struct mediad *md, unsigned budget) {
	struct scan *s = md->scan;
	struct dirent *e;
	struct stat st;

	if (!s)
		return 0;
	while (budget > 0) {
		budget--;
		if (s->depth < 0) {
			if (s->root >= md->n_roots)
				return finish(md);
			strcpy(s->path, md->roots[s->root++]);
			s->local = md->cfg.local_root && !strcmp(s->path, md->cfg.local_root);
			int opened = push_dir(s);
			if (opened < 0)
				goto io_error;
			if (opened)
				md->stats.dirs++;
			continue;
		}
		errno = 0;
		e = readdir(s->st[s->depth].d);
		if (!e && errno)
			goto io_error;
		/* Finish finding the cover before descending into subdirectories. */
		if (s->cover_rank >= 0) {
			if (!e) {
				rewinddir(s->st[s->depth].d);
				s->cover_rank = -1;
			} else {
				for (int i = 0; i < s->cover_rank; i++) {
					if (name_is_nocase(e->d_name, cover_names[i])) {
						strcpy(s->st[s->depth].cover_name, e->d_name);
						s->cover_rank = i;
						break;
					}
				}
			}
			continue;
		}
		if (!e) {
			pop_dir(s);
			continue;
		}
		const char *name = e->d_name;
		size_t len = s->st[s->depth].len, n = strlen(name);
		if (name[0] == '.' || len + 1 + n >= sizeof(s->path))
			continue;
		bool audio = false;
		for (size_t i = 0; i < sizeof(audio_ext) / sizeof(audio_ext[0]); i++)
			audio |= ext_is(name, audio_ext[i]);
		bool list = ext_is(name, ".m3u") || ext_is(name, ".m3u8");
		/* A look-up for each of thousands of pictures would keep the card from the UI. */
		if (e->d_type == DT_REG && !audio && !list) {
			md->stats.files++;
			continue;
		}
		s->path[len] = '/';
		memcpy(s->path + len + 1, name, n + 1);
		if (stat(s->path, &st) != 0) {
			if (!skippable(errno))
				goto io_error;
			s->path[len] = '\0';
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			int opened = push_dir(s);
			if (opened < 0)
				goto io_error;
			if (opened)
				md->stats.dirs++;
			else
				s->path[len] = '\0';
			continue;
		}
		if (S_ISREG(st.st_mode)) {
			if (s->local)
				st.st_mtime = md->cfg.local_time(st.st_mtime);
			md->stats.files++;
			if (audio && ext_is(name, ".srt") && !srt_tone(s->path))
				audio = false;
			if (audio && mdxb_tracks(s->b) < md->cfg.max_tracks) {
				char nm[256];
				memcpy(nm, name, n + 1 < sizeof(nm) ? n + 1 : sizeof(nm));
				nm[sizeof(nm) - 1] = '\0';
				audio_file(md, s, nm, &st);
			} else if (list && md->stats.playlists < md->cfg.max_tracks) {
				s->path[len] = '\0';
				if (mdxb_add_playlist(s->b, s->path, name) == 0)
					md->stats.playlists++;
			}
			if (mdxb_out_of_memory(s->b)) {
				printf("mediad: scan out of memory at %u tracks\n", (unsigned)mdxb_tracks(s->b));
				return scan_failed(md, MEDIAD_ENOMEM);
			}
		}
		s->path[len] = '\0';
	}
	md->stats.elapsed_ms = elapsed_ms(&s->t0);
	return 1;

io_error:
	printf("mediad: scan of %s failed %d\n", s->path, -errno);
	return scan_failed(md, MEDIAD_EIO);
}
