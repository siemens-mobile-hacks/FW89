/* SPDX-License-Identifier: MIT */
/*
 * The Music app: its lifecycle, Now playing, the options sheet and the equalizer (music.h).
 */
#include <ctype.h>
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
	if (m->play.track != m->loose_track)
		m->loose_path[0] = 0;
	m->loose = !m->have_song && m->loose_path[0] && m->play.state != FW89_PLAY_STOPPED;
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

static void refresh(struct music *m) {
	fw89_media_now(&m->now);
	fw89_audio_state(&m->play);
	load_song(m);
	fw89_app_keep_running(m->app, m->play.state == FW89_PLAY_PLAYING);
}

/* --- Now playing ---------------------------------------------------------------------------- */

static uint32_t elapsed(const struct music *m) {
	return m->play.state != FW89_PLAY_STOPPED ? m->play.position_ms : m->now.position_ms;
}

static uint32_t duration(const struct music *m) {
	return m->play.state != FW89_PLAY_STOPPED && m->play.duration_ms ? m->play.duration_ms
	                                                                 : m->song.duration_ms;
}

static void now_build(fw89_screen *s) {
	struct music *m = music_of(s);
	char buf[80], key[32];
	music_built(s, MK_NOW);
	m->el_pos = m->el_bar = -1;
	if (!m->have_song) {
		fw89_empty(s, FW89_ICON_MUSIC_NOTES, fw89_tr("ui.nothing_playing"),
		        fw89_tr("music.nothing_hint"));
		fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_el root = fw89_panel(s, FW89_GAP_M);
	fw89_el top = fw89_el_box(s, root, FW89_EL_ROW | FW89_EL_FILL, FW89_GAP_L);
	int cs = m->cover_edge > 0 ? m->cover_edge : fw89_ui_size(FW89_SIZE_COVER_PLAYER);
	fw89_el_image(s, top, 0, m->cover_edge > 0 ? m->cover : NULL, cs, cs, cs);
	fw89_el meta = fw89_el_box(s, top, FW89_EL_GROW | FW89_EL_FILL, FW89_GAP_XS);
	if (m->loose) {
		/* No queue and no tags: the file's type in place of the position, format and rate. */
		const char *dot = strrchr(m->loose_path, '.');
		snprintf(buf, sizeof(buf), "%s", dot ? dot + 1 : "");
		for (char *c = buf; *c; c++)
			*c = (char)toupper((unsigned char)*c);
		fw89_el_text(s, meta, 0, FW89_TEXT_CAPTION, FW89_C_TEXT3, buf);
	} else {
		fw89_el_text(s, meta, 0, FW89_TEXT_CAPTION, FW89_C_TEXT2,
		        music_of_n(buf, sizeof(buf), m->now.pos + 1, m->now.len));
		if (m->song.bitrate_kbps)
			snprintf(buf, sizeof(buf), "%s · %uk", fw89_media_format_name(m->song.format),
			        (unsigned)m->song.bitrate_kbps);
		else
			snprintf(buf, sizeof(buf), "%s", fw89_media_format_name(m->song.format));
		fw89_el_text(s, meta, 0, FW89_TEXT_CAPTION, FW89_C_TEXT3, buf);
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
	fw89_el_text(s, tx, FW89_EL_DATA, FW89_TEXT_TITLE, FW89_C_TEXT, m->song.title);
	fw89_el_text(s, tx, FW89_EL_DATA, FW89_TEXT_BODY, FW89_C_TEXT,
	        music_or(m->song.artist, "music.unknown_artist"));
	fw89_el_text(s, tx, FW89_EL_DATA, FW89_TEXT_CAPTION, FW89_C_TEXT2,
	        music_or(m->song.album, "music.unknown_album"));
	fw89_el_box(s, root, FW89_EL_GROW, FW89_GAP_0);

	fw89_el pg = fw89_el_box(s, root, FW89_EL_FILL, FW89_GAP_XS);
	m->el_bar = fw89_el_bar(s, pg, FW89_EL_FILL, 0, elapsed(m), duration(m));
	fw89_el times = fw89_el_box(s, pg, FW89_EL_ROW | FW89_EL_FILL, FW89_GAP_0);
	music_mmss(buf, sizeof(buf), elapsed(m));
	m->el_pos = fw89_el_text(s, times, FW89_EL_GROW, FW89_TEXT_CAPTION, FW89_C_TEXT2, buf);
	music_mmss(buf, sizeof(buf), duration(m));
	fw89_el_text(s, times, 0, FW89_TEXT_CAPTION, FW89_C_TEXT2, buf);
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

static bool now_key(fw89_screen *s, const struct fw89_key *k) {
	struct music *m = music_of(s);
	bool press = k->type == FW89_KEY_PRESS;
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
		case FW89_ROLE_LEFT:
			if (press)
				fw89_media_prev();
			return true;
		case FW89_ROLE_RIGHT:
			if (press)
				fw89_media_next();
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
		uint8_t was = m->play.state, eq = m->play.eq;
		bool was_loose = m->loose;
		uint32_t was_ms = m->song.duration_ms;
		m->play = ev->u.playback;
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
		char buf[16];
		music_mmss(buf, sizeof(buf), elapsed(m));
		fw89_el_set_text(f, m->el_pos, buf);
		fw89_el_set_value(f, m->el_bar, elapsed(m));
		return;
	}
	if (ev->type != FW89_EV_MEDIA)
		return;
	m->now = ev->u.media.now;
	if (ev->u.media.library)
		m->cover_edge = -1;
	load_song(m);
	if (!f)
		return;
	if (on_now || m->front_kind == MK_QUEUE ||
	        (ev->u.media.library && m->front_kind != MK_EQ && m->front_kind != MK_INFO))
		fw89_screen_rebuild(f);
}

static int music_create(fw89_app *app) {
	struct music *m = calloc(1, sizeof(*m));
	int cs = fw89_ui_size(FW89_SIZE_COVER_PLAYER);
	if (!m)
		return -1;
	m->app = app;
	m->cover = malloc((size_t)(cs * cs) * sizeof(uint16_t));
	m->cover_edge = -1;
	m->el_pos = m->el_bar = -1;
	fw89_app_set_data(app, m);
	m->sub = fw89_subscribe(
	        app, FW89_EV_MASK(FW89_EV_PLAYBACK) | FW89_EV_MASK(FW89_EV_MEDIA), on_event, m);
	refresh(m);
	if (!fw89_screen_push(app, &music_library_def, NULL))
		return -1;
	if (m->have_song)
		fw89_screen_push(app, &now_def, NULL);
	return 0;
}

static void music_resume(fw89_app *app) {
	refresh(fw89_app_data(app));
}

static void music_open(fw89_app *app, const char *arg) {
	struct music *m = fw89_app_data(app);
	static const char now[] = "now-playing";
	if (strncmp(arg, now, sizeof(now) - 1) || (arg[sizeof(now) - 1] && arg[sizeof(now) - 1] != ':'))
		return;
	m->loose_path[0] = 0;
	if (arg[sizeof(now) - 1] == ':') {
		struct fw89_playback p;
		snprintf(m->loose_path, sizeof(m->loose_path), "%s", arg + sizeof(now));
		m->loose_track = fw89_audio_state(&p) == 0 ? p.track : 0;
	}
	refresh(m);
	if (m->have_song)
		music_push_now(app);
}

static void music_destroy(fw89_app *app) {
	struct music *m = fw89_app_data(app);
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
