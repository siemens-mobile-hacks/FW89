/* SPDX-License-Identifier: MIT */
/*
 * The Music app (apps/music/music.c) on stand-ins for the SDK: what becomes of a file played alone
 * when audiod stops. A stop's event names no track, as does one from before the file was opened.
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
int fw89_media_next(void) {
	return 0;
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
int fw89_media_now_cached(struct fw89_now *out) {
	memset(out, 0, sizeof(*out));
	out->song = FW89_MEDIA_NONE;
	return 0;
}
int fw89_media_song(uint32_t id, struct fw89_song *out) {
	(void)id;
	(void)out;
	return -ENOENT;
}
uint32_t fw89_media_song_at(const char *path) {
	(void)path;
	return FW89_MEDIA_NONE;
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

/* library.c's and folder.c's part. */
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
bool music_folder_start(struct music *m, const char *path) {
	(void)m;
	(void)path;
	return false;
}
bool music_folder_pending(const struct music *m) {
	(void)m;
	return false;
}
int music_folder_step(struct music *m, enum music_step how) {
	(void)m;
	(void)how;
	return -ENOENT;
}
void music_folder_stop(struct music *m, bool closing) {
	(void)m;
	(void)closing;
}

static void stopped_event(uint32_t track) {
	struct fw89_event ev = {.type = FW89_EV_PLAYBACK};
	ev.u.playback.state = FW89_PLAY_STOPPED;
	ev.u.playback.track = track;
	event_fn(&ev, event_ctx);
}

int main(void) {
	CHECK(fw89_app_music.create(&the_app) == 0);
	struct music *m = the_app.data;
	live = (struct fw89_playback){.state = FW89_PLAY_PLAYING, .track = 7, .duration_ms = 60000};
	fw89_app_music.open(&the_app, "now-playing:/card/x.mp3");
	CHECK(m->loose && m->play.state == FW89_PLAY_PLAYING);
	/* From before the file was opened. */
	stopped_event(6);
	stopped_event(0);
	CHECK(m->loose && m->play.state == FW89_PLAY_PLAYING);
	/* A PC takes the card: audiod has the file no more. */
	live = (struct fw89_playback){.state = FW89_PLAY_STOPPED};
	stopped_event(0);
	CHECK(!m->loose && m->play.state == FW89_PLAY_STOPPED);

	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_music.destroy(&the_app);
	return failures ? 1 : 0;
}
