/* SPDX-License-Identifier: MIT */
/* What a file is by its name (fw89_file_kind, fw89/fs.h) and the app that shows it
 * (fw89_open_file, fw89/app.h). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fw89.h>
#include <fw89/system/store.h>

/* The 8 MiB S66 RAM image has no video app and fewer codecs. */
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
#define FULL_MEDIA false
#else
#define FULL_MEDIA true
#endif

static bool ext_in(const char *name, const char *const *list, size_t n) {
	const char *ext = fw89_path_ext(name);
	for (size_t i = 0; i < n; i++)
		if (!strcasecmp(ext, list[i]))
			return true;
	return false;
}
#define EXT_IN(name, list) ext_in(name, list, sizeof(list) / sizeof((list)[0]))

/* A tone and subtitles have the same extension. */
static bool srt_tone(const char *path) {
	char head[4];
	if (strcasecmp(fw89_path_ext(path), "srt") || path[0] != '/')
		return false;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	bool tone = read(fd, head, sizeof(head)) == (ssize_t)sizeof(head) && !memcmp(head, "SRTF", sizeof(head));
	close(fd);
	return tone;
}

int fw89_file_kind(const char *name) {
	static const char *const audio[] = {"mp3", "m4a", "aac", "wav", "amr", "awb"};
	static const char *const more_audio[] = {"flac", "ogg", "oga", "mid", "midi", "kar"};
	static const char *const documents[] = {"pdf", "zip", "rar", "zst", "zstd", "tar", "gz", "tgz",
	        "tzst", "bz2", "tbz", "tbz2", "cpio", "z", "cbz", "cbr"};
	static const char *const programs[] = {"elf", "so", "pkg89", "upd89", "jar", "jad"};
	if (EXT_IN(name, audio) || (FULL_MEDIA && EXT_IN(name, more_audio)))
		return FW89_FILE_AUDIO;
	if (srt_tone(name))
		return FW89_FILE_AUDIO;
	if (EXT_IN(name, programs))
		return FW89_FILE_PROGRAM;
	if (EXT_IN(name, documents))
		return FW89_FILE_DOCUMENT;
	if (FULL_MEDIA && fw89_video_name(name))
		return FW89_FILE_VIDEO;
	return fw89_picture_name(name) ? FW89_FILE_PICTURE : FW89_FILE_OTHER;
}

/* The folder becomes the queue. A file outside the library plays alone. Music gets the path
   either way, to show the song before mediad and audiod report it. */
static int open_audio(const char *path) {
	char arg[528];
	int r = fw89_media_play_file(path);
	if (r < 0)
		return r;
	snprintf(arg, sizeof(arg), "%s:%s", r == 0 ? "now-song" : "now-playing", path);
	return fw89_app_start("music", arg);
}

enum {
	TRACK_SOUND = 1,
	TRACK_OTHER = 2, /* a picture, or something that makes no sense */
	ATOMS_MAX = 256
};

/* The kinds of the tracks in the MP4 atoms from pos to end, at a depth of moov/trak/mdia/hdlr.
   Reads the atoms' headers only. */
static unsigned tracks(int fd, uint64_t pos, uint64_t end, unsigned depth, unsigned *atoms) {
	static const char *const path[] = {"moov", "trak", "mdia", "hdlr"};
	unsigned found = 0;
	while (pos < end) {
		uint8_t h[20] = {0};
		if (++*atoms > ATOMS_MAX || end - pos < 8 || pread(fd, h, sizeof(h), (off_t)pos) < 8)
			return TRACK_OTHER;
		uint64_t size = 0, head = 8;
		for (int i = 0; i < 4; i++)
			size = size << 8 | h[i];
		if (size == 1) {
			head = 16;
			size = 0;
			for (int i = 0; i < 8; i++)
				size = size << 8 | h[8 + i];
		} else if (!size) {
			size = end - pos;
		}
		if (size < head || size > end - pos)
			return TRACK_OTHER;
		if (!memcmp(h + 4, path[depth], 4)) {
			if (depth == 3) /* version and flags, 4 more bytes, then the handler */
				return !memcmp(h + 16, "soun", 4)   ? TRACK_SOUND
				       : !memcmp(h + 16, "vide", 4) ? TRACK_OTHER
				                                    : 0;
			found |= tracks(fd, pos + head, pos + size, depth + 1, atoms);
			if (!depth || found & TRACK_OTHER)
				return found;
		}
		pos += size;
	}
	return found;
}

/* An MP4 or 3GP under a video's name that has only sound. */
static bool sound_only(const char *path) {
	struct stat st;
	unsigned atoms = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	bool sound = !fstat(fd, &st) && S_ISREG(st.st_mode) &&
	             tracks(fd, 0, (uint64_t)st.st_size, 0, &atoms) == TRACK_SOUND;
	close(fd);
	return sound;
}

int fw89_open_file(const char *path) {
	int kind = fw89_file_kind(path);
	if (kind == FW89_FILE_PROGRAM || fw89_path_within(path, "/app/bin"))
		return -ENOTSUP;
	char app[32];
	if (fw89_store_handler(fw89_path_ext(path), app, sizeof(app))) {
		char module[48], why[160];
		snprintf(module, sizeof(module), "/app/bin/%s", app);
		int err = fw89_app_start_file(module, path, why, sizeof(why));
		if (err != -ENOENT)
			return err;
	}
	if (!strcasecmp(fw89_path_ext(path), "vcf")) {
		int err = fw89_app_start("contacts", path);
		if (err != -ENOENT) /* without the app: as text */
			return err;
	}
	/* A name that says nothing: the file's first bytes may. */
	if (kind == FW89_FILE_OTHER && FULL_MEDIA && fw89_video_probe(path))
		kind = FW89_FILE_VIDEO;
	if (kind == FW89_FILE_OTHER && !fw89_picture_probe(path, &(struct fw89_picture_info){0}))
		kind = FW89_FILE_PICTURE;
	if (kind == FW89_FILE_VIDEO && sound_only(path))
		kind = FW89_FILE_AUDIO;
	switch (kind) {
		case FW89_FILE_AUDIO:
			return open_audio(path);
		case FW89_FILE_DOCUMENT:
			return fw89_app_start(
			        !strcasecmp(fw89_path_ext(path), "pdf") ? "pdfviewer" : "archives", path);
		case FW89_FILE_VIDEO:
			return fw89_app_start("video", path);
		case FW89_FILE_PICTURE:
			return fw89_app_start("pictures", path);
		default:
			return fw89_app_start("viewer", path);
	}
}
