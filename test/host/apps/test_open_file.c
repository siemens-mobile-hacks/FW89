/* SPDX-License-Identifier: MIT */
/* What a file is by its name and which app it opens in (ui/sdk/open_file.c), on stand-ins for the
 * SDK calls behind it. */
#include <fw89/system/picture.h>
#include <fw89/system/video.h>
#include <fw89/system/program.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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
bool sdk_port_card_is_mounted(void);
bool sdk_port_card_is_mounted(void) {
	return false;
}
const char *sdk_port_card_apps_dir(void);
const char *sdk_port_card_apps_dir(void) {
	return NULL;
}

bool fw89_store_handler(const char *ext, char *name, size_t len) {
	if (strcasecmp(ext, "md") && strcasecmp(ext, "elf") && strcasecmp(ext, "ogg"))
		return false;
	snprintf(name, len, "reader");
	return true;
}

static char started[600];
static int plays_as; /* fw89_media_play_file's answer */
#define MUSIC "music opened:7"
static const char *looks_like = "";

int fw89_app_start(const char *id, const char *arg) {
	snprintf(started, sizeof(started), "%s %s", id, arg);
	return 0;
}

int fw89_app_start_from_file(const char *module, const char *arg, char *why, size_t len) {
	(void)why;
	(void)len;
	CHECK_INT(strcmp(module, "/app/bin/reader"), 0);
	return fw89_app_start("reader", arg);
}

static char played[600];
int fw89_media_play_file(const char *path) {
	snprintf(played, sizeof(played), "%s", path);
	return plays_as;
}

int fw89_audio_get_playback(struct fw89_playback *out) {
	*out = (struct fw89_playback){.track_id = 7};
	return 0;
}

bool fw89_video_name(const char *name) {
	return strstr(name, ".mp4") || strstr(name, ".3gp");
}

bool fw89_picture_name(const char *name) {
	return strstr(name, ".jpg") || strstr(name, ".PNG");
}

int fw89_video_probe(const char *path) {
	(void)path;
	return strcmp(looks_like, "video") ? -ENOEXEC : 0;
}

int fw89_picture_get_info(const char *path, struct fw89_picture_info *out) {
	(void)path;
	(void)out;
	return strcmp(looks_like, "picture") ? -EINVAL : 0;
}

static void check_open(const char *path, int result, const char *want, int line) {
	started[0] = '\0';
	int r = fw89_file_open_in_app(path);
	if (r != result || strcmp(started, want)) {
		printf("test_open_file.c:%d: %s: %d \"%s\", expected %d \"%s\"\n", line, path, r, started,
		        result, want);
		failures++;
	}
}
#define OPENS(path, want)     check_open(path, 0, want, __LINE__)
#define REFUSES(path, result) check_open(path, result, "", __LINE__)

/* n bytes of a file's contents under name in the working directory; its path. */
static const char *file(const char *name, const void *data, size_t n) {
	static char path[600];
	char cwd[500];
	snprintf(path, sizeof(path), "%s/%s", getcwd(cwd, sizeof(cwd)) ? cwd : "", name);
	FILE *f = fopen(path, "wb");
	if (!f || fwrite(data, 1, n, f) != n || fclose(f)) {
		perror(path);
		failures++;
	}
	return path;
}

#define HDLR(kind) "\0\0\0\x20hdlr\0\0\0\0\0\0\0\0" kind "\0\0\0\0\0\0\0\0\0\0\0\0"
#define TRAK(kind) "\0\0\0\x38trak\0\0\0\x08tkhd\0\0\0\x28mdia" HDLR(kind)
#define FTYP     \
	"\0\0\0\x10" \
	"ftypisom\0\0\0\0"
#define MDAT                           \
	"\0\0\0\x01mdat\0\0\0\0\0\0\0\x14" \
	"abcd"

/* What a video's name holds: sound alone is Music's. */
static void test_sound_only(void) {
	static const char sound[] = FTYP MDAT "\0\0\0\x40moov" TRAK("soun");
	static const char subtitled[] = FTYP "\0\0\0\x78moov" TRAK("soun") TRAK("text") MDAT;
	static const char both[] = FTYP MDAT "\0\0\0\x78moov" TRAK("soun") TRAK("vide");
	static const char none[] = FTYP MDAT "\0\0\0\x40moov" TRAK("text");
	char want[700];
	const struct {
		const char *data;
		size_t n;
		const char *app; /* NULL: Music */
	} cases[] = {{sound, sizeof(sound) - 1, NULL}, {subtitled, sizeof(subtitled) - 1, NULL},
	        {both, sizeof(both) - 1, "video "}, {none, sizeof(none) - 1, "video "},
	        /* Damaged: Video says so. */
	        {sound, sizeof(sound) - 9, "video "}, {sound, 40, "video "}, {"", 0, "video "},
	        {"\0\0\0\0\0\0\0\0\0\0\0\0", 12, "video "}, {"RIFF\1\2\3\4AVI ", 12, "video "}};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		const char *path = file("open-file.mp4", cases[i].data, cases[i].n);
		snprintf(want, sizeof(want), "%s%s", cases[i].app ? cases[i].app : MUSIC,
		        cases[i].app ? path : "");
		OPENS(path, want);
	}
	remove(file("open-file.mp4", "", 0));
}

/* The phones' tones and subtitles have the same extension. */
static void test_srt(void) {
	char want[700];
	const char *path = file("open-file.srt", "SRTF\0\0\4\0\270\1\350\3", 12);

	CHECK_INT(fw89_file_get_kind("open-file.srt"), FW89_FILE_OTHER);
	CHECK_INT(fw89_file_get_kind(path), FW89_FILE_AUDIO);
	OPENS(path, MUSIC);
	CHECK_INT(strcmp(played, path), 0);
	path = file("open-file.srt", "SRTF\372\377\1\0\270\1\144\0\371\377\2\0", 16);
	CHECK_INT(fw89_file_get_kind(path), FW89_FILE_AUDIO);
	OPENS(path, MUSIC);
	path = file("open-file.srt", "1\n00:00:01,000 --> 00:00:02,000\nSRTF\n", 38);
	CHECK_INT(fw89_file_get_kind(path), FW89_FILE_OTHER);
	snprintf(want, sizeof(want), "viewer %s", path);
	OPENS(path, want);
	remove(path);
}

int main(void) {
	OPENS("/data/a.b.MD", "reader /data/a.b.MD");
	OPENS("/data/a.ogg", "reader /data/a.ogg");
	REFUSES("/data/a.elf", -ENOTSUP);
	REFUSES("/app/bin/a.md", -ENOTSUP);
	CHECK_INT(fw89_file_get_kind("Song.MP3"), FW89_FILE_AUDIO);
	CHECK_INT(fw89_file_get_kind("tune.mid"), FW89_FILE_AUDIO);
	CHECK_INT(fw89_file_get_kind("clip.3gp"), FW89_FILE_VIDEO);
	CHECK_INT(fw89_file_get_kind("a.PNG"), FW89_FILE_PICTURE);
	CHECK_INT(fw89_file_get_kind("book.pdf"), FW89_FILE_DOCUMENT);
	CHECK_INT(fw89_file_get_kind("notes.pkg89"), FW89_FILE_PROGRAM);
	CHECK_INT(fw89_file_get_kind("game.jar"), FW89_FILE_PROGRAM);
	CHECK_INT(fw89_file_get_kind("notes.txt"), FW89_FILE_OTHER);
	CHECK_INT(fw89_file_get_kind("mp3"), FW89_FILE_OTHER);
	CHECK_INT(fw89_file_get_kind(""), FW89_FILE_OTHER);

	CHECK_INT(fw89_file_get_kind("book.m4b"), FW89_FILE_AUDIO);
	OPENS("/card/a.mp3", MUSIC);
	plays_as = -EIO;
	REFUSES("/card/a.mp3", -EIO);
	plays_as = 0;
	OPENS("/card/a.PDF", "pdfviewer /card/a.PDF");
	OPENS("/card/a.pdf.zip", "archives /card/a.pdf.zip");
	OPENS("/data/a.TAR.GZ", "archives /data/a.TAR.GZ");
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
	looks_like = "";
	test_sound_only();
	test_srt();
	return failures ? 1 : 0;
}
