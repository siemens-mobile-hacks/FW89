/* SPDX-License-Identifier: MIT */
/*
 * Drives mediad's core on the host for test_library.py:
 *   mediatool scan [--legacy cp1251] [--compact] [--budget N] CACHE ROOT...
 *   mediatool dump [--legacy cp1251] [--compact] CACHE
 *   mediatool thumb CACHE KEY
 *   mediatool cover [--bg RRGGBB] IMAGE
 *   mediatool fit IMAGE W H X,Y...   (mediad/image.h: the colours at the points X,Y)
 * Output is JSON on stdout.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "internal.h"
#include "mediad/image.h"
#include "mediad/mediad.h"

static void json_str(const char *s) {
	putchar('"');
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\')
			printf("\\%c", c);
		else if (c < 0x20)
			printf("\\u%04x", c);
		else
			putchar(c);
	}
	putchar('"');
}

static void config(struct mediad_config *cfg, const char *cache, bool compact) {
	mediad_config_default(cfg);
	cfg->cache_dir = cache;
	cfg->playlist_dir = cache;
	cfg->seed = 89;
	if (compact) {
		cfg->thumb_sizes[MDT_THUMB] = 22;
		cfg->thumb_sizes[MDT_WIDGET] = 28;
		cfg->thumb_sizes[MDT_PLAYER] = 56;
	}
}

struct opts {
	uint8_t legacy;
	bool compact;
	unsigned budget;
};

/* Leading options; returns how many arguments they took, or -1. */
static int parse_opts(int argc, char **argv, struct opts *o) {
	int i = 0;

	o->legacy = TAGS_LEGACY_LATIN1;
	o->compact = false;
	o->budget = 16;
	while (i < argc && argv[i][0] == '-') {
		if (!strcmp(argv[i], "--legacy") && i + 1 < argc) {
			o->legacy = !strcmp(argv[i + 1], "cp1251") ? TAGS_LEGACY_CP1251 : TAGS_LEGACY_LATIN1;
			i += 2;
		} else if (!strcmp(argv[i], "--budget") && i + 1 < argc) {
			o->budget = (unsigned)atoi(argv[i + 1]);
			i += 2;
		} else if (!strcmp(argv[i], "--compact")) {
			o->compact = true;
			i++;
		} else {
			return -1;
		}
	}
	return i;
}

static int cmd_scan(int argc, char **argv) {
	struct mediad_config cfg;
	struct mediad_scan_stats st;
	struct mediad *md;
	struct opts o;
	unsigned roots = 0;
	size_t cur, peak, idle;
	int i = parse_opts(argc, argv, &o), r;

	if (i < 0 || argc - i < 2)
		return 64;
	config(&cfg, argv[i++], o.compact);
	cfg.legacy = o.legacy;
	for (; i < argc && roots < MEDIAD_MAX_ROOTS - 1; i++)
		cfg.roots[roots++] = argv[i];
	md = mediad_create(&cfg);
	if (!md)
		return 1;
	mediad_mem_stats(&idle, &peak);
	mediad_mem_reset_peak();
	if (mediad_scan_start(md) != MEDIAD_EOK)
		return 1;
	while ((r = mediad_scan_step(md, o.budget)) > 0)
		;
	mediad_scan_stats(md, &st);
	mediad_mem_stats(&cur, &peak);
	printf("{\"status\": %d, \"dirs\": %u, \"files\": %u, \"audio\": %u, \"parsed\": %u, "
	       "\"reused\": %u, \"unreadable\": %u, \"playlists\": %u, \"covers_new\": %u, "
	       "\"covers_failed\": %u, \"elapsed_ms\": %u, \"generation\": %u, \"tracks\": %u, "
	       "\"mem_before\": %zu, \"mem_peak\": %zu, \"mem_after\": %zu}\n",
	        r, st.dirs, st.files, st.audio, st.parsed, st.reused, st.unreadable, st.playlists,
	        st.covers_new, st.covers_failed, st.elapsed_ms, mediad_index(md)->h.generation,
	        mdx_count(mediad_index(md), MDX_T_TRACKS), idle, peak, cur);
	mediad_destroy(md);
	return r == 0 ? 0 : 1;
}

static void name_of(struct mdx *x, uint32_t off) {
	char buf[MDX_PATH_MAX];

	mdx_string(x, off, buf, sizeof(buf));
	json_str(buf);
}

static void ids(struct mediad *md, uint32_t view, uint32_t parent) {
	uint32_t page[MEDIAD_PAGE_MAX], off = 0, n;

	putchar('[');
	while ((n = mediad_view_page(md, view, parent, off, MEDIAD_PAGE_MAX, page)) > 0) {
		for (uint32_t i = 0; i < n; i++)
			printf("%s%u", off + i ? ", " : "", page[i]);
		off += n;
	}
	putchar(']');
}

static int cmd_dump(int argc, char **argv) {
	struct mediad_config cfg;
	struct mediad *md;
	struct mdx *x;
	char path[MDX_PATH_MAX];
	struct opts o;
	int skip = parse_opts(argc, argv, &o);

	if (skip < 0 || argc - skip != 1)
		return 64;
	config(&cfg, argv[skip], o.compact);
	cfg.legacy = o.legacy;
	md = mediad_create(&cfg);
	if (!md)
		return 1;
	x = mediad_index(md);
	if (!mdx_is_open(x)) {
		mediad_destroy(md);
		return 1;
	}
	printf("{\"generation\": %u, \"tracks\": [", x->h.generation);
	for (uint32_t i = 0; i < mdx_count(x, MDX_T_TRACKS); i++) {
		struct mdx_track t;
		struct mdx_artist ar, aa;
		struct mdx_album al;
		struct mdx_genre g;
		mdx_track(x, i, &t);
		mdx_artist(x, t.artist, &ar);
		mdx_album(x, t.album, &al);
		mdx_artist(x, al.artist, &aa);
		mdx_genre(x, t.genre, &g);
		mdx_track_path(x, i, path, sizeof(path));
		printf("%s\n {\"id\": %u, \"path\": ", i ? "," : "", i);
		json_str(path);
		printf(", \"title\": ");
		name_of(x, t.title);
		printf(", \"artist\": ");
		name_of(x, ar.name);
		printf(", \"album\": ");
		name_of(x, al.name);
		printf(", \"album_id\": %u, \"album_artist\": ", t.album);
		name_of(x, aa.name);
		printf(", \"genre\": ");
		name_of(x, g.name);
		printf(", \"year\": %u, \"track\": %u, \"disc\": %u, \"duration_ms\": %u, "
		       "\"bitrate\": %u, \"cover\": %u, \"flags\": %u, \"format\": %u, \"size\": %u, "
		       "\"mtime\": %u}",
		        t.year, t.track_no, t.disc_no, t.duration_ms, t.bitrate_kbps, t.cover, t.flags,
		        t.format, t.size, t.mtime);
	}
	printf("],\n \"songs\": ");
	ids(md, MDX_V_SONGS, MDX_NONE);
	printf(",\n \"artists\": [");
	uint32_t n = mdx_view_count(x, MDX_V_ARTISTS, MDX_NONE);
	for (uint32_t i = 0; i < n; i++) {
		uint32_t id;
		struct mdx_artist a;
		mdx_view_page(x, MDX_V_ARTISTS, MDX_NONE, i, 1, &id);
		mdx_artist(x, id, &a);
		printf("%s\n {\"id\": %u, \"name\": ", i ? "," : "", id);
		name_of(x, a.name);
		printf(", \"tracks\": %u, \"albums\": ", a.tracks);
		ids(md, MDX_V_ARTIST_ALBUMS, id);
		putchar('}');
	}
	printf("],\n \"albums\": [");
	n = mdx_view_count(x, MDX_V_ALBUMS, MDX_NONE);
	for (uint32_t i = 0; i < n; i++) {
		uint32_t id;
		struct mdx_album a;
		mdx_view_page(x, MDX_V_ALBUMS, MDX_NONE, i, 1, &id);
		mdx_album(x, id, &a);
		printf("%s\n {\"id\": %u, \"name\": ", i ? "," : "", id);
		name_of(x, a.name);
		printf(", \"artist\": %u, \"year\": %u, \"cover\": %u, \"duration_ms\": %u, "
		       "\"tracks\": ",
		        a.artist, a.year, a.cover, a.duration_ms);
		ids(md, MDX_V_ALBUM_TRACKS, id);
		putchar('}');
	}
	printf("],\n \"genres\": [");
	n = mdx_view_count(x, MDX_V_GENRES, MDX_NONE);
	for (uint32_t i = 0; i < n; i++) {
		uint32_t id;
		struct mdx_genre g;
		mdx_view_page(x, MDX_V_GENRES, MDX_NONE, i, 1, &id);
		mdx_genre(x, id, &g);
		printf("%s\n {\"id\": %u, \"name\": ", i ? "," : "", id);
		name_of(x, g.name);
		printf(", \"tracks\": ");
		ids(md, MDX_V_GENRE_TRACKS, id);
		putchar('}');
	}
	printf("],\n \"folders\": [");
	n = mdx_view_count(x, MDX_V_FOLDERS, MDX_NONE);
	for (uint32_t i = 0; i < n; i++) {
		uint32_t id;
		struct mdx_folder f;
		mdx_view_page(x, MDX_V_FOLDERS, MDX_NONE, i, 1, &id);
		mdx_folder(x, id, &f);
		printf("%s\n {\"id\": %u, \"path\": ", i ? "," : "", id);
		name_of(x, f.path);
		printf(", \"tracks\": ");
		ids(md, MDX_V_FOLDER_TRACKS, id);
		putchar('}');
	}
	printf("],\n \"playlists\": [");
	n = mdx_view_count(x, MDX_V_PLAYLISTS, MDX_NONE);
	for (uint32_t i = 0; i < n; i++) {
		uint32_t id;
		struct mdx_playlist p;
		mdx_view_page(x, MDX_V_PLAYLISTS, MDX_NONE, i, 1, &id);
		mdx_playlist(x, id, &p);
		printf("%s\n {\"id\": %u, \"name\": ", i ? "," : "", id);
		name_of(x, p.name);
		printf(", \"path\": ");
		name_of(x, p.path);
		printf(", \"tracks\": ");
		ids(md, MEDIAD_V_PLAYLIST_TRACKS, id);
		putchar('}');
	}
	printf("]}\n");
	mediad_destroy(md);
	return 0;
}

static void rgb(uint16_t p, int out[3]) {
	out[0] = ((p >> 11) & 31) * 255 / 31;
	out[1] = ((p >> 5) & 63) * 255 / 63;
	out[2] = (p & 31) * 255 / 31;
}

/* Prints, per size, the edge and the colours at the centres of the four quadrants. */
static void quadrants(const uint16_t *px, unsigned edge) {
	printf("{\"edge\": %u, \"quadrants\": [", edge);
	for (int q = 0; q < 4; q++) {
		unsigned x = (q & 1) ? edge * 3 / 4 : edge / 4, y = (q & 2) ? edge * 3 / 4 : edge / 4;
		int c[3];
		rgb(px[y * edge + x], c);
		printf("%s[%d, %d, %d]", q ? ", " : "", c[0], c[1], c[2]);
	}
	printf("]}");
}

static int cmd_thumb(int argc, char **argv) {
	struct mdt t;
	char path[MDX_PATH_MAX];
	uint16_t *px;

	if (argc != 2)
		return 64;
	snprintf(path, sizeof(path), "%s/thumbs.pack", argv[0]);
	if (mdt_open(&t, path) != MDT_OK)
		return 1;
	uint32_t key = (uint32_t)strtoul(argv[1], NULL, 0);
	px = malloc(512 * 512 * 2);
	printf("{\"mask\": %u, \"sizes\": [", mdt_mask(&t, key));
	for (unsigned s = 0; s < MDT_SIZES; s++) {
		int edge = mdt_get(&t, key, s, px, 512 * 512);
		if (s)
			printf(", ");
		if (edge < 0)
			printf("null");
		else
			quadrants(px, (unsigned)edge);
	}
	printf("]}\n");
	free(px);
	mdt_close(&t);
	return 0;
}

struct file_src {
	int fd;
};

static long file_read(void *ctx, void *buf, size_t n) {
	return (long)read(((struct file_src *)ctx)->fd, buf, n);
}

static int cmd_cover(int argc, char **argv) {
	static const char *const err[] = {
	        "ok", "io", "format", "missing", "too_big", "decode", "nomem"};
	struct mediad_config cfg;
	struct md_thumb_cfg tc;
	struct file_src src;
	uint8_t head[4] = {0};
	uint16_t *px;
	int i = 0, r;

	config(&cfg, "/", false);
	memset(&tc, 0, sizeof(tc));
	if (argc >= 2 && !strcmp(argv[0], "--bg")) {
		tc.bg = (uint32_t)strtoul(argv[1], NULL, 16);
		i = 2;
	}
	if (argc - i != 1)
		return 64;
	memcpy(tc.sizes, cfg.thumb_sizes, sizeof(tc.sizes));
	tc.png_max_pixels = cfg.thumb_png_max_pixels;
	tc.jpeg_max_pixels = cfg.thumb_jpeg_max_pixels;
	tc.max_input = cfg.thumb_max_input;
	src.fd = open(argv[i], O_RDONLY);
	if (src.fd < 0 || read(src.fd, head, sizeof(head)) < 0 || lseek(src.fd, 0, SEEK_SET) != 0)
		return 1;
	px = md_alloc(md_thumb_pixels(&tc) * 2);
	size_t before, peak;
	mediad_mem_stats(&before, &peak);
	mediad_mem_reset_peak();
	off_t size = lseek(src.fd, 0, SEEK_END);
	lseek(src.fd, 0, SEEK_SET);
	r = md_thumb_decode(&tc, head[0] == 0xFF ? TAGS_MIME_JPEG : TAGS_MIME_PNG, (size_t)size,
	        file_read, &src, px);
	mediad_mem_stats(&before, &peak);
	printf("{\"result\": \"%s\", \"mem_peak\": %zu, \"sizes\": [", err[r < 0 ? -r : 0], peak);
	if (r == MDT_OK) {
		const uint16_t *p = px;
		for (int s = 0; s < MDT_SIZES; s++) {
			if (s)
				printf(", ");
			quadrants(p, tc.sizes[s]);
			p += (size_t)tc.sizes[s] * tc.sizes[s];
		}
	}
	printf("]}\n");
	md_free(px);
	close(src.fd);
	return 0;
}

static int cmd_fit(int argc, char **argv) {
	static const char *const err[] = {
	        "ok", "io", "format", "missing", "too_big", "decode", "nomem"};
	if (argc < 3)
		return 64;
	unsigned w = (unsigned)strtoul(argv[1], NULL, 10), h = (unsigned)strtoul(argv[2], NULL, 10);
	uint16_t *px = malloc((size_t)w * h * 2 + 2);
	size_t before, peak;
	mediad_mem_reset_peak();
	int r = mdi_fit_file(argv[0], (uint16_t)w, (uint16_t)h, 0x102030, px);
	mediad_mem_stats(&before, &peak);
	printf("{\"result\": \"%s\", \"mem_peak\": %zu, \"points\": [", err[r < 0 ? -r : 0], peak);
	for (int i = 3; r == MDT_OK && i < argc; i++) {
		unsigned x = 0, y = 0;
		int c[3];
		sscanf(argv[i], "%u,%u", &x, &y);
		rgb(px[(y < h ? y : h - 1) * w + (x < w ? x : w - 1)], c);
		printf("%s[%d, %d, %d]", i > 3 ? ", " : "", c[0], c[1], c[2]);
	}
	printf("]}\n");
	free(px);
	return 0;
}

int main(int argc, char **argv) {
	int r = 64;

	if (argc >= 2) {
		if (!strcmp(argv[1], "scan"))
			r = cmd_scan(argc - 2, argv + 2);
		else if (!strcmp(argv[1], "dump"))
			r = cmd_dump(argc - 2, argv + 2);
		else if (!strcmp(argv[1], "thumb"))
			r = cmd_thumb(argc - 2, argv + 2);
		else if (!strcmp(argv[1], "cover"))
			r = cmd_cover(argc - 2, argv + 2);
		else if (!strcmp(argv[1], "fit"))
			r = cmd_fit(argc - 2, argv + 2);
	}
	if (r == 64)
		fprintf(stderr, "usage: see the comment at the top of mediatool.c\n");
	return r;
}
