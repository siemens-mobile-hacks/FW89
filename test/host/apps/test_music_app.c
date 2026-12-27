/* SPDX-License-Identifier: MIT */
/*
 * The Music app (apps/music/music.c) on stand-ins for the SDK: a file opened while another song
 * plays, and the keys before its folder is read.
 */
#include "sdk_stand_in.h"

#include "music.c"

static struct fw89_playback live; /* audiod's state now */

int fw89_audio_state(struct fw89_playback *out) {
	*out = live;
	return 0;
}
int fw89_audio_state_cached(struct fw89_playback *out) {
	return fw89_audio_state(out);
}
int fw89_audio_pause(void) {
	return 0;
}
int fw89_audio_seek(uint32_t ms) {
	(void)ms;
	return 0;
}
int fw89_audio_set_eq(int preset) {
	(void)preset;
	return 0;
}
int fw89_audio_set_volume(unsigned level) {
	(void)level;
	return 0;
}
unsigned fw89_audio_volume(void) {
	return 5;
}
void fw89_app_keep_running(fw89_app *a, bool keep) {
	(void)a;
	(void)keep;
}
fw89_el fw89_panel(fw89_screen *s, int gap) {
	(void)s;
	(void)gap;
	return 0;
}
fw89_el fw89_el_box(fw89_screen *s, fw89_el parent, unsigned flags, int gap) {
	(void)s;
	(void)parent;
	(void)flags;
	(void)gap;
	return 1;
}
fw89_el fw89_el_text(
        fw89_screen *s, fw89_el parent, unsigned flags, int style, int color, const char *text) {
	(void)style;
	(void)color;
	(void)text;
	return fw89_el_box(s, parent, flags, 0);
}
fw89_el fw89_el_icon(
        fw89_screen *s, fw89_el parent, unsigned flags, uint16_t icon, int size, int color) {
	(void)icon;
	(void)size;
	(void)color;
	return fw89_el_box(s, parent, flags, 0);
}
fw89_el fw89_el_image(fw89_screen *s, fw89_el parent, unsigned flags, const uint16_t *px, int w,
        int h, int stride) {
	(void)px;
	(void)w;
	(void)h;
	(void)stride;
	return fw89_el_box(s, parent, flags, 0);
}
fw89_el fw89_el_bar(
        fw89_screen *s, fw89_el parent, unsigned flags, int width, unsigned value, unsigned max) {
	(void)width;
	(void)value;
	(void)max;
	return fw89_el_box(s, parent, flags, 0);
}
void fw89_el_refresh(fw89_screen *s, fw89_el el) {
	(void)s;
	(void)el;
}
void fw89_el_set_text(fw89_screen *s, fw89_el el, const char *text) {
	(void)s;
	(void)el;
	(void)text;
}
void fw89_el_set_value(fw89_screen *s, fw89_el el, unsigned value) {
	(void)s;
	(void)el;
	(void)value;
}
void fw89_hud(unsigned level, unsigned max) {
	(void)level;
	(void)max;
}
unsigned fw89_list_focus(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_list_set_focus(fw89_screen *s, unsigned focus) {
	(void)s;
	(void)focus;
}
int fw89_ui_size(int size) {
	(void)size;
	return 24;
}
int fw89_media_cover(uint32_t cover, int size, uint16_t *px, size_t cap_px) {
	(void)cover;
	(void)size;
	(void)px;
	(void)cap_px;
	return 0;
}
const char *fw89_media_format_name(int format) {
	(void)format;
	return "MP3";
}
static int next_answer;
int fw89_media_next(void) {
	return next_answer;
}
int fw89_media_prev(void) {
	return 0;
}
int fw89_media_play_pause(void) {
	return 0;
}
int fw89_media_set_repeat(int repeat) {
	(void)repeat;
	return 0;
}
int fw89_media_set_shuffle(bool on) {
	(void)on;
	return 0;
}
static struct fw89_now queue_now = {.song = FW89_MEDIA_NONE};
int fw89_media_now_cached(struct fw89_now *out) {
	*out = queue_now;
	return 0;
}
static const char *song_title = "x";
int fw89_media_song(uint32_t id, struct fw89_song *out) {
	memset(out, 0, sizeof(*out));
	out->id = id;
	out->album_id = FW89_MEDIA_NONE;
	snprintf(out->title, sizeof(out->title), "%s", song_title);
	return id == FW89_MEDIA_NONE ? -ENOENT : 0;
}

static fw89_event_fn event_fn;
static void *event_ctx;

int fw89_subscribe(fw89_app *a, unsigned mask, fw89_event_fn fn, void *ctx) {
	(void)a;
	(void)mask;
	event_fn = fn;
	event_ctx = ctx;
	return 0;
}

/* library.c's part. */
static void no_build(fw89_screen *s) {
	(void)s;
}
const struct fw89_screen_def music_library_def = {.id = "library", .build = no_build};
void music_push_info(fw89_app *a, uint32_t song) {
	(void)a;
	(void)song;
}
void music_push_queue(fw89_app *a) {
	(void)a;
}
void music_push_view(fw89_app *a, int view, uint32_t parent, const char *title) {
	(void)a;
	(void)view;
	(void)parent;
	(void)title;
}
void music_views_follow(struct music *m) {
	(void)m;
}
static void playback(uint32_t track, uint8_t state, uint32_t position_ms) {
	struct fw89_event ev = {.type = FW89_EV_PLAYBACK};
	ev.u.playback.state = state;
	ev.u.playback.track = track;
	ev.u.playback.position_ms = position_ms;
	event_fn(&ev, event_ctx);
}

static void media(void) {
	struct fw89_event ev = {.type = FW89_EV_MEDIA};
	ev.u.media.now = queue_now;
	event_fn(&ev, event_ctx);
}

int main(void) {
	CHECK(fw89_app_music.create(&the_app) == 0);
	struct music *m = the_app.data;
	live = (struct fw89_playback){.state = FW89_PLAY_PLAYING, .track = 6, .position_ms = 40000};
	queue_now = (struct fw89_now){.song = 100, .pos = FW89_MEDIA_NONE, .len = 1,
	        .state = FW89_PLAY_PLAYING};
	fw89_app_music.open(&the_app, "opened:6");
	CHECK(m->have_song && m->front && m->front_kind == MK_NOW);
	/* The song before ends its reports. */
	CHECK(elapsed(m) == 0);
	playback(6, FW89_PLAY_PLAYING, 41000);
	CHECK(elapsed(m) == 0);
	playback(7, FW89_PLAY_PLAYING, 100);
	CHECK(elapsed(m) == 100);

	/* The tags came. */
	song_title = "The title";
	media();
	CHECK(!strcmp(m->song.title, "The title") && elapsed(m) == 100);

	/* The step waits for the folder: this song goes on until another is announced. */
	switch_song(m, true);
	CHECK(elapsed(m) == 100);
	queue_now.song = 101;
	queue_now.pos = 1;
	queue_now.len = 3;
	media();
	CHECK(elapsed(m) == 0);
	playback(8, FW89_PLAY_PLAYING, 5);
	CHECK(elapsed(m) == 5);
	switch_song(m, true);
	CHECK(elapsed(m) == 0);
	playback(9, FW89_PLAY_PLAYING, 6);
	next_answer = -ERANGE; /* the end of the folder */
	switch_song(m, true);
	CHECK(elapsed(m) == 6);

	/* audiod's report of the new track was here first. */
	live = (struct fw89_playback){.state = FW89_PLAY_PLAYING, .track = 10, .position_ms = 20};
	queue_now.song = 200;
	fw89_app_music.open(&the_app, "opened:9");
	CHECK(elapsed(m) == 20);

	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_music.destroy(&the_app);
	return failures ? 1 : 0;
}
