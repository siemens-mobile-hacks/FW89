/* SPDX-License-Identifier: MIT */
/*
 * The Video app (apps/video/video.c) on the host, its player a stand-in: a file whose name starts
 * with a dot plays itself and not a neighbour, and a file that Files opens while Video waits in
 * the background opens alone, without the one before. A file whose pictures turn out to be of a
 * format the player doesn't show is reported as such, and not as unreadable. Play opens a file
 * again that could not be read on, at the place where that was.
 *
 *   test_video_app WORKDIR
 */
#include <fw89/system/video.h>
#include <fw89/system/ui.h>
#include "sdk_stand_in_actions.h"

#include <sys/stat.h>

#include "video.c"

struct fw89_video {
	uint32_t pos;
	bool playing;
};

static const char *failed_fmt; /* playback failed, with pictures of this format */
static int open_err, sound_err;
static const char *audio = "";
static uint32_t length_ms = 60000;

static char opened[8][PATH_LEN * 2];
static unsigned opens, open_now;

bool fw89_video_name(const char *name) {
	const char *dot = strrchr(name, '.');
	return dot && !strcmp(dot, ".mp4");
}
int fw89_video_open(const char *path, uint32_t flags, fw89_video **out) {
	(void)flags;
	CHECK(opens < 8);
	snprintf(opened[opens++ % 8], sizeof(opened[0]), "%s", path);
	if (open_err)
		return open_err;
	if (!(*out = calloc(1, sizeof(**out))))
		return -ENOMEM;
	open_now++;
	return 0;
}
void fw89_video_close(fw89_video *v) {
	open_now -= v != NULL;
	free(v);
}
void fw89_video_get_info(fw89_video *v, struct fw89_video_info *out) {
	(void)v;
	memset(out, 0, sizeof(*out));
	out->width = 32;
	out->height = 16;
	out->duration_ms = length_ms;
	snprintf(out->pixel_format, sizeof(out->pixel_format), "%s", failed_fmt ? failed_fmt : "");
	snprintf(out->audio_codec, sizeof(out->audio_codec), "%s", audio);
}
int fw89_video_sound_error(fw89_video *v) {
	(void)v;
	return sound_err;
}
void fw89_video_get_statistics(fw89_video *v, struct fw89_video_statistics *out) {
	(void)v;
	memset(out, 0, sizeof(*out));
}
void fw89_video_view(fw89_video *v, int box_w, int box_h, int turns, int *w, int *h) {
	(void)v;
	(void)box_w;
	(void)box_h;
	(void)turns;
	*w = *h = 8;
}
bool fw89_video_can_reduce_size(fw89_video *v) {
	(void)v;
	return false;
}
int fw89_video_play(fw89_video *v) {
	v->playing = true;
	return 0;
}
int fw89_video_pause(fw89_video *v) {
	v->playing = false;
	return 0;
}
int fw89_video_seek(fw89_video *v, uint32_t ms) {
	v->pos = ms;
	return 0;
}
uint32_t fw89_video_position_ms(fw89_video *v) {
	return v->pos;
}
enum fw89_video_state fw89_video_get_state(fw89_video *v) {
	return failed_fmt ? FW89_VIDEO_FAILED : v->playing ? FW89_VIDEO_PLAYING : FW89_VIDEO_PAUSED;
}
bool fw89_video_frame(fw89_video *v, uint16_t *px, int stride, uint32_t *seq) {
	(void)v;
	(void)px;
	(void)stride;
	(void)seq;
	return false;
}
int fw89_video_frame_direct(
        fw89_video *v, fw89_screen *s, fw89_element el, int x, int y, uint32_t *seq) {
	(void)v;
	(void)s;
	(void)el;
	(void)x;
	(void)y;
	(void)seq;
	return -1;
}
int fw89_video_frame_rgb_direct(
        fw89_video *v, fw89_screen *s, fw89_element el, int x, int y, uint32_t *seq) {
	return fw89_video_frame_direct(v, s, el, x, y, seq);
}
int fw89_video_set_text_overlay(fw89_video *v, const uint16_t *mask, int x, int y, int w, int h) {
	(void)v, (void)mask, (void)x, (void)y, (void)w, (void)h;
	return -1;
}
void fw89_app_set_keep_screen_on(fw89_app *a, bool on) {
	(void)a;
	(void)on;
}
int fw89_audio_set_volume(unsigned level) {
	(void)level;
	return 0;
}
unsigned fw89_audio_volume(void) {
	return 5;
}
const char *fw89_device_model(void) {
	return "EL71";
}
void fw89_element_redraw_image_part(fw89_screen *s, fw89_element el, int x, int y, int w, int h) {
	(void)s;
	(void)el;
	(void)x;
	(void)y;
	(void)w;
	(void)h;
}
void fw89_volume_overlay_show(unsigned level, unsigned max) {
	(void)level;
	(void)max;
}
/* Every character ten pixels wide, but the ellipsis six. */
bool fw89_text_get_glyph(enum fw89_text_style style, uint32_t codepoint, struct fw89_glyph *out) {
	(void)style;
	*out = (struct fw89_glyph){.advance = codepoint == 0x2026 ? 6 : 10, .line_height = 12, .bits_per_pixel = 1};
	return true;
}
int fw89_text_line_height(enum fw89_text_style style) {
	(void)style;
	return 12;
}
uint16_t fw89_theme_color(enum fw89_color color) {
	return (uint16_t)color;
}
int fw89_settings_open(const struct fw89_settings_definition *def, fw89_settings **out) {
	(void)def;
	*out = NULL;
	return *out ? 0 : -1;
}
void fw89_settings_close(fw89_settings *st) {
	(void)st;
}
int fw89_settings_get_bool(fw89_settings *st, uint16_t id, bool *out) {
	(void)st;
	(void)id;
	*out = false;
	return 0;
}
int fw89_settings_set_bool(fw89_settings *st, uint16_t id, bool value) {
	(void)st;
	(void)id;
	(void)value;
	return 0;
}
int fw89_event_subscribe(fw89_app *a, unsigned mask, fw89_event_callback fn, void *ctx) {
	(void)a;
	(void)mask;
	(void)fn;
	(void)ctx;
	return 0;
}

static char dir[200];

static const char *file(const char *name) {
	static char path[4][300];
	static unsigned i;
	char *p = path[i++ % 4];
	snprintf(p, sizeof(path[0]), "%s/%s", dir, name);
	return p;
}

static void touch(const char *name) {
	FILE *f = fopen(file(name), "w");
	CHECK(f != NULL);
	if (f)
		fclose(f);
}

static bool opened_only(const char *path) {
	bool ok = opens == 1 && open_now == 1 && !strcmp(opened[0], path);
	opens = 0;
	return ok;
}

static void key(uint8_t role) {
	struct fw89_key k = {.type = FW89_KEY_PRESS, .role = role};
	the_app.top->def->key(the_app.top, &k);
}

static void test_play_again(struct player *p) {
	/* The card goes in the middle, and is still away at the first try. */
	fw89_app_video.open(&the_app, file("a.mp4"));
	fw89_video_seek(p->fv, 41000);
	failed_fmt = "";
	fire_timers();
	CHECK(p->state == FW89_VIDEO_FAILED);
	opens = 0;
	failed_fmt = NULL;
	open_err = -ENOENT;
	key(FW89_KEY_ROLE_CENTER);
	CHECK(opens == 1 && open_now == 0 && the_app.top->empty);
	open_err = 0;
	key(FW89_KEY_ROLE_CENTER);
	CHECK(opens == 2 && open_now == 1 && !strcmp(opened[1], file("a.mp4")));
	CHECK(p->fv && p->fv->pos == 41000 && p->fv->playing && p->state == FW89_VIDEO_PLAYING);

	/* Another, shorter file is there now. */
	failed_fmt = "";
	fire_timers();
	failed_fmt = NULL;
	length_ms = 5000;
	key(FW89_KEY_ROLE_CENTER);
	CHECK(p->fv && p->fv->pos == 0 && p->fv->playing);
	length_ms = 60000;

	/* One that isn't a video: it won't be one at the next try either. */
	open_err = -EINVAL;
	fw89_app_video.open(&the_app, file("a.mp4"));
	opens = 0;
	key(FW89_KEY_ROLE_CENTER);
	CHECK(opens == 0);
	open_err = 0;
}

static void test_extra_codecs(void) {
	CHECK(!strcmp(error_key(-ELIBACC), "video.err_extra"));
	CHECK(!strcmp(error_key(-ELIBBAD), "video.err_extra_old"));
	static const struct {
		int err;
		const char *text;
	} sound[] = {{-ELIBACC, "video.no_sound_extra"}, {-ELIBBAD, "video.no_sound_extra_old"},
	        {0, "video.no_sound"}};
	audio = "AC-3";
	for (size_t i = 0; i < sizeof(sound) / sizeof(sound[0]); i++) {
		sound_err = sound[i].err;
		fw89_app_video.open(&the_app, file("a.mp4"));
		CHECK(open_now == 1 && !strncmp(last_toast, sound[i].text, strlen(sound[i].text)));
		CHECK(sound[i].err || !strstr(last_toast, "extra"));
	}
	audio = "";
	sound_err = 0;
}

static bool fits_as(const char *name, int width, const char *want) {
	char out[100];
	name_fit(out, sizeof(out), name, width);
	if (strcmp(out, want))
		printf("%s in %d: %s, not %s\n", name, width, out, want);
	return !strcmp(out, want);
}

/* The overlay's file name: whole, or cut before its extension, and never inside a letter. */
static void test_name_fit(void) {
	CHECK(fits_as("clip.3gp", 80, "clip.3gp"));
	CHECK(fits_as("clip.3gp", 79, "cli….3gp"));
	CHECK(fits_as("Видео из отпуска.3gp", 116, "Видео и….3gp"));
	CHECK(fits_as("Видео из отпуска.3gp", 96, "Видео….3gp")); /* no space before the ellipsis */
	CHECK(fits_as("日本語のビデオ.mp4", 76, "日本語….mp4"));
	CHECK(fits_as("no extension", 56, "no ex…"));
	CHECK(fits_as("a.long sentence", 56, "a.lon…"));
	CHECK(fits_as("\xd0.mp4", 50, "\xd0.mp4"));
}

/* Deleting closes the file first; the next one waits, paused. A broken one has no options about
   its picture. */
static void test_options(struct player *p) {
	opens = 0;
	fw89_app_video.open(&the_app, file("a.mp4"));
	CHECK(opened_only(file("a.mp4")) && p->n == 2);
	key(FW89_KEY_ROLE_SOFT_LEFT);
	CHECK(strstr(sheet_items, "video.rotate|video.info|"));
	pick(p->s, "files.delete");
	CHECK(!strcmp(asked_about, "a.mp4") && !p->fv->playing);
	answer(p->s, true);
	CHECK(access(file("a.mp4"), F_OK) && opened_only(file("b.mp4")) && !p->fv->playing && p->n == 1);
	open_err = -EINVAL;
	fw89_app_video.open(&the_app, file("b.mp4"));
	CHECK(opens == 1 && !p->fv);
	key(FW89_KEY_ROLE_SOFT_LEFT);
	CHECK(!strcmp(sheet_items, "video.start_full|files.send_bt|files.show|files.delete|"));
	pick(p->s, "files.delete");
	answer(p->s, true);
	CHECK(access(file("b.mp4"), F_OK) && !the_app.top);
	open_err = 0;
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	snprintf(dir, sizeof(dir), "%s", argv[1]);
	mkdir(dir, 0755);
	touch("a.mp4");
	touch("b.mp4");
	touch(".hidden.mp4");
	touch("odd.bin");

	test_name_fit();
	CHECK(fw89_app_video.create(&the_app) == 0);
	struct player *p = the_app.data;
	fw89_app_video.open(&the_app, file("a.mp4"));
	CHECK(opened_only(file("a.mp4")) && p->n == 2);
	fw89_app_video.open(&the_app, file(".hidden.mp4"));
	CHECK(opened_only(file(".hidden.mp4")) && p->n == 3);
	fw89_app_video.open(&the_app, file("odd.bin"));
	CHECK(opened_only(file("odd.bin")) && p->n == 3);
	/* Not in the folder's listing: the path alone, no neighbours. */
	fw89_app_video.open(&the_app, file("gone.mp4"));
	CHECK(opened_only(file("gone.mp4")) && p->n == 0);

	/* Brought back by the switcher: the same file, paused where it was. */
	fw89_app_video.open(&the_app, file("a.mp4"));
	CHECK(opened_only(file("a.mp4")));
	fw89_video_seek(p->fv, 7000);
	fw89_app_video.pause(&the_app);
	CHECK(open_now == 0);
	fw89_app_video.resume(&the_app);
	fw89_screen_rebuild(p->s);
	CHECK(!p->s->empty);
	fire_timers();
	CHECK(opened_only(file("a.mp4")));
	CHECK(p->fv && p->fv->pos == 7000 && !p->fv->playing && !p->suspended && !p->reopen);

	/* Brought back and hidden again before the file opened: still to be opened later. */
	fw89_app_video.pause(&the_app);
	fw89_app_video.resume(&the_app);
	fw89_app_video.pause(&the_app);
	fire_timers();
	CHECK(opens == 0 && p->suspended);

	/* Brought back by Files with another file, as fw89_app_start does it. */
	fw89_app_video.resume(&the_app);
	fw89_app_video.open(&the_app, file("b.mp4"));
	fire_timers();
	CHECK(opened_only(file("b.mp4")));
	CHECK(p->fv && p->fv->pos == 0 && p->fv->playing);

	static const struct {
		const char *fmt, *text;
	} why[] = {{"", "video.err_read"}, {"yuv420p", "video.err_read"}, {"gray", "video.err_read"},
	        {"gbrp", "video.err_kind"}, {"pal8", "video.err_kind"}};
	for (size_t i = 0; i < sizeof(why) / sizeof(why[0]); i++) {
		failed_fmt = NULL;
		fw89_app_video.open(&the_app, file("a.mp4"));
		CHECK(opened_only(file("a.mp4")));
		failed_fmt = why[i].fmt;
		fire_timers();
		CHECK(!strcmp(last_error, why[i].text));
	}
	failed_fmt = NULL;
	test_play_again(p);
	test_extra_codecs();
	key(FW89_KEY_ROLE_SOFT_LEFT);
	CHECK(!strcmp(sheet_title, "ui.options"));
	test_options(p);

	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_video.destroy(&the_app);
	return failures ? 1 : 0;
}
