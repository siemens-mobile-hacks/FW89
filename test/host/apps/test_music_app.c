/* SPDX-License-Identifier: MIT */
/*
 * The Music app (apps/music/music.c) on stand-ins for the SDK: a file opened while another song
 * plays, the keys before its folder is read, the ways between the library, Now playing and the
 * queue, the equalizer, and the player of a phone that uses this one as its speaker.
 */
#include <fw89/system/bluetooth.h>
#include <fw89/system/ui.h>
#include "sdk_stand_in.h"

#include "music.c"

static struct fw89_playback live; /* audiod's state now */

int fw89_audio_query_playback(struct fw89_playback *out) {
	*out = live;
	return 0;
}
int fw89_audio_get_playback(struct fw89_playback *out) {
	return fw89_audio_query_playback(out);
}
static unsigned pauses;
int fw89_audio_pause(void) {
	pauses++;
	return 0;
}
int fw89_audio_seek(uint32_t ms) {
	(void)ms;
	return 0;
}
static int eq_set = -1;
int fw89_audio_set_equalizer(enum fw89_equalizer preset) {
	eq_set = preset;
	return 0;
}
int fw89_audio_set_volume(unsigned level) {
	(void)level;
	return 0;
}
unsigned fw89_audio_volume(void) {
	return 5;
}
void fw89_app_set_keep_running(fw89_app *a, bool keep) {
	(void)a;
	(void)keep;
}
static struct fw89_bluetooth_source sender;
static bool has_sender;
int fw89_bluetooth_source_get(struct fw89_bluetooth_source *out) {
	memset(out, 0, sizeof(*out));
	if (!has_sender)
		return -ENOTCONN;
	*out = sender;
	return 0;
}
static int keys_sent[16];
static unsigned key_count;
int fw89_sender_key(int key) {
	CHECK(key_count < 16);
	keys_sent[key_count++] = key;
	return sender.can_control ? 0 : -ENOTCONN;
}
static char drawn[600]; /* the texts of the screen built last */
fw89_element fw89_screen_set_panel(fw89_screen *s, enum fw89_gap gap) {
	drawn[0] = 0;
	(void)s;
	(void)gap;
	return 0;
}
fw89_element fw89_panel_add_box(fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_gap gap) {
	(void)s;
	(void)parent;
	(void)flags;
	(void)gap;
	return 1;
}
fw89_element fw89_panel_add_text(
        fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_text_style style, enum fw89_color color, const char *text) {
	(void)style;
	(void)color;
	size_t n = strlen(drawn);
	snprintf(drawn + n, sizeof(drawn) - n, "%s|", text);
	return fw89_panel_add_box(s, parent, flags, 0);
}
fw89_element fw89_panel_add_icon(
        fw89_screen *s, fw89_element parent, uint32_t flags, uint16_t icon, enum fw89_icon_size size, enum fw89_color color) {
	(void)icon;
	(void)size;
	(void)color;
	return fw89_panel_add_box(s, parent, flags, 0);
}
fw89_element fw89_panel_add_image(fw89_screen *s, fw89_element parent, uint32_t flags, const uint16_t *px, int w,
        int h, int stride) {
	(void)px;
	(void)w;
	(void)h;
	(void)stride;
	return fw89_panel_add_box(s, parent, flags, 0);
}
fw89_element fw89_panel_add_progress_bar(
        fw89_screen *s, fw89_element parent, uint32_t flags, int width, unsigned value, unsigned max) {
	(void)width;
	(void)value;
	(void)max;
	return fw89_panel_add_box(s, parent, flags, 0);
}
void fw89_element_redraw_image(fw89_screen *s, fw89_element el) {
	(void)s;
	(void)el;
}
void fw89_element_set_text(fw89_screen *s, fw89_element el, const char *text) {
	(void)s;
	(void)el;
	(void)text;
}
void fw89_element_set_progress(fw89_screen *s, fw89_element el, unsigned value) {
	(void)s;
	(void)el;
	(void)value;
}
void fw89_volume_overlay_show(unsigned level, unsigned max) {
	(void)level;
	(void)max;
}
static unsigned list_focus;
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return list_focus;
}
void fw89_list_set_focused_row(fw89_screen *s, unsigned focus) {
	(void)s;
	list_focus = focus;
}
int fw89_theme_gap(enum fw89_gap gap) {
	(void)gap;
	return 4;
}
void fw89_panel_get_inner_size(fw89_screen *s, int *w, int *h) {
	(void)s;
	*w = 130;
	*h = 114;
}
void fw89_element_place_at(fw89_screen *s, fw89_element el, int x, int y, int w, int h) {
	(void)s;
	(void)el;
	(void)x;
	(void)y;
	(void)w;
	(void)h;
}
int fw89_theme_size(enum fw89_size size) {
	(void)size;
	return 24;
}
int fw89_media_get_cover(uint32_t cover, enum fw89_size size, uint16_t *px, size_t cap_px) {
	(void)cover;
	(void)size;
	(void)px;
	(void)cap_px;
	return 0;
}
const char *fw89_media_format_name(enum fw89_media_format format) {
	(void)format;
	return "MP3";
}
static int next_answer;
int fw89_media_skip_to_next_song(void) {
	return next_answer;
}
int fw89_media_skip_to_previous_song(void) {
	return 0;
}
int fw89_media_toggle_playback(void) {
	return 0;
}
int fw89_media_set_repeat(enum fw89_media_repeat repeat) {
	(void)repeat;
	return 0;
}
int fw89_media_set_shuffle(bool on) {
	(void)on;
	return 0;
}
static struct fw89_media_now_playing queue_now = {.song_id = FW89_MEDIA_NONE};
int fw89_media_get_now_playing(struct fw89_media_now_playing *out) {
	*out = queue_now;
	return 0;
}
static const char *song_title = "x";
int fw89_media_get_song(uint32_t id, struct fw89_media_song *out) {
	memset(out, 0, sizeof(*out));
	out->id = id;
	out->album_id = FW89_MEDIA_NONE;
	snprintf(out->title, sizeof(out->title), "%s", song_title);
	return id == FW89_MEDIA_NONE ? -ENOENT : 0;
}

static fw89_event_callback event_fn;
static void *event_ctx;

int fw89_event_subscribe(fw89_app *a, unsigned mask, fw89_event_callback fn, void *ctx) {
	(void)a;
	(void)mask;
	event_fn = fn;
	event_ctx = ctx;
	return 0;
}

/* library.c's part. */
static void list_built(fw89_screen *s) {
	music_built(s, MK_LIST);
}
const struct fw89_screen_definition music_library_def = {
        .id = "library", .build = list_built, .destroy = music_screen_gone};
static const struct fw89_screen_definition list_def = {
        .id = "songs", .build = list_built, .destroy = music_screen_gone};
static void queue_built(fw89_screen *s) {
	music_built(s, MK_QUEUE);
	fw89_screen_set_title_progress(s, music_progress(music_of(s)));
}
const struct fw89_screen_definition music_queue_def = {
        .id = "queue", .build = queue_built, .destroy = music_screen_gone};
static uint32_t album_shown;
void music_show_album(fw89_app *a, uint32_t album, const char *title) {
	(void)a;
	(void)title;
	album_shown = album;
}
unsigned music_song_items(const char **items) {
	items[0] = "info";
	items[1] = "delete";
	return 2;
}
static int act = -1;
void music_song_act(fw89_screen *s, uint32_t song, int i) {
	(void)s;
	(void)song;
	act = i;
}
void music_views_follow(struct music *m) {
	(void)m;
}
static void playback(uint32_t track, uint8_t state, uint32_t position_ms) {
	struct fw89_event ev = {.type = FW89_EVENT_PLAYBACK};
	ev.data.playback.state = state;
	ev.data.playback.track_id = track;
	ev.data.playback.position_ms = position_ms;
	event_fn(&ev, event_ctx);
}

static void media(void) {
	struct fw89_event ev = {.type = FW89_EVENT_MEDIA};
	ev.data.media.now = queue_now;
	event_fn(&ev, event_ctx);
}

static void sender_event(void) {
	event_fn(&(struct fw89_event){.type = FW89_EVENT_BLUETOOTH_SOURCE}, event_ctx);
}

static bool screens(const char *top, const char *below) {
	const fw89_screen *s = the_app.top;
	return s && !strcmp(s->def->id, top) &&
	       (below ? s->below && !strcmp(s->below->def->id, below) && !s->below->below : !s->below);
}

static bool key(uint8_t type, uint8_t role, uint8_t count) {
	struct fw89_key k = {.type = type, .role = role, .repeat_count = count};
	return the_app.top->def->key(the_app.top, &k);
}

static void code(uint8_t c) {
	const struct fw89_key k = {.type = FW89_KEY_PRESS, .code = c};
	CHECK(fw89_app_music.key(&the_app, &k));
}

static unsigned depth(void) {
	unsigned n = 0;
	for (const fw89_screen *s = the_app.top; s; s = s->below)
		n++;
	return n;
}

static bool top_is(const char *id, unsigned screens) {
	bool ok = !strcmp(the_app.top->def->id, id) && depth() == screens;
	if (!ok)
		fprintf(stderr, "top: %s, %u screens\n", the_app.top->def->id, depth());
	return ok;
}

/* * and # between the library, Now playing and the queue. A song is queued. */
static void test_switching(struct music *m) {
	fw89_app_music.open(&the_app, "now-playing");
	CHECK(top_is("now-playing", 2));
	code(FW89_KEY_CODE_STAR);
	CHECK(top_is("library", 1));
	music_push_library(&the_app, &list_def, NULL);
	fw89_screen *list = the_app.top;
	code(FW89_KEY_CODE_STAR);
	CHECK(top_is("now-playing", 3));
	code(FW89_KEY_CODE_STAR);
	CHECK(top_is("songs", 2) && the_app.top == list);
	/* The queue from a list, and from Now playing, which stays below it. */
	code(FW89_KEY_CODE_HASH);
	CHECK(top_is("queue", 3));
	code(FW89_KEY_CODE_HASH);
	CHECK(top_is("now-playing", 3));
	code(FW89_KEY_CODE_HASH);
	CHECK(top_is("queue", 4));
	fw89_screen_pop(the_app.top);
	CHECK(top_is("now-playing", 3) && !m->queue_s);
	code(FW89_KEY_CODE_HASH);
	/* What lies on the queue goes with it, and is no reason for a second one. */
	fw89_screen_push(&the_app, &list_def, NULL);
	code(FW89_KEY_CODE_HASH);
	CHECK(top_is("queue", 4));
	fw89_app_music.open(&the_app, "now-playing");
	CHECK(top_is("now-playing", 3));
	code(FW89_KEY_CODE_HASH);
	code(FW89_KEY_CODE_STAR);
	CHECK(top_is("songs", 2) && !m->now_s && !m->queue_s && m->lib_n == 2);

	/* The queue's line follows the song. */
	code(FW89_KEY_CODE_HASH);
	m->song.duration_ms = 1000;
	playback(30, FW89_PLAYBACK_PLAYING, 250);
	CHECK(title_done == 250);
	playback(30, FW89_PLAYBACK_PLAYING, 500);
	CHECK(title_done == 500);

	/* The menu, with the keys that do the same; digits do nothing. */
	fw89_app_music.open(&the_app, "now-playing");
	for (uint8_t c = FW89_KEY_CODE_1; c <= FW89_KEY_CODE_2; c++) {
		const struct fw89_key k = {.type = FW89_KEY_PRESS, .code = c};
		CHECK(!the_app.top->def->key(the_app.top, &k) && !fw89_app_music.key(&the_app, &k));
	}
	key(FW89_KEY_PRESS, FW89_KEY_ROLE_SOFT_LEFT, 0);
	static const char own[] = "music.library\t*|music.queue\t#|music.shuffle: ";
	CHECK(!strncmp(sheet_items, own, sizeof(own) - 1) &&
	        strstr(sheet_items, "|music.go_to_album|info|delete|"));
	sheet_chosen(the_app.top, 7);
	CHECK(act == 1);
	sheet_chosen(the_app.top, 1);
	CHECK(top_is("queue", 4));
	code(FW89_KEY_CODE_HASH);
	sheet_chosen(the_app.top, 0);
	CHECK(top_is("songs", 2));

	/* Nothing queued: # shows the empty queue, and * stays. */
	struct fw89_media_now_playing was = queue_now;
	queue_now = (struct fw89_media_now_playing){.song_id = FW89_MEDIA_NONE, .queue_position = FW89_MEDIA_NONE};
	media();
	code(FW89_KEY_CODE_STAR);
	CHECK(top_is("songs", 2));
	code(FW89_KEY_CODE_HASH);
	CHECK(top_is("queue", 3) && title_done == -1);
	fw89_app_music.open(&the_app, "now-playing");
	CHECK(top_is("songs", 2));
	code(FW89_KEY_CODE_HASH);
	code(FW89_KEY_CODE_HASH);
	CHECK(top_is("songs", 2));
	fw89_screen_pop(the_app.top);
	queue_now = was;
	media();
}

/* The equalizer tries presets out; only Centre keeps one. */
static void test_equalizer(struct music *m) {
	static const char *const ways[] = {"back", "star", "hash", "away", "kill"};
	for (size_t i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
		fw89_app_music.open(&the_app, "now-playing");
		m->play.equalizer = FW89_EQUALIZER_ROCK;
		list_focus = eq_index(FW89_EQUALIZER_ROCK);
		sheet_chosen(the_app.top, 4);
		CHECK(top_is("equalizer", 3));
		key(FW89_KEY_PRESS, FW89_KEY_ROLE_DOWN, 0);
		CHECK(eq_set == FW89_EQUALIZER_POP);
		if (i == 0) {
			fw89_screen_pop(the_app.top);
			CHECK(top_is("now-playing", 2));
		} else if (i == 1) {
			code(FW89_KEY_CODE_STAR);
			CHECK(top_is("library", 1));
		} else if (i == 2) {
			code(FW89_KEY_CODE_HASH);
			CHECK(top_is("queue", 3));
		} else {
			fw89_app_music.pause(&the_app);
			CHECK(eq_set == FW89_EQUALIZER_ROCK);
			eq_set = FW89_EQUALIZER_ROCK;
			if (i == 3)
				fw89_app_music.resume(&the_app);
			else
				fw89_app_music.open(&the_app, "now-playing");
			CHECK(top_is("now-playing", 2));
		}
		CHECK(eq_set == FW89_EQUALIZER_ROCK && !m->eq_s);
	}
	sheet_chosen(the_app.top, 4);
	key(FW89_KEY_PRESS, FW89_KEY_ROLE_DOWN, 0);
	the_app.top->def->row_chosen(the_app.top, eq_index(FW89_EQUALIZER_POP));
	CHECK(top_is("now-playing", 2) && eq_set == FW89_EQUALIZER_POP && m->play.equalizer == FW89_EQUALIZER_POP);
	fw89_app_music.pause(&the_app);
	CHECK(eq_set == FW89_EQUALIZER_POP);
}

static bool only_sent(int a, int b, int c) {
	const int want[] = {a, b, c};
	unsigned n = c >= 0 ? 3 : b >= 0 ? 2 : a >= 0 ? 1 : 0;
	bool ok = key_count == n && !memcmp(keys_sent, want, n * sizeof(int));
	key_count = 0;
	return ok;
}

/* Music with a queued song that doesn't play, as the test before left it. */
static void test_sender(struct music *m) {
	live.state = FW89_PLAYBACK_STOPPED;
	sender = (struct fw89_bluetooth_source){.active = true,
	        .can_control = true,
	        .can_seek = true,
	        .playing = true,
	        .position_known = true,
	        .song_number = 2,
	        .song_count = 9,
	        .duration_ms = 200000,
	        .position_ms = 65000,
	        .device_name = "Pixel",
	        .title = "Their song",
	        .artist = "Their artist",
	        .genre = "Their genre"};
	has_sender = true;
	sender_event();
	CHECK(screens("sender", NULL));
	CHECK(strstr(drawn, "|Pixel|Their song|Their artist|Their genre|1:05|3:20|"));
	CHECK(strstr(the_app.top->def->switcher_subtitle(the_app.top), "Their song"));

	/* audiod's reports are those of the sender's sound. */
	sender.position_ms = 66000;
	playback(20, FW89_PLAYBACK_PLAYING, 500);
	CHECK(elapsed(m) == 66000 && duration(m) == 200000);

	/* The keys. */
	CHECK(key(FW89_KEY_PRESS, FW89_KEY_ROLE_CENTER, 0) && only_sent(FW89_SENDER_PAUSE, -1, -1));
	key(FW89_KEY_PRESS, FW89_KEY_ROLE_RIGHT, 0);
	CHECK(only_sent(-1, -1, -1));
	key(FW89_KEY_RELEASE, FW89_KEY_ROLE_RIGHT, 0);
	CHECK(only_sent(FW89_SENDER_NEXT, -1, -1));
	key(FW89_KEY_PRESS, FW89_KEY_ROLE_LEFT, 0);
	key(FW89_KEY_REPEAT, FW89_KEY_ROLE_LEFT, 1);
	key(FW89_KEY_REPEAT, FW89_KEY_ROLE_LEFT, 2);
	key(FW89_KEY_RELEASE, FW89_KEY_ROLE_LEFT, 0);
	CHECK(only_sent(FW89_SENDER_REWIND, FW89_SENDER_SEEK_END, -1));
	sender.can_seek = false;
	sender_event();
	key(FW89_KEY_PRESS, FW89_KEY_ROLE_LEFT, 0);
	key(FW89_KEY_REPEAT, FW89_KEY_ROLE_LEFT, 1);
	key(FW89_KEY_RELEASE, FW89_KEY_ROLE_LEFT, 0);
	CHECK(only_sent(-1, -1, -1));

	/* Nothing told about the song: the device stays, and the times go. */
	sender = (struct fw89_bluetooth_source){
	        .active = true, .can_control = true, .song_number = 1, .song_count = 1, .device_name = "Pixel"};
	sender_event();
	CHECK(strstr(drawn, "|Pixel|ui.paused| | |") && !strstr(drawn, "0:00"));

	/* * and # leave the sender's screen alone, and its equalizer. */
	code(FW89_KEY_CODE_STAR);
	code(FW89_KEY_CODE_HASH);
	CHECK(screens("sender", NULL));
	key(FW89_KEY_PRESS, FW89_KEY_ROLE_SOFT_LEFT, 0);
	sheet_chosen(the_app.top, 0);
	code(FW89_KEY_CODE_STAR);
	CHECK(screens("equalizer", "sender"));
	fw89_screen_pop(the_app.top);

	/* The phone's own music from the options, and back. */
	key(FW89_KEY_PRESS, FW89_KEY_ROLE_SOFT_LEFT, 0);
	sheet_chosen(the_app.top, 1);
	CHECK(!strcmp(the_app.top->def->id, "now-playing") && !plays(m));
	fw89_screen_pop(the_app.top);
	CHECK(screens("library", "sender"));
	fw89_app_music.open(&the_app, "now-playing");
	CHECK(screens("sender", NULL));

	/* A file from Files plays here, over the sender's screen; its screens go once the sender plays.
	 */
	live = (struct fw89_playback){.state = FW89_PLAYBACK_PLAYING, .track_id = 21};
	fw89_app_music.open(&the_app, "opened:21");
	CHECK(screens("now-playing", "sender"));
	code(FW89_KEY_CODE_STAR);
	CHECK(screens("library", "sender"));
	code(FW89_KEY_CODE_STAR);
	CHECK(top_is("now-playing", 3));
	fw89_app_music.open(&the_app, "opened:21");
	sender.active = false;
	sender_event();
	CHECK(top_is("now-playing", 3) && plays(m));
	sender.active = sender.playing = true;
	sender_event();
	CHECK(screens("sender", NULL));

	/* A sender that comes while a song plays here waits below it. */
	has_sender = false;
	sender_event();
	CHECK(screens("now-playing", "library"));
	has_sender = true;
	sender.active = sender.playing = false;
	sender_event();
	CHECK(screens("now-playing", "sender"));
	has_sender = false;
	sender_event();
	CHECK(screens("now-playing", "library"));
}

/* The card was out: a queue without an open track is paused, and its place is mediad's. */
static void test_no_track(void) {
	const struct fw89_media_now_playing was = queue_now;
	queue_now.state = FW89_PLAYBACK_PAUSED;
	queue_now.position_ms = 73000;
	queue_now.queue_length = 1;
	fw89_app_music.open(&the_app, "now-playing");
	media();
	playback(0, FW89_PLAYBACK_PAUSED, 0);
	fw89_screen_rebuild(the_app.top);
	CHECK(strstr(drawn, "1:13|"));
	queue_now = was;
}

int main(void) {
	CHECK(fw89_app_music.create(&the_app) == 0);
	struct music *m = the_app.data;
	live = (struct fw89_playback){.state = FW89_PLAYBACK_PLAYING, .track_id = 6, .position_ms = 40000};
	queue_now = (struct fw89_media_now_playing){.song_id = 100, .queue_position = FW89_MEDIA_NONE, .queue_length = 1,
	        .state = FW89_PLAYBACK_PLAYING};
	fw89_app_music.open(&the_app, "opened:6");
	CHECK(m->have_song && m->front && m->front_kind == MK_NOW);
	/* The song before ends its reports. */
	CHECK(elapsed(m) == 0);
	playback(6, FW89_PLAYBACK_PLAYING, 41000);
	CHECK(elapsed(m) == 0);
	playback(7, FW89_PLAYBACK_PLAYING, 100);
	CHECK(elapsed(m) == 100);

	/* The tags came. */
	song_title = "The title";
	media();
	CHECK(!strcmp(m->song.title, "The title") && elapsed(m) == 100);

	/* The step waits for the folder: this song goes on until another is announced. */
	switch_song(m, true);
	CHECK(elapsed(m) == 100);
	queue_now.song_id = 101;
	queue_now.queue_position = 1;
	queue_now.queue_length = 3;
	media();
	CHECK(elapsed(m) == 0);
	playback(8, FW89_PLAYBACK_PLAYING, 5);
	CHECK(elapsed(m) == 5);
	switch_song(m, true);
	CHECK(elapsed(m) == 0);
	playback(9, FW89_PLAYBACK_PLAYING, 6);
	next_answer = -ERANGE; /* the end of the folder */
	last_toast[0] = 0;
	switch_song(m, true);
	CHECK(elapsed(m) == 6 && !last_toast[0]);
	next_answer = -EAGAIN; /* a call or a recording has the sound */
	switch_song(m, true);
	CHECK(elapsed(m) == 6 && !strcmp(last_toast, "ui.sound_busy"));

	/* audiod's report of the new track was here first. */
	live = (struct fw89_playback){.state = FW89_PLAYBACK_PLAYING, .track_id = 10, .position_ms = 20};
	queue_now.song_id = 200;
	fw89_app_music.open(&the_app, "opened:9");
	CHECK(elapsed(m) == 20);
	test_switching(m);
	test_equalizer(m);
	test_no_track();
	test_sender(m);

	/* Closed: what plays stops, whatever the last report said. */
	pauses = 0;
	live.state = FW89_PLAYBACK_PLAYING;
	m->play.state = FW89_PLAYBACK_PAUSED;
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_music.destroy(&the_app);
	CHECK(pauses == 1);

	/* The sender is told, as its sound is what plays. */
	sender = (struct fw89_bluetooth_source){.active = true, .can_control = true, .playing = true};
	has_sender = true;
	the_app.data = NULL;
	CHECK(fw89_app_music.create(&the_app) == 0);
	key_count = 0;
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_music.destroy(&the_app);
	CHECK(only_sent(FW89_SENDER_PAUSE, -1, -1) && pauses == 1);
	return failures ? 1 : 0;
}
