/* SPDX-License-Identifier: MIT */
/*
 * tagdump [--legacy latin1|cp1251] [--picture OUT] FILE
 * Prints what lib/tags reads from FILE as one JSON object; --picture writes the picture bytes.
 * Exit status: 0 parsed, 2 unknown format, 3 I/O error, 4 picture stream error, 1 usage.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tags/tags.h"

static void json_str(const char *key, const char *s) {
	printf("\"%s\": \"", key);
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p == '"' || *p == '\\')
			printf("\\%c", *p);
		else if (*p < 0x20)
			printf("\\u%04x", *p);
		else
			putchar(*p);
	}
	printf("\", ");
}

static const char *source_name(int s) {
	static const char *const n[] = {"none", "id3-apic", "id3-pic", "mp4-covr", "flac", "vorbis"};
	return s >= 0 && s < 6 ? n[s] : "?";
}

static ssize_t tagdump_pread(void *ctx, void *buf, size_t n, uint64_t off) {
	return pread(*(int *)ctx, buf, n, (off_t)off);
}

static const char *mime_name(int m) {
	return m == TAGS_MIME_JPEG ? "jpeg" : m == TAGS_MIME_PNG ? "png" : "other";
}

int main(int argc, char **argv) {
	struct tags_options opt;
	struct tags t;
	const char *pic_out = NULL, *path = NULL;
	int i, fd, ret;

	tags_options_default(&opt);
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--legacy") == 0 && i + 1 < argc) {
			opt.legacy = strcmp(argv[++i], "cp1251") == 0 ? TAGS_LEGACY_CP1251 : TAGS_LEGACY_LATIN1;
		} else if (strcmp(argv[i], "--picture") == 0 && i + 1 < argc) {
			pic_out = argv[++i];
		} else {
			path = argv[i];
		}
	}
	if (!path) {
		fprintf(stderr, "usage: tagdump [--legacy latin1|cp1251] [--picture OUT] FILE\n");
		return 1;
	}
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		perror(path);
		return 3;
	}
	ret = tags_read_fd(fd, &opt, &t);

	static const char *const types[] = {
	        "id3v1", "id3v22", "id3v23", "id3v24", "mp4", "vorbis", "riff_info", "flac_picture"};
	printf("{\"ret\": %d, ", ret);
	printf("\"format\": \"%s\", ", tags_format_name((enum tags_format)t.format));
	json_str("title", t.title);
	json_str("artist", t.artist);
	json_str("album_artist", t.album_artist);
	json_str("album", t.album);
	json_str("genre", t.genre);
	printf("\"year\": %u, \"track\": %u, \"track_total\": %u, \"disc\": %u, \"disc_total\": %u, ",
	        t.year, t.track, t.track_total, t.disc, t.disc_total);
	printf("\"duration_ms\": %u, \"bitrate\": %u, \"sample_rate\": %u, \"channels\": %u, ",
	        t.duration_ms, t.bitrate, t.sample_rate, t.channels);
	printf("\"damaged\": %s, \"tag_types\": [", t.damaged ? "true" : "false");
	for (i = 0; i < 8; i++) {
		if (t.tag_types & (1u << i))
			printf("%s\"%s\"", (t.tag_types & ((1u << i) - 1)) ? ", " : "", types[i]);
	}
	printf("], \"picture\": ");
	if (t.has_picture) {
		printf("{\"source\": \"%s\", \"type\": %u, \"mime\": \"%s\", \"length\": %u}",
		        source_name(t.picture.source), t.picture.type, mime_name(t.picture.mime),
		        t.picture.length);
	} else {
		printf("null");
	}
	printf("}\n");

	if (pic_out && t.has_picture) {
		struct stat st;
		struct tags_picture_stream s;
		struct tags_io io;
		FILE *out = fopen(pic_out, "wb");
		char buf[1000]; /* not a power of two, to cross the stream's buffer edges */
		ssize_t n;

		if (!out || fstat(fd, &st) != 0) {
			perror(pic_out);
			return 3;
		}
		io.pread = tagdump_pread;
		io.ctx = &fd;
		io.size = (uint64_t)st.st_size;
		tags_picture_open(&s, &io, &t.picture);
		while ((n = tags_picture_read(&s, buf, sizeof(buf))) > 0)
			fwrite(buf, 1, (size_t)n, out);
		fclose(out);
		if (n < 0)
			return 4;
	}
	close(fd);
	return t.format == TAGS_FMT_UNKNOWN && t.tag_types == 0 ? 2 : 0;
}
