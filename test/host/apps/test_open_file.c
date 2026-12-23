/* SPDX-License-Identifier: MIT */
/* What a file is by its name and which app it opens in (ui/sdk/open_file.c), on stand-ins for the
 * SDK calls behind it. */
#include <stdio.h>
#include <string.h>

#include "../../../ui/sdk/open_file.c"

static int failures;
#define CHECK_INT(got, want)                                                              \
	do {                                                                                  \
		int g = (got), w = (want);                                                        \
		if (g != w) {                                                                     \
			printf("test_open_file.c:%d: %s is %d, expected %d\n", __LINE__, #got, g, w); \
			failures++;                                                                   \
		}                                                                                 \
	} while (0)

const char *sdk_port_apps_dir(void) {
	return "/data/fw89var/apps";
}

static char started[600];
static int plays_as; /* fw89_media_play_file's answer */
static const char *looks_like = "";

int fw89_app_start(const char *id, const char *arg) {
	snprintf(started, sizeof(started), "%s %s", id, arg);
	return 0;
}

int fw89_media_play_file(const char *path) {
	(void)path;
	return plays_as;
}

bool fw89_video_name(const char *name) {
	return strstr(name, ".mp4") || strstr(name, ".3gp");
}

bool fw89_picture_name(const char *name) {
	return strstr(name, ".jpg") || strstr(name, ".PNG");
}

bool fw89_video_probe(const char *path) {
	(void)path;
	return !strcmp(looks_like, "video");
}

int fw89_picture_probe(const char *path, struct fw89_picture_info *out) {
	(void)path;
	(void)out;
	return strcmp(looks_like, "picture") ? -EINVAL : 0;
}

static void check_open(const char *path, int result, const char *want, int line) {
	started[0] = '\0';
	int r = fw89_open_file(path);
	if (r != result || strcmp(started, want)) {
		printf("test_open_file.c:%d: %s: %d \"%s\", expected %d \"%s\"\n", line, path, r, started,
		        result, want);
		failures++;
	}
}
#define OPENS(path, want)     check_open(path, 0, want, __LINE__)
#define REFUSES(path, result) check_open(path, result, "", __LINE__)

int main(void) {
	CHECK_INT(fw89_file_kind("Song.MP3"), FW89_FILE_AUDIO);
	CHECK_INT(fw89_file_kind("tune.mid"), FW89_FILE_AUDIO);
	CHECK_INT(fw89_file_kind("clip.3gp"), FW89_FILE_VIDEO);
	CHECK_INT(fw89_file_kind("a.PNG"), FW89_FILE_PICTURE);
	CHECK_INT(fw89_file_kind("book.pdf"), FW89_FILE_DOCUMENT);
	CHECK_INT(fw89_file_kind("notes.pkg89"), FW89_FILE_PROGRAM);
	CHECK_INT(fw89_file_kind("game.jar"), FW89_FILE_PROGRAM);
	CHECK_INT(fw89_file_kind("notes.txt"), FW89_FILE_OTHER);
	CHECK_INT(fw89_file_kind("mp3"), FW89_FILE_OTHER);
	CHECK_INT(fw89_file_kind(""), FW89_FILE_OTHER);

	OPENS("/card/a.mp3", "music now-song:/card/a.mp3");
	plays_as = 1; /* not in the library */
	OPENS("/card/a.mp3", "music now-playing:/card/a.mp3");
	plays_as = -EIO;
	REFUSES("/card/a.mp3", -EIO);
	OPENS("/card/a.pdf", "documents /card/a.pdf");
	OPENS("/card/a.mp4", "video /card/a.mp4");
	OPENS("/card/a.jpg", "pictures /card/a.jpg");
	OPENS("/card/a.txt", "viewer /card/a.txt");
	REFUSES("/card/a.elf", -ENOTSUP);
	REFUSES("/card/a.jar", -ENOTSUP);
	REFUSES("/app/bin/notes", -ENOTSUP);

	looks_like = "video";
	OPENS("/card/download", "video /card/download");
	looks_like = "picture";
	OPENS("/card/download", "pictures /card/download");
	REFUSES("/card/a.pkg89", -ENOTSUP);
	return failures ? 1 : 0;
}
