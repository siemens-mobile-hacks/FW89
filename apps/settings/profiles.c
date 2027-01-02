/* SPDX-License-Identifier: MIT */
/* Settings > Sound: the sound profiles (doc/ui/README.md, "Sound profiles"). */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/sound.h>
#include <stdio.h>

#include "settings.h"

static const uint16_t hours[] = {1, 2, 4, 8};
#define N_HOURS (sizeof(hours) / sizeof(hours[0]))

static const char *left_time(char *buf, size_t len) {
	unsigned left = fw89_sound_profile_minutes_left();
	snprintf(buf, len, "%u:%02u", left / 60, left % 60);
	return buf;
}

static const char *left_text(char *buf, size_t len) {
	char time[16];
	return st_subst(buf, len, "sound.left", left_time(time, sizeof(time)));
}

const char *profile_summary(void) {
	static char buf[80];
	char left[16];
	const char *name = fw89_sound_profile_name(fw89_sound_profile_current());
	if (!fw89_sound_profile_minutes_left())
		return name;
	/* "left" doesn't fit on 132 px. */
	snprintf(buf, sizeof(buf), "%s, %s", name, left_time(left, sizeof(left)));
	return buf;
}

static bool saved(int err) {
	if (err < 0)
		fw89_error_show(fw89_tr("sound.save_failed"));
	return err >= 0;
}

/* --- One profile ---------------------------------------------------------------------------- */

enum { E_RING, E_MESSAGE, E_VIBRATE, E_RISING, E_COUNT };

static int edited;

static void edit_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static const char *const labels[E_COUNT] = {
	        "sound.ring_level", "sound.message_level", "sound.vibrate", "sound.rising"};
	static char v[2][12];
	struct fw89_sound_profile p;
	fw89_sound_profile_get(edited, &p);
	r->label = fw89_tr(labels[i]);
	if (i <= E_MESSAGE) {
		unsigned level = i == E_RING ? p.ring_volume : p.message_volume;
		snprintf(v[i], sizeof(v[i]), "%u", level);
		r->kind = FW89_ROW_SLIDER;
		r->value = level ? v[i] : fw89_tr("sound.off");
		r->slider_level = (uint8_t)level;
		r->slider_max = FW89_VOLUME_MAX;
	} else {
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = i == E_VIBRATE ? p.vibrate : p.rising_volume;
	}
}

static void edit_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_sound_profile_name(edited));
	fw89_screen_set_list(s, E_COUNT, FW89_ROW_MIXED, edit_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool edit_key(fw89_screen *s, const struct fw89_key *k) {
	unsigned f = fw89_list_focused_row(s);
	/* The volume keys come here once the tone was tried. They don't switch it off: the next press
	   would be the music's. */
	bool quieter = k->role == FW89_KEY_ROLE_VOLUME_DOWN, louder = k->role == FW89_KEY_ROLE_VOLUME_UP;
	if (f > E_MESSAGE || (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT) ||
	        (k->role != FW89_KEY_ROLE_LEFT && k->role != FW89_KEY_ROLE_RIGHT && !quieter && !louder))
		return false;
	louder |= k->role == FW89_KEY_ROLE_RIGHT;
	struct fw89_sound_profile p;
	fw89_sound_profile_get(edited, &p);
	uint8_t *level = f == E_RING ? &p.ring_volume : &p.message_volume;
	if (louder ? *level == FW89_VOLUME_MAX : *level <= quieter)
		return true;
	*level = (uint8_t)(*level + (louder ? 1 : -1));
	if (saved(fw89_sound_profile_set(edited, &p))) {
		char tone[FW89_RINGTONE_SIZE];
		fw89_ringtone_get(f == E_RING ? FW89_RINGTONE_CALL : FW89_RINGTONE_MESSAGE, tone, sizeof(tone));
		if (!*level)
			fw89_ringtone_stop_preview();
		else if (k->type == FW89_KEY_PRESS)
			fw89_ringtone_start_preview(tone, *level);
	}
	fw89_list_set_focused_row(s, f);
	return true;
}

static void edit_activate(fw89_screen *s, unsigned row) {
	if (row <= E_MESSAGE)
		return;
	struct fw89_sound_profile p;
	fw89_sound_profile_get(edited, &p);
	if (row == E_VIBRATE)
		p.vibrate = !p.vibrate;
	else
		p.rising_volume = !p.rising_volume;
	saved(fw89_sound_profile_set(edited, &p));
	fw89_list_set_focused_row(s, row);
}

static void edit_destroy(fw89_screen *s) {
	(void)s;
	fw89_ringtone_stop_preview();
}

static const struct fw89_screen_definition edit_def = {.id = "profile",
        .build = edit_build,
        .key = edit_key,
        .row_chosen = edit_activate,
        .destroy = edit_destroy};

void profile_edit_push(fw89_app *app, int id) {
	edited = id;
	fw89_screen_push(app, &edit_def, NULL);
}

/* --- The list ------------------------------------------------------------------------------- */

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char sub[FW89_SOUND_PROFILE_COUNT][96];
	struct fw89_sound_profile p;
	fw89_sound_profile_get((int)i, &p);
	r->kind = FW89_ROW_DOUBLE;
	r->label = fw89_sound_profile_name((int)i);
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = i == (unsigned)fw89_sound_profile_current();
	if (r->on && fw89_sound_profile_minutes_left()) {
		left_text(sub[i], sizeof(sub[i]));
	} else if (!p.ring_volume && !p.vibrate) {
		snprintf(sub[i], sizeof(sub[i]), "%s", fw89_tr("sound.nothing"));
	} else {
		char level[12], ring[48];
		snprintf(level, sizeof(level), "%u", p.ring_volume);
		snprintf(sub[i], sizeof(sub[i]), "%s, %s",
		        p.ring_volume ? st_subst(ring, sizeof(ring), "sound.ring_at", level)
		               : fw89_tr("sound.no_ring"),
		        fw89_tr(p.vibrate ? "sound.vibrates" : "sound.no_vibration"));
	}
	r->second_line = sub[i];
}

static void build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("sound.profile"));
	fw89_screen_set_list(s, FW89_SOUND_PROFILE_COUNT, FW89_ROW_DOUBLE, row, (unsigned)fw89_sound_profile_current());
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void activate(fw89_screen *s, unsigned i) {
	saved(fw89_sound_profile_activate((int)i, 0));
	fw89_list_set_focused_row(s, i);
}

static void option(fw89_screen *s, int index) {
	if (index < 0)
		return;
	unsigned i = fw89_list_focused_row(s);
	if (!index) {
		profile_edit_push(fw89_screen_app(s), (int)i);
		return;
	}
	saved(fw89_sound_profile_activate((int)i, hours[index - 1] * 60u));
	fw89_list_set_focused_row(s, i);
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	char text[N_HOURS][48];
	const char *items[N_HOURS + 1] = {fw89_tr("sound.change")};
	for (unsigned i = 0; i < N_HOURS; i++)
		items[i + 1] = fw89_trn("sound.use_hours", hours[i], text[i], sizeof(text[i]));
	fw89_sheet(s, fw89_sound_profile_name((int)fw89_list_focused_row(s)), items, N_HOURS + 1, 0, option);
	return true;
}

static const struct fw89_screen_definition def = {
        .id = "profiles", .build = build, .key = key, .row_chosen = activate};

void profiles_push(fw89_app *app) {
	fw89_screen_push(app, &def, NULL);
}
