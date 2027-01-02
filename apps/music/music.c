/* SPDX-License-Identifier: MIT */
/*
 * The Music app: its lifecycle, Now playing, the options sheet and the equalizer (music.h).
 */
#include <fw89/system/idle.h>
#include <fw89/system/app.h>
#include <fw89/system/bluetooth.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "music.h"

/* The equalizer screen's order (doc/ui/README.md, "equalizer"). */
static const uint8_t eq_order[] = {FW89_EQUALIZER_FLAT, FW89_EQUALIZER_BASS, FW89_EQUALIZER_TREBLE, FW89_EQUALIZER_VOCAL,
        FW89_EQUALIZER_ROCK, FW89_EQUALIZER_POP, FW89_EQUALIZER_JAZZ, FW89_EQUALIZER_CLASSICAL};
#define EQ_N (sizeof(eq_order) / sizeof(eq_order[0]))

static const struct fw89_screen_definition now_def, eq_def;

struct music *music_of(fw89_screen *s) {
	return fw89_app_data(fw89_screen_app(s));
}

void music_built(fw89_screen *s, int kind) {
	struct music *m = music_of(s);
	m->front = s;
	m->front_kind = (uint8_t)kind;
}

void music_screen_gone(fw89_screen *s) {
	struct music *m = music_of(s);
	if (!m)
		return;
	if (m->front == s)
		m->front = NULL;
	if (m->lib_n && m->lib[m->lib_n - 1] == s)
		m->lib_n--;
	fw89_screen **known[] = {&m->now_s, &m->queue_s, &m->sender_s, &m->eq_s};
	for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++)
		if (*known[i] == s)
			*known[i] = NULL;
}

/* --- The screens' order ---------------------------------------------------------------------- */

void music_push_library(fw89_app *app, const struct fw89_screen_definition *def, void *ctx) {
	struct music *m = fw89_app_data(app);
	fw89_screen *below = m->lib_n ? m->lib[m->lib_n - 1] : m->sender_s;
	fw89_screen *s = below ? fw89_screen_replace_above(below, def, ctx) : fw89_screen_push(app, def, ctx);
	if (s && m->lib_n < MUSIC_DEPTH)
		m->lib[m->lib_n++] = s;
}

void music_show_library(fw89_app *app) {
	struct music *m = fw89_app_data(app);
	if (m->lib_n)
		fw89_screen_pop_to(m->lib[m->lib_n - 1]);
	else
		music_push_library(app, &music_library_def, NULL);
}

/* DEF on the library's screens, or on the sender's without one. */
static fw89_screen *on_library(fw89_app *app, const struct fw89_screen_definition *def) {
	struct music *m = fw89_app_data(app);
	fw89_screen *below = m->lib_n ? m->lib[m->lib_n - 1] : m->sender_s;
	return below ? fw89_screen_replace_above(below, def, NULL) : fw89_screen_push(app, def, NULL);
}

void music_show_now(fw89_app *app) {
	struct music *m = fw89_app_data(app);
	if (m->now_s)
		fw89_screen_pop_to(m->now_s);
	else
		m->now_s = on_library(app, &now_def);
}

void music_show_queue(fw89_app *app) {
	struct music *m = fw89_app_data(app);
	m->queue_s = m->now_s ? fw89_screen_replace_above(m->now_s, &music_queue_def, NULL)
	                      : on_library(app, &music_queue_def);
}

/* --- Text ----------------------------------------------------------------------------------- */

void music_mmss(char *buf, size_t len, uint32_t ms) {
	uint32_t s = ms / 1000;
	snprintf(buf, len, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

static void replace(char *buf, size_t len, const char *tmpl, const char *key, const char *value) {
	const char *at = strstr(tmpl, key);
	if (!at) {
		snprintf(buf, len, "%s", tmpl);
		return;
	}
	snprintf(buf, len, "%.*s%s%s", (int)(at - tmpl), tmpl, value, at + strlen(key));
}

const char *music_of_n(char *buf, size_t len, uint32_t i, uint32_t n) {
	char a[16], b[16], tmp[64];
	snprintf(a, sizeof(a), "%u", (unsigned)i);
	snprintf(b, sizeof(b), "%u", (unsigned)n);
	replace(tmp, sizeof(tmp), fw89_tr("music.of"), "{i}", a);
	replace(buf, len, tmp, "{n}", b);
	return buf;
}

const char *music_or(const char *s, const char *key) {
	return s && *s ? s : fw89_tr(key);
}

static const char *eq_name(int eq, char *key, size_t len) {
	snprintf(key, len, "music.eq_names.%d", eq);
	return fw89_tr(key);
}

/* --- State ---------------------------------------------------------------------------------- */

static void load_song(struct music *m) {
	int cs = fw89_theme_size(FW89_SIZE_COVER_PLAYER);
	m->have_song = m->now.song_id != FW89_MEDIA_NONE && fw89_media_get_song(m->now.song_id, &m->song) == 0;
	uint32_t key = m->have_song ? m->song.cover_id : 0;
	if (key == m->cover_key && m->cover_edge >= 0)
		return;
	m->cover_key = key;
	m->cover_edge = 0;
	if (key && m->cover)
		m->cover_edge = fw89_media_get_cover(key, FW89_SIZE_COVER_PLAYER, m->cover, (size_t)(cs * cs));
	if (m->cover_edge < 0)
		m->cover_edge = 0;
}

static void follow_sender(struct music *m);

/* As the events left it: mediad and audiod may be busy opening the track that brought Music up,
   and the events still on their way follow. */
static void refresh(struct music *m) {
	fw89_media_get_now_playing(&m->now);
	fw89_audio_get_playback(&m->play);
	m->switching = m->track_ahead = false;
	load_song(m);
	follow_sender(m);
	fw89_app_set_keep_running(m->app, m->play.state == FW89_PLAYBACK_PLAYING);
}

/* --- Now playing ---------------------------------------------------------------------------- */

static bool on_sender(const struct music *m) {
	return m->front && m->front_kind == MK_SENDER;
}

/* While the sender has the output, audiod's state is that of its sound. A queue without an open
   track counts as paused too, and then the place is mediad's. */
static bool has_track(const struct music *m) {
	return m->play.state != FW89_PLAYBACK_STOPPED && m->play.track_id &&
	       !(m->connected && m->sender.active);
}

static bool plays(const struct music *m) {
	return on_sender(m) ? m->sender.playing : has_track(m) && m->play.state == FW89_PLAYBACK_PLAYING;
}

static uint32_t elapsed(const struct music *m) {
	if (on_sender(m))
		return m->sender.position_ms;
	if (m->switching)
		return 0;
	if (m->scrubbing)
		return m->scrub_ms;
	return has_track(m) ? m->play.position_ms : m->now.position_ms;
}

static uint32_t duration(const struct music *m) {
	if (on_sender(m))
		return m->sender.duration_ms;
	return !m->switching && has_track(m) && m->play.duration_ms ? m->play.duration_ms
	                                                            : m->song.duration_ms;
}

/* In thousandths, so the bar's maximum stays when the song changes in place. */
static unsigned bar_value(const struct music *m) {
	uint32_t d = duration(m), e = elapsed(m);
	return d ? (unsigned)((uint64_t)(e < d ? e : d) * 1000u / d) : 0;
}

int music_progress(const struct music *m) {
	return m->have_song ? (int)bar_value(m) : -1;
}

/* "3/12"; a blank line until mediad has read the folder of a file. */
static const char *queue_place(const struct music *m, char *buf, size_t len) {
	if (m->now.queue_position != FW89_MEDIA_NONE)
		return music_of_n(buf, len, m->now.queue_position + 1, m->now.queue_length);
	snprintf(buf, len, " ");
	return buf;
}

static void format_text(const struct music *m, char *buf, size_t len) {
	if (m->song.bitrate_kbps)
		snprintf(buf, len, "%s · %uk", fw89_media_format_name(m->song.format),
		        (unsigned)m->song.bitrate_kbps);
	else
		snprintf(buf, len, "%s", fw89_media_format_name(m->song.format));
}

static void now_times(struct music *m, fw89_screen *s) {
	char buf[16];
	if (m->el_pos < 0)
		return;
	music_mmss(buf, sizeof(buf), elapsed(m));
	fw89_element_set_text(s, m->el_pos, buf);
	if (m->el_bar >= 0)
		fw89_element_set_progress(s, m->el_bar, bar_value(m));
	music_mmss(buf, sizeof(buf), duration(m));
	fw89_element_set_text(s, m->el_dur, buf);
}

/*
 * Another song with the elements Now playing has: changed in place, a fraction of the time of a
 * rebuild, which holds back the frame and the deferred start of the track alike. Returns false
 * when the screen must be built again.
 */
static bool now_update(struct music *m, fw89_screen *s, bool cover_changed) {
	char buf[80];
	int edge = m->cover_edge > 0 ? m->cover_edge : 0;
	if (m->el_fmt < 0 || !m->have_song || on_sender(m) || edge != m->built_edge ||
	        m->now.shuffle != m->built_shuffle || m->now.repeat != m->built_repeat)
		return false;
	fw89_element_set_text(s, m->el_of, queue_place(m, buf, sizeof(buf)));
	format_text(m, buf, sizeof(buf));
	fw89_element_set_text(s, m->el_fmt, buf);
	fw89_element_set_text(s, m->el_title, m->song.title);
	fw89_element_set_text(s, m->el_artist, music_or(m->song.artist, "music.unknown_artist"));
	fw89_element_set_text(s, m->el_album, music_or(m->song.album, "music.unknown_album"));
	if (edge && cover_changed)
		fw89_element_redraw_image(s, m->el_img);
	now_times(m, s);
	return true;
}

/* What the screen shows beside its times: a song of the queue, or the sender's. */
struct now_text {
	const char *place, *format, *title, *artist, *album, *device;
	bool modes; /* shuffle and repeat */
	bool times;
	bool control;
};

static void now_draw(struct music *m, fw89_screen *s, const struct now_text *t) {
	char buf[16], key[32];
	bool square = fw89_display_is_square();
	if (square)
		fw89_screen_set_layout(s, FW89_SCREEN_LAYOUT_NO_PADDING);
	fw89_element root = fw89_screen_set_panel(s, square ? FW89_GAP_0 : t->device ? FW89_GAP_XS : FW89_GAP_M);
	if (square) {
		/* The sides have their margin; above and below there is no room for one. */
		int w, h, side = fw89_theme_gap(FW89_GAP_S);
		fw89_panel_get_inner_size(s, &w, &h);
		root = fw89_panel_add_box(s, root, 0, FW89_GAP_0);
		fw89_element_place_at(s, root, side, 0, w - 2 * side, h);
	}
	fw89_element top = fw89_panel_add_box(s, root, FW89_ELEMENT_ROW | FW89_ELEMENT_FILL, FW89_GAP_L);
	bool cover = t->modes && m->cover_edge > 0;
	int cs = cover ? m->cover_edge : fw89_theme_size(FW89_SIZE_COVER_PLAYER);
	m->built_edge = cover ? m->cover_edge : 0;
	m->built_shuffle = m->now.shuffle;
	m->built_repeat = m->now.repeat;
	m->el_img = fw89_panel_add_image(s, top, 0, cover ? m->cover : NULL, cs, cs, cs);
	fw89_element meta = fw89_panel_add_box(s, top, FW89_ELEMENT_GROW | FW89_ELEMENT_FILL, FW89_GAP_XS);
	m->el_of = fw89_panel_add_text(s, meta, 0, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, t->place);
	m->el_fmt = fw89_panel_add_text(s, meta, 0, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_HINT, t->format);
	if (t->modes) {
		fw89_element icons = fw89_panel_add_box(s, meta, FW89_ELEMENT_ROW, FW89_GAP_M);
		fw89_panel_add_icon(s, icons, 0, FW89_ICON_SHUFFLE | (m->now.shuffle ? FW89_ICON_FILL : 0),
		        FW89_ICON_SIZE_INLINE, m->now.shuffle ? FW89_COLOR_ACCENT : FW89_COLOR_TEXT_HINT);
		bool rep = m->now.repeat != FW89_MEDIA_REPEAT_OFF;
		fw89_panel_add_icon(s, icons, 0,
		        (m->now.repeat == FW89_MEDIA_REPEAT_ONE ? FW89_ICON_REPEAT_ONCE : FW89_ICON_REPEAT) |
		                (rep ? FW89_ICON_FILL : 0),
		        FW89_ICON_SIZE_INLINE, rep ? FW89_COLOR_ACCENT : FW89_COLOR_TEXT_HINT);
	}
	fw89_element eq = fw89_panel_add_box(s, meta, FW89_ELEMENT_ROW, FW89_GAP_XS);
	fw89_panel_add_icon(s, eq, 0, FW89_ICON_EQUALIZER | FW89_ICON_FILL, FW89_ICON_SIZE_INLINE,
	        m->play.equalizer == FW89_EQUALIZER_FLAT ? FW89_COLOR_TEXT_HINT : FW89_COLOR_ACCENT);
	fw89_panel_add_text(s, eq, 0, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, eq_name(m->play.equalizer, key, sizeof(key)));

	fw89_element tx = fw89_panel_add_box(s, root, FW89_ELEMENT_GROW | FW89_ELEMENT_FILL, FW89_GAP_0);
	if (t->device) {
		fw89_element from = fw89_panel_add_box(s, tx, FW89_ELEMENT_ROW | FW89_ELEMENT_FILL, FW89_GAP_XS);
		fw89_panel_add_icon(s, from, 0, FW89_ICON_BLUETOOTH, FW89_ICON_SIZE_INLINE, FW89_COLOR_ACCENT);
		fw89_panel_add_text(
		        s, from, FW89_ELEMENT_SCROLLS | FW89_ELEMENT_GROW, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, t->device);
	}
	m->el_title = fw89_panel_add_text(s, tx, FW89_ELEMENT_SCROLLS,
	        square ? FW89_TEXT_BODY_STRONG : FW89_TEXT_TITLE, FW89_COLOR_TEXT, t->title);
	m->el_artist = fw89_panel_add_text(s, tx, FW89_ELEMENT_SCROLLS, square ? FW89_TEXT_CAPTION : FW89_TEXT_BODY,
	        FW89_COLOR_TEXT, t->artist);
	m->el_album = fw89_panel_add_text(s, tx, FW89_ELEMENT_SCROLLS, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, t->album);

	if (t->times) {
		fw89_element pg = fw89_panel_add_box(s, root, FW89_ELEMENT_FILL, square ? FW89_GAP_0 : FW89_GAP_XS);
		bool length = t->modes || duration(m);
		if (length)
			m->el_bar = fw89_panel_add_progress_bar(s, pg, FW89_ELEMENT_FILL, 0, bar_value(m), 1000);
		fw89_element times = fw89_panel_add_box(s, pg, FW89_ELEMENT_ROW | FW89_ELEMENT_FILL, FW89_GAP_0);
		music_mmss(buf, sizeof(buf), elapsed(m));
		m->el_pos = fw89_panel_add_text(s, times, FW89_ELEMENT_GROW, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, buf);
		music_mmss(buf, sizeof(buf), duration(m));
		if (length)
			m->el_dur = fw89_panel_add_text(s, times, 0, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, buf);
	}
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"),
	        !t->control ? FW89_ICON_NONE
	        : plays(m)  ? FW89_ICON_PAUSE
	                    : FW89_ICON_PLAY,
	        fw89_tr("ui.back"));
}

static void now_built(fw89_screen *s, int kind) {
	struct music *m = music_of(s);
	/* Shown afresh: a hold that started before can't end here, its release went elsewhere. */
	if (m->front != s)
		m->scrubbing = false, m->lr_role = 0;
	music_built(s, kind);
	m->el_pos = m->el_bar = m->el_dur = m->el_of = m->el_fmt = -1;
}

static void now_build(fw89_screen *s) {
	struct music *m = music_of(s);
	char place[80], format[32];
	now_built(s, MK_NOW);
	if (!m->have_song) {
		fw89_screen_set_empty_message(s, FW89_ICON_MUSIC_NOTES, fw89_tr("ui.nothing_playing"),
		        fw89_tr("music.nothing_hint"));
		fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	format_text(m, format, sizeof(format));
	now_draw(m, s,
	        &(struct now_text){.place = queue_place(m, place, sizeof(place)),
	                .format = format,
	                .title = m->song.title,
	                .artist = music_or(m->song.artist, "music.unknown_artist"),
	                .album = music_or(m->song.album, "music.unknown_album"),
	                .modes = true,
	                .times = true,
	                .control = true});
}

static void volume_step(int d) {
	unsigned v = fw89_audio_volume();
	if (d > 0 && v < FW89_VOLUME_MAX)
		v++;
	else if (d < 0 && v > 0)
		v--;
	fw89_audio_set_volume(v);
	fw89_volume_overlay_show(v, FW89_VOLUME_MAX);
}

static void begin_switch(struct music *m) {
	m->switching = m->play.state != FW89_PLAYBACK_STOPPED;
	m->old_track = m->play.track_id;
	m->track_ahead = false;
}

bool music_started(int err) {
	if (err == -EAGAIN)
		fw89_toast_show(fw89_tr("ui.sound_busy"), FW89_ICON_MUSIC_NOTES);
	return err >= 0;
}

static void switch_song(struct music *m, bool next) {
	/* Without a place yet, mediad takes the step later and announces the song then. */
	if (m->now.queue_position != FW89_MEDIA_NONE)
		begin_switch(m);
	if (!music_started(next ? fw89_media_skip_to_next_song() : fw89_media_skip_to_previous_song()))
		m->switching = false;
}

static void eq_open(fw89_app *app) {
	struct music *m = fw89_app_data(app);
	m->eq_before = m->play.equalizer;
	m->eq_trial = true;
	m->eq_s = fw89_screen_push(app, &eq_def, NULL);
}

static void options(fw89_screen *s, unsigned focus);

#define OPTIONS_OWN 6 /* those before the song's (music_song_items) */

static void options_chosen(fw89_screen *s, int index) {
	struct music *m = music_of(s);
	fw89_app *app = fw89_screen_app(s);
	switch (index) {
		case 0:
			music_show_library(app);
			break;
		case 1:
			music_show_queue(app);
			break;
		case 2:
			m->now.shuffle = !m->now.shuffle;
			fw89_media_set_shuffle(m->now.shuffle);
			options(s, 2);
			break;
		case 3:
			m->now.repeat = m->now.repeat == FW89_MEDIA_REPEAT_OFF   ? FW89_MEDIA_REPEAT_ALL
			                : m->now.repeat == FW89_MEDIA_REPEAT_ALL ? FW89_MEDIA_REPEAT_ONE
			                                                   : FW89_MEDIA_REPEAT_OFF;
			fw89_media_set_repeat(m->now.repeat);
			options(s, 3);
			break;
		case 4:
			eq_open(app);
			break;
		case 5:
			if (m->have_song && m->song.album_id != FW89_MEDIA_NONE)
				music_show_album(
				        app, m->song.album_id, music_or(m->song.album, "music.unknown_album"));
			break;
		default:
			if (m->have_song && index >= OPTIONS_OWN)
				music_song_act(s, m->song.id, index - OPTIONS_OWN);
			break;
	}
}

static void options(fw89_screen *s, unsigned focus) {
	struct music *m = music_of(s);
	char library[48], queue[48], shuffle[48], repeat[48], eq[64], key[32];
	snprintf(library, sizeof(library), "%s\t*", fw89_tr("music.library"));
	snprintf(queue, sizeof(queue), "%s\t#", fw89_tr("music.queue"));
	snprintf(shuffle, sizeof(shuffle), "%s: %s", fw89_tr("music.shuffle"),
	        fw89_tr(m->now.shuffle ? "music.on" : "music.off"));
	snprintf(repeat, sizeof(repeat), "%s: %s", fw89_tr("music.repeat"),
	        fw89_tr(m->now.repeat == FW89_MEDIA_REPEAT_ALL   ? "music.repeat_all"
	                : m->now.repeat == FW89_MEDIA_REPEAT_ONE ? "music.repeat_one"
	                                                   : "music.off"));
	snprintf(eq, sizeof(eq), "%s: %s", fw89_tr("music.equalizer"),
	        eq_name(m->play.equalizer, key, sizeof(key)));
	const char *items[OPTIONS_OWN + MUSIC_SONG_ITEMS] = {
	        library, queue, shuffle, repeat, eq, fw89_tr("music.go_to_album")};
	unsigned n = OPTIONS_OWN + (m->have_song ? music_song_items(items + OPTIONS_OWN) : 0);
	fw89_sheet(s, fw89_tr("ui.options"), items, n, focus, options_chosen);
}

/* A held key's scrub step: 2 s per repeat (every 150 ms, so about 13x), 5 s after 3 s held,
   10 s after 6 s. */
static uint32_t scrub_step_ms(unsigned repeats) {
	return repeats < 20 ? 2000 : repeats < 40 ? 5000 : 10000;
}

/* Moves the shown position only: one seek at the release, so slow seeks never pile up. */
static void scrub(struct music *m, fw89_screen *s, bool forward, unsigned repeats) {
	if (!m->scrubbing) {
		struct fw89_playback p;
		if (m->switching || fw89_audio_query_playback(&p) != 0 || p.state == FW89_PLAYBACK_STOPPED)
			return;
		m->play = p;
		m->scrubbing = true;
		m->scrub_ms = p.position_ms;
		m->scrub_track = p.track_id;
	}
	uint32_t step = scrub_step_ms(repeats), d = duration(m);
	if (forward) {
		/* A second short of the end, so the release doesn't land in the next song. */
		uint32_t last = d > 1000 ? d - 1000 : 0;
		m->scrub_ms = d && m->scrub_ms + step > last ? (last > m->scrub_ms ? last : m->scrub_ms)
		                                            : m->scrub_ms + step;
	} else {
		m->scrub_ms = m->scrub_ms > step ? m->scrub_ms - step : 0;
	}
	now_times(m, s);
}

static void scrub_end(struct music *m, fw89_screen *s) {
	struct fw89_playback p;
	m->scrubbing = false;
	/* The song may have changed under the key (its end, or another app): then nothing seeks. */
	if (fw89_audio_query_playback(&p) == 0 && p.track_id == m->scrub_track && p.state != FW89_PLAYBACK_STOPPED &&
	        fw89_audio_seek(m->scrub_ms) == 0) {
		m->play = p;
		m->play.position_ms = m->scrub_ms;
	}
	now_times(m, s);
}

static bool now_key(fw89_screen *s, const struct fw89_key *k) {
	struct music *m = music_of(s);
	bool press = k->type == FW89_KEY_PRESS;
	if (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT) {
		bool forward = k->role == FW89_KEY_ROLE_RIGHT;
		/* A short press changes the song at its release; a held one seeks instead. */
		if (press) {
			m->lr_role = k->role;
			m->scrubbing = false;
		} else if (k->type == FW89_KEY_REPEAT && m->lr_role == k->role) {
			if (m->have_song)
				scrub(m, s, forward, k->repeat_count);
		} else if (k->type == FW89_KEY_RELEASE && m->lr_role == k->role) {
			if (m->scrubbing)
				scrub_end(m, s);
			else
				switch_song(m, forward);
			m->lr_role = 0;
		} else {
			return false;
		}
		return true;
	}
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	switch (k->role) {
		case FW89_KEY_ROLE_UP:
		case FW89_KEY_ROLE_DOWN:
			if (m->have_song) {
				volume_step(k->role == FW89_KEY_ROLE_UP ? 1 : -1);
				return true;
			}
			return false;
		case FW89_KEY_ROLE_CENTER:
			if (press && m->have_song)
				music_started(fw89_media_toggle_playback());
			return true;
		case FW89_KEY_ROLE_SOFT_LEFT:
			if (press)
				options(s, 0);
			return true;
		default:
			return false;
	}
}

static const char *now_where(fw89_screen *s) {
	static char buf[FW89_MEDIA_TEXT_SIZE + 32];
	struct music *m = music_of(s);
	if (!m->have_song)
		return fw89_tr("music.now_playing");
	snprintf(buf, sizeof(buf), "%s · %s", fw89_tr("music.now_playing"), m->song.title);
	return buf;
}

static const struct fw89_screen_definition now_def = {.id = "now-playing",
        .build = now_build,
        .key = now_key,
        .destroy = music_screen_gone,
        .switcher_subtitle = now_where};

/* --- The player of a phone that uses this one as its speaker --------------------------------- */

static void sender_build(fw89_screen *s) {
	struct music *m = music_of(s);
	const struct fw89_bluetooth_source *f = &m->sender;
	char place[80] = " ";
	const char *state = fw89_tr(f->playing ? "ui.playing" : "ui.paused");
	now_built(s, MK_SENDER);
	/* Android counts a player without a list as the first of one. */
	if (f->song_number && f->song_count > 1)
		music_of_n(place, sizeof(place), f->song_number, f->song_count);
	now_draw(m, s,
	        &(struct now_text){.place = place,
	                .format = f->title[0] ? state : " ",
	                .device = f->device_name,
	                .title = f->title[0] ? f->title : state,
	                .artist = f->artist[0] ? f->artist : " ",
	                .album = f->album[0]   ? f->album
	                         : f->genre[0] ? f->genre
	                                       : " ",
	                .times = f->position_known || f->duration_ms,
	                .control = f->can_control});
}

static void this_phone(fw89_app *app) {
	struct music *m = fw89_app_data(app);
	music_show_library(app);
	if (m->have_song)
		music_show_now(app);
}

static void sender_chosen(fw89_screen *s, int index) {
	fw89_app *app = fw89_screen_app(s);
	if (index == 0)
		eq_open(app);
	else if (index == 1)
		this_phone(app);
}

static void sender_seek(struct music *m, bool forward, unsigned repeats) {
	/* Each press moves the sender on, and it lets go of the key by itself after 2 s. */
	if (m->sender.can_seek && repeats % 7 == 1)
		m->seeking |= !fw89_sender_key(forward ? FW89_SENDER_FORWARD : FW89_SENDER_REWIND);
}

static void sender_seek_end(struct music *m) {
	if (m->seeking)
		fw89_sender_key(FW89_SENDER_SEEK_END);
	m->seeking = false;
}

static bool sender_key(fw89_screen *s, const struct fw89_key *k) {
	struct music *m = music_of(s);
	bool press = k->type == FW89_KEY_PRESS;
	char eq[64], key[32];
	switch (k->role) {
		case FW89_KEY_ROLE_LEFT:
		case FW89_KEY_ROLE_RIGHT:
			if (press) {
				sender_seek_end(m);
				m->lr_role = k->role;
			} else if (m->lr_role != k->role) {
				return false;
			} else if (k->type == FW89_KEY_REPEAT) {
				m->scrubbing = true;
				sender_seek(m, k->role == FW89_KEY_ROLE_RIGHT, k->repeat_count);
			} else if (k->type == FW89_KEY_RELEASE) {
				if (!m->scrubbing)
					fw89_sender_key(
					        k->role == FW89_KEY_ROLE_RIGHT ? FW89_SENDER_NEXT : FW89_SENDER_PREV);
				sender_seek_end(m);
				m->scrubbing = false;
				m->lr_role = 0;
			}
			return true;
		case FW89_KEY_ROLE_UP:
		case FW89_KEY_ROLE_DOWN:
			if (press || k->type == FW89_KEY_REPEAT)
				volume_step(k->role == FW89_KEY_ROLE_UP ? 1 : -1);
			return true;
		case FW89_KEY_ROLE_CENTER:
			if (press)
				fw89_sender_key(m->sender.playing ? FW89_SENDER_PAUSE : FW89_SENDER_PLAY);
			return true;
		case FW89_KEY_ROLE_SOFT_LEFT:
			if (press) {
				snprintf(eq, sizeof(eq), "%s: %s", fw89_tr("music.equalizer"),
				        eq_name(m->play.equalizer, key, sizeof(key)));
				const char *items[] = {eq, fw89_tr("music.this_phone")};
				fw89_sheet(s, fw89_tr("ui.options"), items, 2, 0, sender_chosen);
			}
			return true;
		default:
			return false;
	}
}

static void sender_gone(fw89_screen *s) {
	struct music *m = music_of(s);
	if (m)
		sender_seek_end(m);
	music_screen_gone(s);
}

static const char *sender_where(fw89_screen *s) {
	static char buf[FW89_BLUETOOTH_SOURCE_TEXT_SIZE + 72];
	const struct fw89_bluetooth_source *f = &music_of(s)->sender;
	snprintf(buf, sizeof(buf), "%s%s%s", f->title, f->title[0] ? " · " : "", f->device_name);
	return buf;
}

static const struct fw89_screen_definition sender_def = {.id = "sender",
        .build = sender_build,
        .key = sender_key,
        .destroy = sender_gone,
        .switcher_subtitle = sender_where};

/* The sender's or the library's in place of all. */
static void first_screen(struct music *m) {
	fw89_screen *s =
	        fw89_screen_replace_root(m->app, m->connected ? &sender_def : &music_library_def, NULL);
	if (m->connected)
		m->sender_s = s;
	else if (s)
		m->lib[m->lib_n++] = s;
}

/* Music is the sender's player while there is one, and its own again afterwards. A song that plays
 * here, or a file opened over it, has its screen above the sender's until the sender plays. */
static void follow_sender(struct music *m) {
	bool was = m->connected, had_keys = m->sender.active;
	m->connected = fw89_bluetooth_source_get(&m->sender) == 0;
	if (was == m->connected && (!was || had_keys || !m->sender.active))
		return;
	first_screen(m);
	if (m->have_song && !(m->connected && m->sender.active))
		music_show_now(m->app);
}

/* --- Equalizer ------------------------------------------------------------------------------ */

static void eq_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char key[32];
	struct music *m = music_of(s);
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = m->eq_before == eq_order[i];
	r->label = eq_name(eq_order[i], key, sizeof(key));
}

static unsigned eq_index(int eq) {
	for (unsigned i = 0; i < EQ_N; i++)
		if (eq_order[i] == eq)
			return i;
	return 0;
}

static void eq_build(fw89_screen *s) {
	struct music *m = music_of(s);
	music_built(s, MK_EQ);
	fw89_screen_set_title(s, fw89_tr("music.equalizer"));
	fw89_screen_set_list(s, EQ_N, FW89_ROW_SINGLE, eq_row, eq_index(m->eq_before));
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool eq_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	if (k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN) {
		unsigned f = fw89_list_focused_row(s);
		f = (f + (k->role == FW89_KEY_ROLE_UP ? EQ_N - 1 : 1)) % EQ_N;
		fw89_list_set_focused_row(s, f);
		fw89_audio_set_equalizer(eq_order[f]);
		return true;
	}
	return false;
}

static void eq_restore(struct music *m) {
	if (m->eq_trial)
		fw89_audio_set_equalizer(m->eq_before);
	m->eq_trial = false;
}

static void eq_activate(fw89_screen *s, unsigned row) {
	struct music *m = music_of(s);
	char buf[96], key[32];
	fw89_audio_set_equalizer(eq_order[row]);
	m->play.equalizer = eq_order[row];
	m->eq_trial = false;
	replace(buf, sizeof(buf), fw89_tr("music.eq_toast"), "{name}",
	        eq_name(eq_order[row], key, sizeof(key)));
	fw89_screen_pop(s);
	fw89_toast_show(buf, FW89_ICON_EQUALIZER | FW89_ICON_FILL);
}

static void eq_destroy(fw89_screen *s) {
	eq_restore(music_of(s));
	music_screen_gone(s);
}

static const struct fw89_screen_definition eq_def = {.id = "equalizer",
        .build = eq_build,
        .key = eq_key,
        .row_chosen = eq_activate,
        .destroy = eq_destroy};

/* --- The app -------------------------------------------------------------------------------- */

static void on_event(const struct fw89_event *ev, void *ctx) {
	struct music *m = ctx;
	fw89_screen *f = m->front;
	bool on_now = f && (m->front_kind == MK_NOW || m->front_kind == MK_SENDER);
	if (ev->type == FW89_EVENT_BLUETOOTH_SOURCE) {
		follow_sender(m);
		if (m->front && (on_sender(m) || m->front_kind == MK_NOW))
			fw89_screen_rebuild(m->front);
		return;
	}
	if (ev->type == FW89_EVENT_PLAYBACK) {
		uint8_t was = m->play.state, eq = m->play.equalizer;
		uint32_t track_was = m->play.track_id;
		m->play = ev->data.playback;
		if (m->switching && (m->play.track_id != m->old_track || m->play.state == FW89_PLAYBACK_STOPPED))
			m->switching = false;
		else if (m->play.track_id != track_was)
			m->track_ahead = true;
		fw89_app_set_keep_running(m->app, m->play.state == FW89_PLAYBACK_PLAYING);
		if (f && m->front_kind == MK_QUEUE)
			fw89_screen_set_title_progress(f, music_progress(m));
		if (!on_now)
			return;
		/* audiod reports each second, and the sender's position moves on with it. */
		if (on_sender(m))
			fw89_bluetooth_source_get(&m->sender);
		if (eq != m->play.equalizer || (!on_sender(m) && (was != m->play.state || m->el_pos < 0))) {
			fw89_screen_rebuild(f);
			return;
		}
		now_times(m, f);
		return;
	}
	if (ev->type != FW89_EVENT_MEDIA)
		return;
	if (ev->data.media.now.song_id != m->now.song_id && ev->data.media.now.song_id != FW89_MEDIA_NONE &&
	        !m->switching && !m->track_ahead)
		begin_switch(m);
	m->track_ahead = false;
	m->now = ev->data.media.now;
	if (ev->data.media.library_changed) {
		m->cover_edge = -1;
		music_views_follow(m);
	}
	uint32_t cover_was = m->cover_key;
	load_song(m);
	if (!f || on_sender(m))
		return;
	if (on_now && !ev->data.media.library_changed && now_update(m, f, m->cover_key != cover_was))
		return;
	if (on_now || m->front_kind == MK_QUEUE ||
	        (ev->data.media.library_changed && m->front_kind != MK_EQ && m->front_kind != MK_INFO))
		fw89_screen_rebuild(f);
}

static int music_create(fw89_app *app) {
	struct music *m = calloc(1, sizeof(*m));
	int cs = fw89_theme_size(FW89_SIZE_COVER_PLAYER);
	if (!m)
		return -ENOMEM;
	m->app = app;
	m->cover = malloc((size_t)(cs * cs) * sizeof(uint16_t));
	m->cover_edge = -1;
	m->el_pos = m->el_bar = m->el_dur = m->el_of = m->el_fmt = -1;
	fw89_app_set_data(app, m);
	fw89_event_subscribe(app,
	        FW89_EVENT_PLAYBACK | FW89_EVENT_MEDIA |
	                FW89_EVENT_BLUETOOTH_SOURCE,
	        on_event, m);
	refresh(m);
	if (m->connected)
		return 0; /* follow_sender() pushed the screens */
	music_show_library(app);
	if (m->have_song)
		music_show_now(app);
	return 0;
}

static void music_pause(fw89_app *app) {
	eq_restore(fw89_app_data(app));
}

static void music_resume(fw89_app *app) {
	struct music *m = fw89_app_data(app);
	refresh(m);
	if (m->eq_s)
		fw89_screen_pop(m->eq_s);
}

/* * and #: from Now playing and the queue to the library and to each other, and back. */
static bool music_key(fw89_app *app, const struct fw89_key *k) {
	struct music *m = fw89_app_data(app);
	bool star = k->code == FW89_KEY_CODE_STAR;
	if (!star && k->code != FW89_KEY_CODE_HASH)
		return false;
	/* On the sender's screen, and its equalizer, there is no way to the phone's own music. */
	if (k->type != FW89_KEY_PRESS || (!m->lib_n && !m->now_s))
		return true;
	bool over = m->now_s || m->queue_s, on_queue = m->front && m->front == m->queue_s;
	if (star ? over : on_queue && !m->have_song)
		music_show_library(app);
	else if (!star && !on_queue)
		music_show_queue(app);
	else if (m->have_song)
		music_show_now(app);
	return true;
}

/*
 * "now-playing" shows Now playing. "opened:TRACK" does after fw89_media_play_file(): the song
 * shows at once, while audiod may still report TRACK, the one before.
 */
static void music_open(fw89_app *app, const char *arg) {
	struct music *m = fw89_app_data(app);
	static const char opened[] = "opened:";
	bool file = !strncmp(arg, opened, sizeof(opened) - 1);
	if (!file && strcmp(arg, "now-playing"))
		return;
	refresh(m);
	if (file && m->play.track_id == strtoul(arg + sizeof(opened) - 1, NULL, 10))
		begin_switch(m);
	if (m->connected && m->sender.active && !file) {
		if (!on_sender(m))
			first_screen(m);
	} else if (m->have_song) {
		music_show_now(app);
	} else {
		music_show_library(app);
	}
}

static void music_destroy(fw89_app *app) {
	struct music *m = fw89_app_data(app);
	if (!m)
		return;
	/* Closing Music stops playback; the queue stays (doc/ui/README.md, "switcher"). */
	struct fw89_playback now;
	uint8_t state = fw89_audio_query_playback(&now) == 0 ? now.state : m->play.state;
	bool sender = m->connected && m->sender.active && m->sender.playing;
	if (!(sender && fw89_sender_key(FW89_SENDER_PAUSE) == 0) && state == FW89_PLAYBACK_PLAYING)
		fw89_audio_pause();
	free(m->target);
	free(m->cover);
	free(m);
}

const struct fw89_app_definition fw89_app_music = {
        .id = "music",
        .name = "music.name",
        .status_line = "music.status",
        .icon = FW89_ICON_MUSIC_NOTES,
        .create = music_create,
        .pause = music_pause,
        .resume = music_resume,
        .key = music_key,
        .destroy = music_destroy,
        .open = music_open,
};

FW89_IMAGE_WIDGET(music, "player", "both", "extras.player");
