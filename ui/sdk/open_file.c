/* SPDX-License-Identifier: MIT */
/* What a file is by its name (fw89_file_kind, fw89/fs.h) and the app that shows it
 * (fw89_open_file, fw89/app.h). */
#include <errno.h>
#include <stdio.h>
#include <strings.h>

#include <fw89/fw89.h>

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

int fw89_file_kind(const char *name) {
	static const char *const audio[] = {"mp3", "m4a", "aac", "wav", "amr", "awb"};
	static const char *const more_audio[] = {"flac", "ogg", "oga", "mid", "midi", "kar"};
	static const char *const documents[] = {"pdf", "zip", "rar", "zst", "zstd", "tar", "gz", "tgz",
	        "tzst", "bz2", "tbz", "tbz2", "cpio", "z", "cbz", "cbr"};
	static const char *const programs[] = {"elf", "so", "pkg89", "upd89", "jar", "jad"};
	if (EXT_IN(name, audio) || (FULL_MEDIA && EXT_IN(name, more_audio)))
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

int fw89_open_file(const char *path) {
	int kind = fw89_file_kind(fw89_path_name(path));
	if (kind == FW89_FILE_PROGRAM || fw89_path_within(path, "/app/bin"))
		return -ENOTSUP;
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
	switch (kind) {
		case FW89_FILE_AUDIO:
			return open_audio(path);
		case FW89_FILE_DOCUMENT:
			return fw89_app_start("documents", path);
		case FW89_FILE_VIDEO:
			return fw89_app_start("video", path);
		case FW89_FILE_PICTURE:
			return fw89_app_start("pictures", path);
		default:
			return fw89_app_start("viewer", path);
	}
}
