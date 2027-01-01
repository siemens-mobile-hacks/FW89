/* SPDX-License-Identifier: MIT */
/* What a file is by its name (fw89_file_get_kind, fw89/fs.h) and the app that shows it
 * (fw89_file_open_in_app, fw89/app.h). */
#include <fw89/system/picture.h>
#include <fw89/system/video.h>
#include <fw89/system/program.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <fw89/fw89.h>
#include <fw89/system/store.h>
#include <mediad/picture.h>
#include <tags/tags.h>

/* The 8 MiB S66 RAM image has no video app and fewer codecs. */
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
#define FULL_MEDIA false
#else
#define FULL_MEDIA true
#endif

static bool ext_in(const char *name, const char *const *list, size_t n) {
	const char *ext = fw89_path_extension(name);
	for (size_t i = 0; i < n; i++)
		if (!strcasecmp(ext, list[i]))
			return true;
	return false;
}
#define EXT_IN(name, list) ext_in(name, list, sizeof(list) / sizeof((list)[0]))

enum fw89_file_kind fw89_file_get_kind(const char *name) {
	static const char *const documents[] = {"pdf", "zip", "rar", "zst", "zstd", "tar", "gz", "tgz",
	        "tzst", "bz2", "tbz", "tbz2", "cpio", "z", "cbz", "cbr"};
	static const char *const programs[] = {"elf", "so", "pkg89", "upd89", "jar", "jad"};
	enum tags_sound sound = tags_sound_name(name);
	if (sound == TAGS_SOUND_MUSIC || sound == TAGS_SOUND_TONE)
		return FW89_FILE_AUDIO;
	if (name[0] == '/' && !strcasecmp(fw89_path_extension(name), "srt") && tags_sound_only(name))
		return FW89_FILE_AUDIO;
	if (EXT_IN(name, programs))
		return FW89_FILE_PROGRAM;
	if (EXT_IN(name, documents))
		return FW89_FILE_DOCUMENT;
	if (FULL_MEDIA && fw89_video_name(name))
		return FW89_FILE_VIDEO;
	return fw89_picture_name(name) ? FW89_FILE_PICTURE : FW89_FILE_OTHER;
}

/* Music gets the track that audiod may still report: the one before. */
static int open_audio(const char *path) {
	struct fw89_playback p;
	char arg[24];
	fw89_audio_get_playback(&p);
	int r = fw89_media_play_file(path);
	if (r < 0)
		return r;
	snprintf(arg, sizeof(arg), "opened:%u", (unsigned)p.track_id);
	return fw89_app_start("music", arg);
}

int fw89_file_open_in_app(const char *path) {
	int kind = fw89_file_get_kind(path);
	if (kind == FW89_FILE_PROGRAM || fw89_path_is_within(path, "/app/bin"))
		return -ENOTSUP;
	char app[32];
	if (fw89_store_handler(fw89_path_extension(path), app, sizeof(app))) {
		char module[48], why[160];
		snprintf(module, sizeof(module), "/app/bin/%s", app);
		int err = fw89_app_start_from_file(module, path, why, sizeof(why));
		if (err != -ENOENT)
			return err;
	}
	if (!strcasecmp(fw89_path_extension(path), "vcf")) {
		int err = fw89_app_start("contacts", path);
		if (err != -ENOENT) /* without the app: as text */
			return err;
	}
	/* A name that says nothing: the file's first bytes may. */
	if (kind == FW89_FILE_OTHER && FULL_MEDIA && !fw89_video_probe(path))
		kind = FW89_FILE_VIDEO;
	if (kind == FW89_FILE_OTHER && !pic_probe_still(path, &(struct pic_info){0}))
		kind = FW89_FILE_PICTURE;
	if (kind == FW89_FILE_VIDEO && tags_sound_only(path))
		kind = FW89_FILE_AUDIO;
	switch (kind) {
		case FW89_FILE_AUDIO:
			return open_audio(path);
		case FW89_FILE_DOCUMENT:
			return fw89_app_start(
			        !strcasecmp(fw89_path_extension(path), "pdf") ? "pdfviewer" : "archives", path);
		case FW89_FILE_VIDEO:
			return fw89_app_start("video", path);
		case FW89_FILE_PICTURE:
			return fw89_app_start("pictures", path);
		default:
			return fw89_app_start("viewer", path);
	}
}
