/* SPDX-License-Identifier: MIT */
/*
 * sdk/src on the host: an app's settings (persist, share, bad tables), its files on /data (names,
 * replace, steps, recovery), surfaces (clipping, lines), the volume, the version and the names'
 * order (fw89_collate, fw89_same_name).
 *   test_sdk WORKDIR
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/app.h>
#include <fw89/audio.h>
#include <fw89/bus.h>
#include <fw89/canvas.h>
#include <fw89/fs.h>
#include <fw89/media.h>
#include <fw89/runtime.h>
#include <fw89/ui.h>
#include <fw89/settings.h>
#include <fw89/sms.h>
#include <fw89/ussd.h>
#include <fw89/version.h>

#include <audiod/audiod.h>
#include <audiod/feed.h>
#include "client_claim.h"
#include <bus/bus.h>
#include <platform/paths.h>
#include <time.h>

#include "check.h"
#include "internal.h"
#include "jar_icons.h"
#include "sdk_port.h"

/* The icons have a test of their own (test/host/apps/test_jar_icons.c). */
void jar_icons_load(void) {
}

void jar_icons_prune(uint32_t card, const char *(*path)(const void *ctx, unsigned i), const void *ctx,
        unsigned n) {
	(void)card, (void)path, (void)ctx, (void)n;
}

void jar_icons_dir(const char *dir) {
	(void)dir;
}

static char settings_dir[512], apps_dir[512];

static void rm_tree(const char *dir) {
	char cmd[1100];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
	CHECK(system(cmd) == 0);
}

static const struct fw89_setting keys[] = {
        {.id = 1, .type = FW89_SETTING_INT, .name = "sort", .min = 0, .max = 2, .def = 1},
        {.id = 2, .type = FW89_SETTING_BOOL, .name = "hidden", .def = 0},
        {.id = 3, .type = FW89_SETTING_STR, .name = "last", .max = 64, .def_str = "/card"},
};
static const struct fw89_settings_def files_def = {"files", 1, keys, 3};

static void test_settings(void) {
	fw89_settings *st = fw89_settings_open(&files_def);
	CHECK(st != NULL);
	if (!st)
		return;
	char buf[64];
	CHECK_INT(fw89_settings_get_int(st, 1), 1);
	CHECK_INT(fw89_settings_get_bool(st, 2), 0);
	fw89_settings_get_str(st, 3, buf, sizeof(buf));
	CHECK_STR(buf, "/card");
	CHECK_INT(fw89_settings_set_int(st, 1, 2), 0);
	CHECK_INT(fw89_settings_set_int(st, 1, 3), -ERANGE);
	CHECK_INT(fw89_settings_set_bool(st, 1, true), -EINVAL);
	CHECK_INT(fw89_settings_set_int(st, 9, 0), -ENOENT);
	CHECK_INT(fw89_settings_set_str(st, 3, "/data/Музыка"), 0);
	CHECK_INT(fw89_settings_set_str(st, 3, "\xff"), -EILSEQ);

	/* A second open shares the values; the file is app-files. */
	fw89_settings *st2 = fw89_settings_open(&files_def);
	CHECK(st2 != NULL);
	if (st2) {
		CHECK_INT(fw89_settings_get_int(st2, 1), 2);
		fw89_settings_close(st2);
	}
	char path[600];
	snprintf(path, sizeof(path), "%s/app-files", settings_dir);
	CHECK(access(path, F_OK) == 0);
	fw89_settings_close(st);

	/* Reopened: the values come from the file. */
	st = fw89_settings_open(&files_def);
	CHECK(st != NULL);
	if (st) {
		CHECK_INT(fw89_settings_get_int(st, 1), 2);
		fw89_settings_get_str(st, 3, buf, sizeof(buf));
		CHECK_STR(buf, "/data/Музыка");
		CHECK_INT(fw89_settings_reset(st), 0);
		CHECK_INT(fw89_settings_get_int(st, 1), 1);
		fw89_settings_close(st);
	}

	static const struct fw89_settings_def bad_name = {"no.dots", 1, keys, 3};
	static const struct fw89_settings_def long_name = {"a-name-over-twenty-chars", 1, keys, 3};
	static const struct fw89_setting bad_key[] = {{.id = 1, .type = 9, .name = "x"}};
	static const struct fw89_settings_def bad_type = {"badtype", 1, bad_key, 1};
	errno = 0;
	CHECK(fw89_settings_open(&bad_name) == NULL && errno == EINVAL);
	CHECK(fw89_settings_open(&long_name) == NULL);
	CHECK(fw89_settings_open(&bad_type) == NULL);
	CHECK(fw89_settings_open(NULL) == NULL);

	/* Module memory can be reused for a different definition after close. */
	char name[20];
	struct fw89_setting key = keys[0];
	struct fw89_settings_def recycled = {name, 1, &key, 1};
	for (unsigned i = 0; i < 32; i++) {
		snprintf(name, sizeof(name), "recycled%u", i);
		key.def = i % 3;
		st = fw89_settings_open(&recycled);
		CHECK(st != NULL);
		CHECK(fw89_settings_get_int(st, 1) == key.def);
		fw89_settings_close(st);
	}
}

static bool ends_ok(const char *tmp, void *ctx) {
	(void)ctx;
	char buf[16] = {0};
	int fd = open(tmp, O_RDONLY);
	ssize_t n = fd >= 0 ? read(fd, buf, sizeof(buf) - 1) : -1;
	if (fd >= 0)
		close(fd);
	return n > 0 && buf[n - 1] == '.';
}

static void read_file(
        const char *path, bool (*valid)(const char *, void *), char *buf, size_t len) {
	memset(buf, 0, len);
	int fd = fw89_fs_open(path, valid, NULL);
	CHECK(fd >= 0);
	if (fd >= 0) {
		CHECK(read(fd, buf, len - 1) >= 0);
		close(fd);
	}
}

static void test_files(void) {
	char path[600], buf[64];
	/* D113: the apps see the firmware's own root. */
	CHECK_STR(FW89_DIR_VAR, FW89_VAR);
	CHECK_STR(FW89_DIR_APPS, FW89_VAR_APPS);
	/* One order of the drives for the apps and the firmware. */
	CHECK_INT(FW89_DRIVE_PHONE, 0);
	CHECK_INT(FW89_DRIVE_PHONE, PLATFORM_DRIVE_DATA);
	CHECK_INT(FW89_DRIVE_CACHE, PLATFORM_DRIVE_CACHE);
	CHECK_INT(FW89_DRIVE_CONFIG, PLATFORM_DRIVE_CONFIG);
	CHECK_INT(FW89_DRIVE_APPS, PLATFORM_DRIVE_APPS);
	CHECK_INT(FW89_DRIVE_CARD, PLATFORM_DRIVE_CARD);
	CHECK_INT(FW89_DRIVE_CARD, FW89_DRIVES - 1);
	CHECK_INT(FW89_DRIVES, PLATFORM_DRIVES);
	CHECK_INT(fw89_fs_app_path("music", "queue.m3u8", path, sizeof(path)), 0);
	snprintf(buf, sizeof(buf), "%s", path + strlen(apps_dir));
	CHECK_STR(buf, "/music.queue.m3u8");
	struct stat sb;
	CHECK(stat(apps_dir, &sb) == 0 && S_ISDIR(sb.st_mode));
	char longname[FW89_NAME_MAX_DATA + 1];
	memset(longname, 'n', sizeof(longname) - 1);
	longname[sizeof(longname) - 1 - 6] = '\0'; /* "music." and this: exactly the limit */
	CHECK_INT(fw89_fs_app_path("music", longname, path, sizeof(path)), 0);
	longname[sizeof(longname) - 1 - 6] = 'n';
	longname[sizeof(longname) - 1 - 5] = '\0';
	CHECK_INT(fw89_fs_app_path("music", longname, path, sizeof(path)), -ENAMETOOLONG);
	CHECK_INT(fw89_fs_app_path("music", "sub/x", path, sizeof(path)), -EINVAL);
	CHECK_INT(fw89_fs_app_path("", "x", path, sizeof(path)), -EINVAL);
	CHECK_INT(fw89_fs_app_path("music", "x", path, 8), -ENAMETOOLONG);

	CHECK_INT(fw89_fs_app_path("hello", "note", path, sizeof(path)), 0);
	CHECK_INT(fw89_fs_replace(path, "first.", 6), 0);
	read_file(path, NULL, buf, sizeof(buf));
	CHECK_STR(buf, "first.");

	fw89_file_update *u = fw89_fs_begin(path);
	CHECK(u != NULL);
	if (u) {
		CHECK_INT(fw89_fs_write(u, "sec", 3), 0);
		CHECK_INT(fw89_fs_write(u, "ond.", 4), 0);
		CHECK_INT(fw89_fs_commit(u), 0);
	}
	read_file(path, NULL, buf, sizeof(buf));
	CHECK_STR(buf, "second.");

	u = fw89_fs_begin(path);
	CHECK(u != NULL);
	if (u) {
		CHECK_INT(fw89_fs_write(u, "lost", 4), 0);
		fw89_fs_abort(u);
	}
	read_file(path, NULL, buf, sizeof(buf));
	CHECK_STR(buf, "second.");

	/* A cut after the old file went: the complete .tmp is renamed into place, a broken one is
	   dropped, and without a check a lone .tmp is dropped too. */
	char tmp[620];
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	CHECK(unlink(path) == 0);
	FILE *f = fopen(tmp, "w");
	CHECK(f && fputs("third.", f) >= 0 && fclose(f) == 0);
	read_file(path, ends_ok, buf, sizeof(buf));
	CHECK_STR(buf, "third.");
	CHECK(unlink(path) == 0);
	f = fopen(tmp, "w");
	CHECK(f && fputs("cut", f) >= 0 && fclose(f) == 0);
	CHECK_INT(fw89_fs_open(path, ends_ok, NULL), -ENOENT);
	CHECK(access(tmp, F_OK) < 0);
	f = fopen(tmp, "w");
	CHECK(f && fputs("whole.", f) >= 0 && fclose(f) == 0);
	CHECK_INT(fw89_fs_open(path, NULL, NULL), -ENOENT);

	CHECK_INT(fw89_path_join(buf, sizeof(buf), "/card/Music", "../Podcasts/./a.mp3"), 0);
	CHECK_STR(buf, "/card/Podcasts/a.mp3");
	CHECK_STR(fw89_path_name("/card/Music/song.mp3"), "song.mp3");
	CHECK_INT(fw89_path_parent_len("/card/Music/song.mp3"), 11);
	CHECK_STR(fw89_path_ext("/card/Music/song.mp3"), "mp3");
	CHECK(fw89_path_within("/card/Music", "/card"));
	CHECK(!fw89_path_within("/cards", "/card"));
}

static void test_surface(void) {
	CHECK(fw89_surface_new(0, 4) == NULL);
	struct fw89_surface *s = fw89_surface_new(8, 4);
	CHECK(s != NULL);
	if (!s)
		return;
	CHECK_INT(s->px[31], 0);
	fw89_surface_fill(s, -2, -1, 4, 3, 0x1111);
	CHECK_INT(s->px[0], 0x1111);
	CHECK_INT(s->px[1 * 8 + 1], 0x1111);
	CHECK_INT(s->px[2], 0);
	CHECK_INT(s->px[2 * 8], 0);
	fw89_surface_fill(s, 6, 3, 10, 10, 0x2222);
	CHECK_INT(s->px[3 * 8 + 7], 0x2222);
	CHECK_INT(s->px[2 * 8 + 7], 0);

	const uint16_t src[3 * 2] = {1, 2, 3, 4, 5, 6};
	fw89_surface_blit(s, -1, 2, src, 3, 2, 3);
	CHECK_INT(s->px[2 * 8], 2);
	CHECK_INT(s->px[2 * 8 + 1], 3);
	CHECK_INT(s->px[3 * 8], 5);
	fw89_surface_blit(s, 7, 0, src, 3, 2, 3);
	CHECK_INT(s->px[7], 1);
	CHECK_INT(s->px[8 + 7], 4);

	fw89_surface_fill(s, 0, 0, 8, 4, 0);
	fw89_surface_line(s, 0, 0, 7, 3, 0xFFFF);
	CHECK_INT(s->px[0], 0xFFFF);
	CHECK_INT(s->px[3 * 8 + 7], 0xFFFF);
	unsigned lit = 0;
	for (int i = 0; i < 32; i++)
		lit += s->px[i] == 0xFFFF;
	CHECK_INT(lit, 8);
	fw89_surface_line(s, -5, 1, 20, 1, 0x3333); /* clipped, no writes outside */
	CHECK_INT(s->px[8], 0x3333);
	CHECK_INT(s->px[15], 0x3333);
	CHECK_INT(fw89_rgb(255, 255, 255), 0xFFFF);
	CHECK_INT(fw89_rgb(255, 0, 0), 0xF800);
	fw89_surface_free(s);
	fw89_surface_free(NULL);
}

static void test_sms_without_service(void) {
	struct fw89_sms sms;
	unsigned used, limit;
	uint32_t id;
	CHECK_INT(fw89_sms_length("abc", &used, &limit), -ENOSYS);
	CHECK_INT(fw89_sms_get(0, &sms), -ENOSYS);
	CHECK_INT(fw89_sms_send("123", "abc", &id), -ENOSYS);
	CHECK_INT(fw89_ussd_send("*100#", &id), -ENOSYS);
	CHECK_INT(fw89_ussd_cancel(1), -ENOSYS);
	CHECK_INT(fw89_sms_read(1), -ENOSYS);
	CHECK_INT(fw89_sms_delete(1), -ENOSYS);
	struct fw89_transmit tx;
	CHECK_INT(fw89_telephony_transmit_get(&tx), -ENOSYS);
	CHECK_INT(fw89_telephony_transmit_set(true, NULL), -ENOSYS);
}

static void test_audio(void) {
	struct fw89_playback pb;
	CHECK_INT(fw89_audio_volume(), 9);
	CHECK_INT(fw89_audio_set_volume(FW89_VOLUME_MAX + 1), -ERANGE);
	CHECK_INT(fw89_audio_set_volume(4), 0);
	CHECK_INT(fw89_audio_state(&pb), -ENOSYS);
	CHECK_INT(pb.volume, 4);
	CHECK_INT(fw89_audio_open("/card/a.mp3", 0, true), -ENOSYS);
	CHECK_INT(fw89_audio_set_eq(FW89_EQ_COUNT), -ERANGE);
	CHECK_INT(fw89_api_version(), 0x0067);
	CHECK_INT(FW89_API_VERSION, (0 << 8) | 103);
	fw89_capture *cap = NULL;
	CHECK_INT(fw89_audio_capture_start(FW89_CAPTURE_RATE, 1000, &cap), -ENOSYS);
	CHECK_INT(fw89_audio_capture_start(FW89_CAPTURE_RATE_WIDE, 1000, &cap), -ENOSYS);
	CHECK_INT(fw89_audio_capture_start(44100, 1000, &cap), -ENOTSUP);
}

static struct fw89_now heard;
void sdk_media_now_heard(const struct mediad_msg *m) {
	heard.song = m->u.now.track;
}

/* No mediad and no index: everything is empty or -ENOSYS, nothing crashes. */
static void test_media(const char *dir) {
	struct fw89_media_status st;
	struct fw89_now now;
	struct fw89_song song;
	uint16_t px[4];
	sdk_media_set_dir(dir);
	CHECK_INT(fw89_media_status(&st), -ENOSYS);
	CHECK_INT(fw89_media_count(FW89_MV_SONGS, FW89_MEDIA_NONE), 0);
	CHECK_INT(fw89_media_count(FW89_MV_QUEUE, FW89_MEDIA_NONE), 0);
	CHECK_INT(fw89_media_song(0, &song) < 0, 1);
	CHECK_INT(fw89_media_now(&now), -ENOSYS);
	CHECK_INT(now.song, FW89_MEDIA_NONE);
	CHECK_INT(fw89_media_cover(1, FW89_SIZE_COVER_THUMB, px, 4) < 0, 1);
	CHECK_INT(fw89_media_play(FW89_MV_COUNT, 0, 0), -EINVAL);
	CHECK_INT(fw89_media_next(), -ENOSYS);
	CHECK_INT(fw89_media_play_file("/card/a.mp3"), -ENOSYS);
	CHECK_INT(fw89_media_play_file(""), -ENAMETOOLONG);
	CHECK_INT(heard.song, 0);
	CHECK_INT(fw89_media_song(MEDIAD_FILE | 1, &song), -ENOENT);
	CHECK_STR(fw89_media_format_name(FW89_FMT_MP3), "MP3");
}

/* A folder's name is its path's last part also when the path is longer than the group's text. */
static void test_media_folders(const char *dir) {
	static const char *const folders[] = {"/card/Music",
	        "/card/Музыка/Русский рок/Гражданская оборона/1989 - Русское поле экспериментов/Диск 2 - Бонусы"};
	static const char *const names[] = {"Music", "Диск 2 - Бонусы"};
	char path[600];
	snprintf(path, sizeof(path), "%s/library.idx", dir);
	struct mdxb *b = mdxb_new(2);
	CHECK(b != NULL);
	if (!b)
		return;
	for (unsigned i = 0; i < 2; i++) {
		struct mdxb_entry e = {.folder = folders[i], .name = "a.mp3", .title = "", .artist = "",
		        .album_artist = "", .album = "", .genre = ""};
		CHECK_INT(mdxb_add(b, &e), 0);
	}
	CHECK_INT(mdxb_write(b, path, 1, NULL), 0);
	mdxb_free(b);
	sdk_media_set_dir(dir);
	CHECK_INT(fw89_media_count(FW89_MV_FOLDERS, FW89_MEDIA_NONE), 2);
	for (unsigned i = 0; i < 2; i++) {
		struct fw89_media_group g;
		uint32_t id;
		CHECK_INT(fw89_media_ids(FW89_MV_FOLDERS, FW89_MEDIA_NONE, i, &id, 1), 1);
		CHECK_INT(fw89_media_group(FW89_MV_FOLDERS, id, &g), 0);
		CHECK_STR(g.name, names[i]);
		CHECK(!strncmp(g.sub, folders[i], strlen(g.sub)));
	}
	sdk_media_close_index();
}

/* The ids of a folder's files: with the library's entry, and with only a name. */
static void test_media_files(const char *dir) {
	struct mediad_config cfg;
	char music[500], path[600], got[600];
	snprintf(music, sizeof(music), "%s/folder", dir);
	mkdir(music, 0755);
	static const char *const names[] = {"a.mp3", "b.mid"};
	for (unsigned i = 0; i < 2; i++) {
		snprintf(path, sizeof(path), "%s/%s", music, names[i]);
		FILE *f = fopen(path, "w");
		CHECK(f != NULL);
		if (f)
			fclose(f);
	}
	snprintf(path, sizeof(path), "%s/library.idx", dir);
	struct mdxb *b = mdxb_new(1);
	struct mdxb_entry e = {.folder = music, .name = "a.mp3", .title = "Title", .artist = "Artist",
	        .album_artist = "", .album = "Album", .genre = ""};
	CHECK_INT(mdxb_add(b, &e), 0);
	CHECK_INT(mdxb_write(b, path, 1, NULL), 0);
	mdxb_free(b);
	sdk_media_set_dir(dir);
	mediad_config_default(&cfg);
	cfg.cache_dir = dir;
	struct mediad *md = mediad_create(&cfg);
	CHECK(md != NULL);
	snprintf(path, sizeof(path), "%s/b.mid", music);
	CHECK_INT(mediad_play_file(md, path), MEDIAD_EOK);
	while (mediad_step_wait(md) == 0)
		mediad_step(md);
	uint32_t ids[3];
	CHECK_INT(mediad_view_page(md, MEDIAD_V_QUEUE, MDX_NONE, 0, 3, ids), 2);
	struct fw89_song song;
	CHECK_INT(fw89_media_song(ids[0], &song), 0);
	CHECK_STR(song.title, "Title");
	CHECK_STR(song.album, "Album");
	CHECK(song.id == ids[0] && song.album_id != FW89_MEDIA_NONE);
	CHECK_INT(fw89_media_song(ids[1], &song), 0);
	CHECK_STR(song.title, "b");
	CHECK(song.id == ids[1] && song.album_id == FW89_MEDIA_NONE && song.title_from_name);
	CHECK_INT(fw89_media_path(ids[1], got, sizeof(got)), strlen(path));
	CHECK_STR(got, path);
	mediad_destroy(md);
	CHECK_INT(fw89_media_song(ids[0], &song), -ENOENT);
	CHECK_INT(fw89_media_path(ids[0], got, sizeof(got)), -ENOENT);
	sdk_media_close_index();
}

/* Names as Files sorts them: numbers by value, case and accents ignored, then bytes. */
static void test_names(void) {
	CHECK_INT(fw89_collate("Track 2.mp3", "Track 10.mp3"), -1);
	CHECK_INT(fw89_collate("track 10", "Track 9"), 1);
	CHECK_INT(fw89_collate("Ёлка", "ёлка"), -1);
	CHECK_INT(fw89_collate("ёлка", "ёлка"), 0);
	CHECK_INT(fw89_collate("Björk", "Bjorn"), -1);
	CHECK_INT(fw89_collate("Яблоко", "арбуз"), 1);
	CHECK(fw89_same_name("Music", "MUSIC"));
	CHECK(fw89_same_name("Подкасты", "ПОДКАСТЫ"));
	CHECK(fw89_same_name("Björk.mp3", "BJORK.MP3"));
	CHECK(!fw89_same_name("Music", "Music2"));
	CHECK(!fw89_same_name("Track 01", "Track 1"));
	CHECK(!fw89_same_name("", "a"));
	CHECK(fw89_same_name("", ""));
}

/* Claim the service reference before replying, just as audiod does.
 * The reader can then consume a short sound after the writer has closed. */
static void *accept_pcm(void *arg) {
	struct bus *b = arg;
	struct bus_msg msg;
	struct audiod_msg request = {0};
	if (bus_recv(b, &msg, 5000) != (int)sizeof(request.u.feed) || msg.h.type != AUDIOD_REQ_FEED)
		return NULL;
	memcpy(&request, msg.data, sizeof(request.u.feed));
	struct audiod_feed *feed = audiod_claim_feed(request.u.feed.feed);
	bus_reply(b, &msg, feed ? 0 : -EINVAL, NULL, 0);
	return feed;
}

static void test_pcm(struct bus *b) {
	fw89_pcm *stream = NULL;
	int16_t samples[16384] = {-32768, 32767, 0, -1};
	CHECK_INT(fw89_pcm_open(0, 1, &stream), -EINVAL);
	CHECK_INT(fw89_pcm_open(8000, 3, &stream), -EINVAL);
	CHECK_INT(fw89_pcm_open(8000, 1, &stream), 0);
	if (!stream)
		return;
	size_t room = fw89_pcm_room(stream);
	CHECK_INT(fw89_pcm_write(stream, NULL, 1), -EINVAL);
	CHECK_INT(fw89_pcm_write(stream, samples, 4), 4);
	CHECK_INT(fw89_pcm_room(stream), room - 4);
	CHECK_INT(fw89_pcm_queued(stream), 0);
	pthread_t thread;
	CHECK_INT(pthread_create(&thread, NULL, accept_pcm, b), 0);
	CHECK_INT(fw89_pcm_close(stream, true), 0);
	void *feed = NULL;
	CHECK_INT(pthread_join(thread, &feed), 0);
	CHECK(feed != NULL);
	if (feed) {
		struct dec_reader reader;
		uint8_t header[44], expected[44];
		int16_t received[4];
		audiod_feed_reader(feed, &reader);
		audiod_feed_pcm_header(expected, 8000, 1);
		CHECK_INT(reader.read(reader.ctx, header, sizeof(header)), sizeof(header));
		CHECK_INT(memcmp(header, expected, sizeof(header)), 0);
		CHECK_INT(reader.read(reader.ctx, received, sizeof(received)), sizeof(received));
		CHECK_INT(memcmp(received, samples, sizeof(received)), 0);
		CHECK_INT(reader.read(reader.ctx, received, sizeof(received)), 0);
		audiod_feed_unref(feed);
	}

	CHECK_INT(fw89_pcm_open(44100, 2, &stream), 0);
	if (!stream)
		return;
	room = fw89_pcm_room(stream);
	CHECK(room > 0 && room <= 8192);
	CHECK_INT(pthread_create(&thread, NULL, accept_pcm, b), 0);
	CHECK_INT(fw89_pcm_write(stream, samples, 8192), room);
	CHECK_INT(pthread_join(thread, &feed), 0);
	CHECK_INT(fw89_pcm_room(stream), 0);
	CHECK_INT(fw89_pcm_write(stream, samples, 1), 0);
	CHECK(feed != NULL);
	if (feed) {
		struct dec_reader reader;
		uint8_t bytes[44];
		audiod_feed_reader(feed, &reader);
		CHECK_INT(fw89_pcm_queued(stream), room);
		CHECK_INT(reader.read(reader.ctx, bytes, 4), 4);
		CHECK_INT(fw89_pcm_queued(stream), room);
		CHECK_INT(reader.read(reader.ctx, bytes, 44), 44);
		CHECK_INT(fw89_pcm_queued(stream), room - 1);
		CHECK_INT(fw89_pcm_write(stream, samples, 12), 12);
		CHECK_INT(fw89_pcm_room(stream), 0);
		audiod_feed_abort(feed);
		CHECK_INT(fw89_pcm_room(stream), 0);
		CHECK_INT(fw89_pcm_write(stream, NULL, 0), -EPIPE);
		CHECK_INT(fw89_pcm_write(stream, samples, 1), -EPIPE);
		CHECK_INT(fw89_pcm_queued(stream), 0);
	}
	CHECK_INT(fw89_pcm_close(stream, false), 0);
	if (feed)
		audiod_feed_unref(feed);
}

/* A beep goes to audiod without waiting for an answer: here audiod never gives one. */
static void test_beep(void) {
	fw89_pcm *stream = NULL;
	CHECK_INT(fw89_pcm_open(44100, 2, &stream), -ENOSYS);
	CHECK_INT(fw89_audio_tone(440, 100, 4), -ENOSYS);
	char prefix[24];
	struct bus_msg msg;
	struct timespec t0, t1;
	snprintf(prefix, sizeof(prefix), "/fw89t%ld.", (long)getpid());
	CHECK_INT(bus_set_prefix(prefix), 0);
	struct bus *ui = bus_open(BUS_EP_UI, 0), *audiod = bus_open(BUS_EP_AUDIOD, 0);
	CHECK(ui && audiod);
	if (!ui || !audiod)
		return;
	sdk_port_init(ui);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	CHECK_INT(fw89_audio_beep(FW89_BEEP_WARNING), 0);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	CHECK((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000 < 500);
	CHECK_INT(fw89_audio_beep(FW89_BEEP_WARNING + 1), -ERANGE);
	CHECK_INT(bus_recv(audiod, &msg, 0), (int)sizeof(uint32_t));
	CHECK_INT(msg.h.type, AUDIOD_REQ_BEEP);
	CHECK_INT(msg.h.kind, BUS_K_SEND);
	CHECK_INT(bus_recv(audiod, &msg, 0), -EAGAIN);
	CHECK_INT(fw89_audio_tone(16384, 100, 4), -ERANGE);
	CHECK_INT(fw89_audio_tone(440, 100, 4), 0);
	CHECK_INT(bus_recv(audiod, &msg, 0), (int)sizeof(uint32_t));
	CHECK_INT(msg.h.type, AUDIOD_REQ_TONE);
	uint32_t tone;
	memcpy(&tone, msg.data, sizeof(tone));
	CHECK_INT(AUDIOD_TONE_FREQ(tone), 440);
	CHECK_INT(AUDIOD_TONE_MS(tone), 100);
	CHECK_INT(AUDIOD_TONE_LEVEL(tone), 4);
	test_pcm(audiod);
	sdk_port_init(NULL);
	bus_close(audiod);
	bus_close(ui);
}

/* audiod for test_audio_error: answers each status call with the next of TRACKS. */
struct status_server {
	struct bus *bus;
	const uint32_t *tracks;
	unsigned n;
};

static void *serve_status(void *arg) {
	struct status_server *s = arg;
	for (unsigned i = 0; i < s->n; i++) {
		struct bus_msg msg;
		struct audiod_status st = {.track = s->tracks[i]};
		if (bus_recv(s->bus, &msg, 5000) < 0)
			break;
		CHECK_INT(msg.h.type, AUDIOD_REQ_STATUS);
		CHECK_INT(bus_reply(s->bus, &msg, 0, &st, sizeof(st)), 0);
	}
	return NULL;
}

/* The state has the last error until a later track opens: also a failed open's, which leaves
 * audiod at the track before or at none (0). A stop of the later one doesn't bring it back. */
static void test_audio_error(void) {
	static const uint32_t tracks[] = {5, 5, 6, 0, 7, 0};
	static const int32_t errors[] = {0, -ENOENT, -ENOENT, -ENOENT, 0, 0};
	struct fw89_playback pb;
	struct bus *ui = bus_open(BUS_EP_UI, 0), *audiod = bus_open(BUS_EP_AUDIOD, 0);
	CHECK(ui && audiod);
	if (!ui || !audiod)
		return;
	struct status_server s = {.bus = audiod, .tracks = tracks, .n = 6};
	pthread_t thread;
	CHECK_INT(pthread_create(&thread, NULL, serve_status, &s), 0);
	sdk_port_init(ui);
	for (unsigned i = 0; i < 6; i++) {
		CHECK_INT(fw89_audio_state(&pb), 0);
		CHECK_INT(pb.track, tracks[i]);
		CHECK_INT(pb.error, errors[i]);
		if (i == 0)
			sdk_audio_error_heard(6, -ENOENT);
	}
	pthread_join(thread, NULL);
	/* A later track that only an event told of. */
	sdk_audio_error_heard(8, -EIO);
	sdk_audio_from_status(&(struct audiod_status){.track = 9}, &pb);
	CHECK_INT(sdk_audio_error_at(0), 0);
	/* Another client's sound (a MIDlet's) while the queue is stopped is not the player's. */
	pb.state = FW89_PLAY_PLAYING;
	CHECK_INT(sdk_audio_player_state(&pb, FW89_PLAY_PLAYING), FW89_PLAY_PLAYING);
	CHECK_INT(sdk_audio_player_state(&pb, FW89_PLAY_STOPPED), FW89_PLAY_STOPPED);
	sdk_port_init(NULL);
	bus_close(audiod);
	bus_close(ui);
}

/* The sanitizers' own (their header isn't always installed). */
int __sanitizer_install_malloc_and_free_hooks(void (*malloc_hook)(const volatile void *, size_t),
        void (*free_hook)(const volatile void *));

static size_t largest_alloc;

static void saw_malloc(const volatile void *p, size_t n) {
	(void)p;
	if (n > largest_alloc)
		largest_alloc = n;
}

static void saw_free(const volatile void *p) {
	(void)p;
}

/* Bits as deflate has them: a Huffman code's highest first. */
static void code(uint8_t *out, size_t *at, unsigned bits, unsigned n) {
	while (n--) {
		out[*at / 8] |= (uint8_t)((bits >> n & 1) << (*at % 8));
		++*at;
	}
}

static void test_inflate(void) {
	/* One zero, then 258 more of it 8000 times: 2 MB. */
	static uint8_t bomb[16384], hello[] = {0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00};
	size_t at = 0;
	code(bomb, &at, 6, 3); /* the last block, fixed codes */
	code(bomb, &at, 0x30, 8);
	for (unsigned i = 0; i < 8000; i++)
		code(bomb, &at, 0xc5 << 5, 13);
	code(bomb, &at, 0, 7);
	size_t len = at / 8 + 1, full = 1 + 8000 * 258;

	char out[8] = {0};
	CHECK_INT(fw89_inflate(out, sizeof(out), hello, sizeof(hello)), 5);
	CHECK(!memcmp(out, "hello", 5));
	CHECK_INT(fw89_inflate(out, 5, hello, sizeof(hello)), 5);
	CHECK_INT(fw89_inflate(out, 4, hello, sizeof(hello)), -EINVAL);
	CHECK_INT(fw89_inflate(out, 5, hello, sizeof(hello) - 2), -EINVAL);
	CHECK_INT(fw89_inflate(out, 0, hello, sizeof(hello)), -EINVAL);

	uint8_t *big = malloc(full);
	CHECK(big != NULL);
	/* Neither a second buffer of the output's size nor, without a limit, all of it. */
	__sanitizer_install_malloc_and_free_hooks(saw_malloc, saw_free);
	largest_alloc = 0;
	CHECK_INT(fw89_inflate(big, full, bomb, len), (long)full);
	CHECK_INT(fw89_inflate(big, 0, bomb, len), -EINVAL);
	CHECK(largest_alloc < 65536);
	free(big);
	CHECK_INT(fw89_inflate(NULL, 0, (const uint8_t[]){3, 0}, 2), 0);
}

int main(int argc, char *argv[]) {
	if (argc != 2) {
		fprintf(stderr, "usage: test_sdk WORKDIR\n");
		return 2;
	}
	fw89_code_sync(NULL, 0);
	uint32_t code = 0;
	fw89_code_sync(&code, sizeof(code));
	rm_tree(argv[1]);
	mkdir(argv[1], 0755);
	snprintf(settings_dir, sizeof(settings_dir), "%s/settings", argv[1]);
	snprintf(apps_dir, sizeof(apps_dir), "%s/apps", argv[1]);
	sdk_port_set_dirs(settings_dir, apps_dir);
	sdk_port_init(NULL);
	test_settings();
	test_files();
	test_surface();
	test_audio();
	test_sms_without_service();
	test_media(argv[1]);
	test_media_folders(argv[1]);
	test_media_files(argv[1]);
	test_names();
	test_beep();
	test_audio_error();
	test_inflate();
	return check_result("test_sdk");
}
