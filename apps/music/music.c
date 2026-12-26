/* SPDX-License-Identifier: MIT */
/*
 * The Music app: its lifecycle, Now playing, the options sheet and the equalizer (music.h).
 */
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "music.h"

/* The equalizer screen's order (doc/ui/README.md, "equalizer"). */
static const uint8_t eq_order[] = {FW89_EQ_FLAT, FW89_EQ_BASS, FW89_EQ_TREBLE, FW89_EQ_VOCAL,
        FW89_EQ_ROCK, FW89_EQ_POP, FW89_EQ_JAZZ, FW89_EQ_CLASSICAL};
#define EQ_N (sizeof(eq_order) / sizeof(eq_order[0]))

static const struct fw89_screen_def now_def, eq_def;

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
	if (m && m->front == s)
		m->front = NULL;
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

static void load_loose(struct music *m) {
	const char *name = strrchr(m->loose_path, '/');
	name = name ? name + 1 : m->loose_path;
	const char *dot = strrchr(name, '.');
	size_t n = dot && dot != name ? (size_t)(dot - name) : strlen(name);
	memset(&m->song, 0, sizeof(m->song));
	m->song.id = FW89_MEDIA_NONE;
	m->song.title_from_name = true;
	snprintf(m->song.title, sizeof(m->song.title), "%.*s", (int)n, name);
	m->song.duration_ms = m->play.duration_ms;
}

static void load_song(struct music *m) {
	int cs = fw89_ui_size(FW89_SIZE_COVER_PLAYER);
	m->have_song = m->now.song != FW89_MEDIA_NONE && fw89_media_song(m->now.song, &m->song) == 0;
	if ((int32_t)(m->play.track - m->loose_track) > 0) {
		m->loose_path[0] = 0;
		m->folder.on = false;
		music_folder_stop(m, false);
	}
	/* Before the library's song: the file isn't in the library, and the queue stopped when it
	   was opened. */
	m->loose = m->loose_path[0] && m->play.state != FW89_PLAY_STOPPED;
	if (m->loose) {
		load_loose(m);
		m->have_song = true;
	}
	uint32_t key = m->have_song ? m->song.cover : 0;
	if (key == m->cover_key && m->cover_edge >= 0)
		return;
	m->cover_key = key;
	m->cover_edge = 0;
	if (key && m->cover)
		m->cover_edge = fw89_media_cover(key, FW89_SIZE_COVER_PLAYER, m->cover, (size_t)(cs * cs));
	if (m->cover_edge < 0)
		m->cover_edge = 0;
}

/* As the events left it: mediad and audiod may be busy opening the track that brought Music up,
   and the events still on their way follow. */
static void refresh(struct music *m) {
	fw89_media_now_cached(&m->now);
	fw89_audio_state_cached(&m->play);
	m->switching = m->track_ahead = false;
	load_song(m);
	fw89_app_keep_running(m->app, m->play.state == FW89_PLAY_PLAYING);
}

/* --- Now playing ---------------------------------------------------------------------------- */

static uint32_t elapsed(const struct music *m) {
	if (m->switching)
		return 0;
	if (m->scrubbing)
		return m->scrub_ms;
	return m->play.state != FW89_PLAY_STOPPED ? m->play.position_ms : m->now.position_ms;
}

static uint32_t duration(const struct music *m) {
	return !m->switching && m->play.state != FW89_PLAY_STOPPED && m->play.duration_ms
	               ? m->play.duration_ms
	               : m->song.duration_ms;
}

/* In thousandths, so the bar's maximum stays when the song changes in place. */
static unsigned bar_value(const struct music *m) {
	uint32_t d = duration(m), e = elapsed(m);
	return d ? (unsigned)((uint64_t)(e < d ? e : d) * 1000u / d) : 0;
}

/* "3/12"; a blank line until mediad's event tells the place of a song Files opened. */
static const char *queue_place(const struct music *m, char *buf, size_t len) {
	if (m->now.pos != FW89_MEDIA_NONE)
		return music_of_n(buf, len, m->now.pos + 1, m->now.len);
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
	music_mmss(buf, sizeof(buf), elapsed(m));
	fw89_el_set_text(s, m->el_pos, buf);
	fw89_el_set_value(s, m->el_bar, bar_value(m));
	music_mmss(buf, sizeof(buf), duration(m));
	fw89_el_set_text(s, m->el_dur, buf);
}

/*
 * Another song with the elements Now playing has: changed in place, a fraction of the time of a
 * rebuild, which holds back the frame and the deferred start of the track alike. Returns false
 * when the screen must be built again.
 */
static bool now_update(struct music *m, fw89_screen *s, bool cover_changed) {
	char buf[80];
	int edge = m->cover_edge > 0 ? m->cover_edge : 0;
	if (m->el_fmt < 0 || !m->have_song || m->loose || edge != m->built_edge ||
	        m->now.shuffle != m->built_shuffle || m->now.repeat != m->built_repeat)
		return false;
	fw89_el_set_text(s, m->el_of, queue_place(m, buf, sizeof(buf)));
	format_text(m, buf, sizeof(buf));
	fw89_el_set_text(s, m->el_fmt, buf);
	fw89_el_set_text(s, m->el_title, m->song.title);
	fw89_el_set_text(s, m->el_artist, music_or(m->song.artist, "music.unknown_artist"));
	fw89_el_set_text(s, m->el_album, music_or(m->song.album, "music.unknown_album"));
	if (edge && cover_changed)
		fw89_el_refresh(s, m->el_img);
	now_times(m, s);
	return true;
}

static void now_build(fw89_screen *s) {
	struct music *m = music_of(s);
	char buf[80], key[32];
	/* Shown afresh: a hold that started before can't end here, its release went elsewhere. */
	if (m->front != s)
		m->scrubbing = false, m->lr_role = 0;
	music_built(s, MK_NOW);
	m->el_pos = m->el_bar = m->el_dur = m->el_of = m->el_fmt = -1;
	if (!m->have_song) {
		fw89_empty(s, FW89_ICON_MUSIC_NOTES, fw89_tr("ui.nothing_playing"),
		        fw89_tr("music.nothing_hint"));
		fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	bool square = fw89_ui_size(FW89_SIZE_SCREEN_H) == fw89_ui_size(FW89_SIZE_SCREEN_W);
	if (square)
		fw89_screen_style(s, FW89_SCREEN_NO_PAD);
	fw89_el root = fw89_panel(s, square ? FW89_GAP_0 : FW89_GAP_M);
	fw89_el top = fw89_el_box(s, root, FW89_EL_ROW | FW89_EL_FILL, FW89_GAP_L);
	int cs = m->cover_edge > 0 ? m->cover_edge : fw89_ui_size(FW89_SIZE_COVER_PLAYER);
	m->built_edge = m->cover_edge > 0 ? m->cover_edge : 0;
	m->built_shuffle = m->now.shuffle;
	m->built_repeat = m->now.repeat;
	m->el_img = fw89_el_image(s, top, 0, m->cover_edge > 0 ? m->cover : NULL, cs, cs, cs);
	fw89_el meta = fw89_el_box(s, top, FW89_EL_GROW | FW89_EL_FILL, FW89_GAP_XS);
	if (m->loose) {
		/* No tags: the place in the folder, and the file's type in place of format and rate. */
		if (m->folder.on && m->folder.len)
			fw89_el_text(s, meta, 0, FW89_TEXT_CAPTION, FW89_C_TEXT2,
			        music_of_n(buf, sizeof(buf), m->folder.pos + 1, m->folder.len));
		const char *dot = strrchr(m->loose_path, '.');
		snprintf(buf, sizeof(buf), "%s", dot ? dot + 1 : "");
		for (char *c = buf; *c; c++)
			*c = (char)toupper((unsigned char)*c);
		fw89_el_text(s, meta, 0, FW89_TEXT_CAPTION, FW89_C_TEXT3, buf);
	} else {
		m->el_of = fw89_el_text(
		        s, meta, 0, FW89_TEXT_CAPTION, FW89_C_TEXT2, queue_place(m, buf, sizeof(buf)));
		format_text(m, buf, sizeof(buf));
		m->el_fmt = fw89_el_text(s, meta, 0, FW89_TEXT_CAPTION, FW89_C_TEXT3, buf);
	}
	fw89_el icons = fw89_el_box(s, meta, FW89_EL_ROW, FW89_GAP_M);
	fw89_el_icon(s, icons, 0, FW89_ICON_SHUFFLE | (m->now.shuffle ? FW89_ICON_FILL : 0),
	        FW89_ICONSIZE_INLINE, m->now.shuffle ? FW89_C_ACCENT : FW89_C_TEXT3);
	bool rep = m->now.repeat != FW89_REPEAT_OFF;
	fw89_el_icon(s, icons, 0,
	        (m->now.repeat == FW89_REPEAT_ONE ? FW89_ICON_REPEAT_ONCE : FW89_ICON_REPEAT) |
	                (rep ? FW89_ICON_FILL : 0),
	        FW89_ICONSIZE_INLINE, rep ? FW89_C_ACCENT : FW89_C_TEXT3);
	fw89_el eq = fw89_el_box(s, meta, FW89_EL_ROW, FW89_GAP_XS);
	fw89_el_icon(s, eq, 0, FW89_ICON_EQUALIZER | FW89_ICON_FILL, FW89_ICONSIZE_INLINE,
	        m->play.eq == FW89_EQ_FLAT ? FW89_C_TEXT3 : FW89_C_ACCENT);
	fw89_el_text(s, eq, 0, FW89_TEXT_CAPTION, FW89_C_TEXT2, eq_name(m->play.eq, key, sizeof(key)));

	fw89_el tx = fw89_el_box(s, root, FW89_EL_FILL, FW89_GAP_0);
	m->el_title = fw89_el_text(s, tx, FW89_EL_DATA,
	        square ? FW89_TEXT_BODY_STRONG : FW89_TEXT_TITLE, FW89_C_TEXT, m->song.title);
	m->el_artist = fw89_el_text(s, tx, FW89_EL_DATA, square ? FW89_TEXT_CAPTION : FW89_TEXT_BODY,
	        FW89_C_TEXT, music_or(m->song.artist, "music.unknown_artist"));
	m->el_album = fw89_el_text(s, tx, FW89_EL_DATA, FW89_TEXT_CAPTION, FW89_C_TEXT2,
	        music_or(m->song.album, "music.unknown_album"));
	fw89_el_box(s, root, FW89_EL_GROW, FW89_GAP_0);

	fw89_el pg = fw89_el_box(s, root, FW89_EL_FILL, square ? FW89_GAP_0 : FW89_GAP_XS);
	m->el_bar = fw89_el_bar(s, pg, FW89_EL_FILL, 0, bar_value(m), 1000);
	fw89_el times = fw89_el_box(s, pg, FW89_EL_ROW | FW89_EL_FILL, FW89_GAP_0);
	music_mmss(buf, sizeof(buf), elapsed(m));
	m->el_pos = fw89_el_text(s, times, FW89_EL_GROW, FW89_TEXT_CAPTION, FW89_C_TEXT2, buf);
	music_mmss(buf, sizeof(buf), duration(m));
	m->el_dur = fw89_el_text(s, times, 0, FW89_TEXT_CAPTION, FW89_C_TEXT2, buf);
	fw89_softkeys(s, fw89_tr("ui.options"),
	        m->play.state == FW89_PLAY_PLAYING ? FW89_ICON_PAUSE : FW89_ICON_PLAY,
	        fw89_tr("ui.back"));
}

static void volume_step(int d) {
	unsigned v = fw89_audio_volume();
	if (d > 0 && v < FW89_VOLUME_MAX)
		v++;
	else if (d < 0 && v > 0)
		v--;
	fw89_audio_set_volume(v);
	fw89_hud(v, FW89_VOLUME_MAX);
}

static void begin_switch(struct music *m) {
	m->switching = m->play.state != FW89_PLAY_STOPPED;
	m->old_track = m->play.track;
	m->track_ahead = false;
}

void music_folder_ready(struct music *m) {
	if (m->loose && m->front && m->front_kind == MK_NOW)
		fw89_screen_rebuild(m->front);
}

/* The file the folder queue opened, on the screen (its title, place and length). */
void music_folder_shown(struct music *m) {
	load_song(m);
	fw89_app_keep_running(m->app, m->play.state == FW89_PLAY_PLAYING);
	if (m->front && m->front_kind == MK_NOW)
		fw89_screen_rebuild(m->front);
}

static void switch_song(struct music *m, bool next) {
	if (m->loose && (m->folder.on || music_folder_pending(m))) {
		m->folder_failed = 0;
		if (music_folder_step(m, next ? MUSIC_STEP_NEXT : MUSIC_STEP_PREV) == 0)
			music_folder_shown(m);
		return;
	}
	begin_switch(m);
	if ((next ? fw89_media_next() : fw89_media_prev()) < 0)
		m->switching = false;
}

static void options(fw89_screen *s, unsigned focus);

static void options_chosen(fw89_screen *s, int index) {
	struct music *m = music_of(s);
	fw89_app *app = fw89_screen_app(s);
	switch (index) {
		case 0:
			fw89_screen_push(app, &music_library_def, NULL);
			break;
		case 1:
			music_push_queue(app);
			break;
		case 2:
			m->now.shuffle = !m->now.shuffle;
			fw89_media_set_shuffle(m->now.shuffle);
			options(s, 2);
			break;
		case 3:
			m->now.repeat = m->now.repeat == FW89_REPEAT_OFF   ? FW89_REPEAT_ALL
			                : m->now.repeat == FW89_REPEAT_ALL ? FW89_REPEAT_ONE
			                                                   : FW89_REPEAT_OFF;
			fw89_media_set_repeat(m->now.repeat);
			options(s, 3);
			break;
		case 4:
			m->eq_before = m->play.eq;
			fw89_screen_push(app, &eq_def, NULL);
			break;
		case 5:
			if (m->have_song && !m->loose)
				music_push_view(app, FW89_MV_ALBUM_SONGS, m->song.album_id,
				        music_or(m->song.album, "music.unknown_album"));
			break;
		case 6:
			if (m->have_song && !m->loose)
				music_push_info(app, m->song.id);
			break;
		default:
			break;
	}
}

static void options(fw89_screen *s, unsigned focus) {
	struct music *m = music_of(s);
	char shuffle[48], repeat[48], eq[64], key[32];
	snprintf(shuffle, sizeof(shuffle), "%s: %s", fw89_tr("music.shuffle"),
	        fw89_tr(m->now.shuffle ? "music.on" : "music.off"));
	snprintf(repeat, sizeof(repeat), "%s: %s", fw89_tr("music.repeat"),
	        fw89_tr(m->now.repeat == FW89_REPEAT_ALL   ? "music.repeat_all"
	                : m->now.repeat == FW89_REPEAT_ONE ? "music.repeat_one"
	                                                   : "music.off"));
	snprintf(eq, sizeof(eq), "%s: %s", fw89_tr("music.equalizer"),
	        eq_name(m->play.eq, key, sizeof(key)));
	const char *items[] = {fw89_tr("music.library"), fw89_tr("music.queue"), shuffle, repeat, eq,
	        fw89_tr("music.go_to_album"), fw89_tr("music.song_info")};
	fw89_sheet(s, fw89_tr("ui.options"), items, sizeof(items) / sizeof(items[0]), focus,
	        options_chosen);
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
		if (m->switching || fw89_audio_state(&p) != 0 || p.state == FW89_PLAY_STOPPED)
			return;
		m->play = p;
		m->scrubbing = true;
		m->scrub_ms = p.position_ms;
		m->scrub_track = p.track;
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
	if (fw89_audio_state(&p) == 0 && p.track == m->scrub_track && p.state != FW89_PLAY_STOPPED &&
	        fw89_audio_seek(m->scrub_ms) == 0) {
		m->play = p;
		m->play.position_ms = m->scrub_ms;
	}
	now_times(m, s);
}

static bool now_key(fw89_screen *s, const struct fw89_key *k) {
	struct music *m = music_of(s);
	bool press = k->type == FW89_KEY_PRESS;
	if (k->role == FW89_ROLE_LEFT || k->role == FW89_ROLE_RIGHT) {
		bool forward = k->role == FW89_ROLE_RIGHT;
		/* A short press changes the song at its release; a held one seeks instead. */
		if (press) {
			m->lr_role = k->role;
			m->scrubbing = false;
		} else if (k->type == FW89_KEY_REPEAT && m->lr_role == k->role) {
			if (m->have_song)
				scrub(m, s, forward, k->count);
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
		case FW89_ROLE_UP:
		case FW89_ROLE_DOWN:
			if (m->have_song) {
				volume_step(k->role == FW89_ROLE_UP ? 1 : -1);
				return true;
			}
			return false;
		case FW89_ROLE_CENTER:
			if (press && m->have_song)
				fw89_media_play_pause();
			return true;
		case FW89_ROLE_SOFT_LEFT:
			if (press)
				options(s, 0);
			return true;
		default:
			break;
	}
	if (!press)
		return false;
	switch (fw89_key_digit(k)) {
		case 1:
			fw89_screen_push(fw89_screen_app(s), &music_library_def, NULL);
			return true;
		case 2:
			music_push_queue(fw89_screen_app(s));
			return true;
		default:
			return false;
	}
}

static const char *now_where(fw89_screen *s) {
	static char buf[FW89_MEDIA_TEXT + 32];
	struct music *m = music_of(s);
	if (!m->have_song)
		return fw89_tr("music.now_playing");
	snprintf(buf, sizeof(buf), "%s · %s", fw89_tr("music.now_playing"), m->song.title);
	return buf;
}

static const struct fw89_screen_def now_def = {.id = "now-playing",
        .build = now_build,
        .key = now_key,
        .destroy = music_screen_gone,
        .where = now_where};

void music_push_now(fw89_app *app) {
	struct music *m = fw89_app_data(app);
	if (m->front && m->front_kind == MK_NOW)
		return;
	fw89_screen_push(app, &now_def, NULL);
}

/* --- Equalizer ------------------------------------------------------------------------------ */

static void eq_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char key[32];
	struct music *m = music_of(s);
	r->tail = FW89_TAIL_RADIO;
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
	fw89_title(s, fw89_tr("music.equalizer"));
	fw89_list(s, EQ_N, FW89_ROW_SINGLE, eq_row, eq_index(m->eq_before));
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool eq_key(fw89_screen *s, const struct fw89_key *k) {
	struct music *m = music_of(s);
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	if (k->role == FW89_ROLE_UP || k->role == FW89_ROLE_DOWN) {
		unsigned f = fw89_list_focus(s);
		f = (f + (k->role == FW89_ROLE_UP ? EQ_N - 1 : 1)) % EQ_N;
		fw89_list_set_focus(s, f);
		fw89_audio_set_eq(eq_order[f]);
		return true;
	}
	if (k->type == FW89_KEY_PRESS &&
	        (k->role == FW89_ROLE_SOFT_RIGHT || k->role == FW89_ROLE_END)) {
		fw89_audio_set_eq(m->eq_before);
		fw89_screen_pop(s);
		return true;
	}
	return false;
}

static void eq_activate(fw89_screen *s, unsigned row) {
	struct music *m = music_of(s);
	char buf[96], key[32];
	fw89_audio_set_eq(eq_order[row]);
	m->play.eq = eq_order[row];
	replace(buf, sizeof(buf), fw89_tr("music.eq_toast"), "{name}",
	        eq_name(eq_order[row], key, sizeof(key)));
	fw89_screen_pop(s);
	fw89_toast(buf, FW89_ICON_EQUALIZER | FW89_ICON_FILL);
}

static void eq_destroy(fw89_screen *s) {
	music_screen_gone(s);
}

static const struct fw89_screen_def eq_def = {.id = "equalizer",
        .build = eq_build,
        .key = eq_key,
        .activate = eq_activate,
        .destroy = eq_destroy};

/* --- The app -------------------------------------------------------------------------------- */

static void on_event(const struct fw89_event *ev, void *ctx) {
	struct music *m = ctx;
	fw89_screen *f = m->front;
	bool on_now = f && m->front_kind == MK_NOW;
	if (ev->type == FW89_EV_PLAYBACK) {
		/* The track before the loose file's, stopped as the file opened. A stop of the file itself
		   has track 0: audiod then has none. */
		if (m->loose_path[0] && (int32_t)(ev->u.playback.track - m->loose_track) < 0) {
			struct fw89_playback live;
			if (ev->u.playback.track || ev->u.playback.error || fw89_audio_state(&live) || live.track)
				return;
		}
		uint8_t was = m->play.state, eq = m->play.eq;
		bool was_loose = m->loose;
		uint32_t was_ms = m->song.duration_ms;
		uint32_t track_was = m->play.track;
		m->play = ev->u.playback;
		if (m->play.error && m->play.track == m->loose_track)
			m->folder_failed = 1;
		/* The folder's file ended (audiod stops at its end, its position the duration) or
		   failed: the next one. A stop elsewhere leaves it where it is. */
		if ((m->folder.on || music_folder_pending(m)) && m->loose_path[0] &&
		        m->play.track == m->loose_track && track_was == m->loose_track &&
		        was != FW89_PLAY_STOPPED && m->play.state == FW89_PLAY_STOPPED &&
		        (m->folder_failed || m->play.position_ms + 500 >= m->play.duration_ms)) {
			m->folder_failed = 0;
			if (music_folder_step(m, MUSIC_STEP_END) != -EINPROGRESS)
				music_folder_shown(m);
			return;
		}
		if (m->switching && (m->play.track != m->old_track || m->play.state == FW89_PLAY_STOPPED))
			m->switching = false;
		else if (m->play.track != track_was)
			m->track_ahead = true;
		fw89_app_keep_running(m->app, m->play.state == FW89_PLAY_PLAYING);
		if (m->loose_path[0])
			load_song(m);
		if (!on_now)
			return;
		if (was != m->play.state || eq != m->play.eq || m->el_pos < 0 || was_loose != m->loose ||
		        (m->loose && was_ms != m->song.duration_ms)) {
			fw89_screen_rebuild(f);
			return;
		}
		now_times(m, f);
		return;
	}
	if (ev->type != FW89_EV_MEDIA)
		return;
	if (ev->u.media.now.song != m->now.song && ev->u.media.now.song != FW89_MEDIA_NONE &&
	        !m->switching && !m->track_ahead)
		begin_switch(m);
	m->track_ahead = false;
	m->now = ev->u.media.now;
	if (ev->u.media.library) {
		m->cover_edge = -1;
		music_views_follow(m);
	}
	uint32_t cover_was = m->cover_key;
	load_song(m);
	if (!f)
		return;
	if (on_now && !ev->u.media.library && now_update(m, f, m->cover_key != cover_was))
		return;
	if (on_now || m->front_kind == MK_QUEUE ||
	        (ev->u.media.library && m->front_kind != MK_EQ && m->front_kind != MK_INFO))
		fw89_screen_rebuild(f);
}

static int music_create(fw89_app *app) {
	struct music *m = calloc(1, sizeof(*m));
	int cs = fw89_ui_size(FW89_SIZE_COVER_PLAYER);
	if (!m)
		return -ENOMEM;
	m->app = app;
	m->cover = malloc((size_t)(cs * cs) * sizeof(uint16_t));
	m->cover_edge = -1;
	m->el_pos = m->el_bar = m->el_dur = m->el_of = m->el_fmt = -1;
	fw89_app_set_data(app, m);
	m->sub = fw89_subscribe(
	        app, FW89_EV_MASK(FW89_EV_PLAYBACK) | FW89_EV_MASK(FW89_EV_MEDIA), on_event, m);
	refresh(m);
	if (!fw89_screen_push(app, &music_library_def, NULL))
		return -ENOMEM;
	if (m->have_song)
		fw89_screen_push(app, &now_def, NULL);
	return 0;
}

static void music_resume(fw89_app *app) {
	refresh(fw89_app_data(app));
}

/*
 * "now-playing" shows Now playing; Files adds the file it started: "now-song:PATH" when the
 * library's queue plays it, "now-playing:PATH" when it plays alone. The song shows at once, from
 * the library or the file's name; mediad's and audiod's events about it follow (its place in the
 * queue, its state), and the folder of a file alone is read on a thread.
 */
static void music_open(fw89_app *app, const char *arg) {
	struct music *m = fw89_app_data(app);
	static const char song[] = "now-song:", file[] = "now-playing:";
	const char *path = NULL;
	bool queued = !strncmp(arg, song, sizeof(song) - 1);
	if (queued)
		path = arg + sizeof(song) - 1;
	else if (!strncmp(arg, file, sizeof(file) - 1))
		path = arg + sizeof(file) - 1;
	else if (strcmp(arg, "now-playing"))
		return;
	refresh(m);
	if (path) {
		m->loose_path[0] = 0;
		m->folder.on = false;
		music_folder_stop(m, false);
		uint32_t id = queued ? fw89_media_song_at(path) : FW89_MEDIA_NONE;
		if (id != FW89_MEDIA_NONE && id != m->now.song) {
			begin_switch(m);
			m->now.song = id;
			m->now.pos = FW89_MEDIA_NONE;
			m->now.position_ms = 0;
		} else if (!queued) {
			/* audiod has opened it: its number tells its events from the track's before. */
			struct fw89_playback p;
			snprintf(m->loose_path, sizeof(m->loose_path), "%s", path);
			m->loose_track = 0;
			if (fw89_audio_state(&p) == 0) {
				m->play = p;
				m->loose_track = p.track;
			}
			m->folder_failed = 0;
			music_folder_start(m, path);
		}
		load_song(m);
		fw89_app_keep_running(m->app, m->play.state == FW89_PLAY_PLAYING);
	}
	if (m->have_song)
		music_push_now(app);
}

static void music_destroy(fw89_app *app) {
	struct music *m = fw89_app_data(app);
	if (!m)
		return;
	music_folder_stop(m, true);
	/* Closing Music stops playback; the queue stays (doc/ui/README.md, "switcher"). */
	if (m->play.state == FW89_PLAY_PLAYING)
		fw89_audio_pause();
	free(m->cover);
	free(m);
}

const struct fw89_app_def fw89_app_music = {
        .id = "music",
        .name = "music.name",
        .status = "music.status",
        .icon = FW89_ICON_MUSIC_NOTES,
        .create = music_create,
        .resume = music_resume,
        .destroy = music_destroy,
        .open = music_open,
};
