/* SPDX-License-Identifier: MIT */
/* The screen that chooses a ringtone (fw89/sound.h), on the SDK's own lists, for any app. */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/sound.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <audiod/audiod.h>
#include <fw89/fw89.h>

#include "sdk_port.h"

#define TRY_LEVEL 9 /* in a profile that doesn't ring */

/* The rows: the built-in tones, the file, the stock's tones. */
struct pick {
	int use;
	unsigned stock, level; /* level: of the tone on trial */
	bool stepped;          /* by a held key: the tone follows once it is let go */
	char tone[FW89_RINGTONE_SIZE];
	char name[FW89_FILE_NAME_MAX_UTF16_UNITS * 3 + 1];
};

/* How loud this use rings now: in the current profile, or an alarm. 0: not at all. */
static unsigned level_of(int use) {
	struct fw89_sound_profile p;
	struct fw89_alarm_options o;
	if (use == FW89_RINGTONE_ALARM) {
		fw89_alarm_get_options(&o);
		return o.volume;
	}
	fw89_sound_profile_get(fw89_sound_profile_current(), &p);
	return use == FW89_RINGTONE_CALL ? p.ring_volume : p.message_volume;
}

static int level_save(int use, unsigned level) {
	struct fw89_sound_profile p;
	struct fw89_alarm_options o;
	int id = fw89_sound_profile_current();
	if (use == FW89_RINGTONE_ALARM) {
		fw89_alarm_get_options(&o);
		o.volume = (uint8_t)level;
		return fw89_alarm_set_options(&o);
	}
	fw89_sound_profile_get(id, &p);
	*(use == FW89_RINGTONE_CALL ? &p.ring_volume : &p.message_volume) = (uint8_t)level;
	return fw89_sound_profile_set(id, &p);
}

static bool is_file(const struct pick *p) {
	return p->tone[0] == '/';
}

static void tone_at(unsigned i, char tone[12]) {
	if (i < FW89_RINGTONE_BUILT_IN_COUNT)
		snprintf(tone, 12, "tone:%u", i);
	else
		snprintf(tone, 12, AUDIOD_STOCK_TONE "%u", (i - FW89_RINGTONE_BUILT_IN_COUNT) % 1000u);
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct pick *p = fw89_screen_data(s);
	static char name[64];
	if (i == FW89_RINGTONE_BUILT_IN_COUNT) {
		r->kind = is_file(p) ? FW89_ROW_DOUBLE : FW89_ROW_SINGLE;
		r->icon = FW89_ICON_FOLDER_SIMPLE;
		r->label = fw89_tr("sound.tone_file");
		if (is_file(p)) {
			fw89_ringtone_get_name(p->tone, p->name, sizeof(p->name));
			r->second_line = p->name;
		}
		r->tail = FW89_ROW_TAIL_ARROW;
		return;
	}
	char tone[12];
	tone_at(i, tone);
	fw89_ringtone_get_name(tone, name, sizeof(name));
	r->label = name;
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = !strcmp(tone, p->tone);
}

static void build(fw89_screen *s) {
	static const char *const titles[FW89_RINGTONE_USE_COUNT] = {
	        "sound.tone_call", "sound.tone_message", "sound.tone_for_alarm"};
	struct pick *p = fw89_screen_data(s);
	fw89_ringtone_get(p->use, p->tone, sizeof(p->tone));
	fw89_screen_set_title(s, fw89_tr(titles[p->use]));
	unsigned at = FW89_RINGTONE_BUILT_IN_COUNT;
	if (!strncmp(p->tone, AUDIOD_STOCK_TONE, sizeof(AUDIOD_STOCK_TONE) - 1))
		at += (unsigned)atoi(p->tone + sizeof(AUDIOD_STOCK_TONE) - 1);
	else if (!is_file(p))
		at = (unsigned)(p->tone[5] - '0');
	p->stock = sdk_audio_stock_tones();
	fw89_screen_set_list(s, FW89_RINGTONE_BUILT_IN_COUNT + 1 + p->stock, FW89_ROW_MIXED, row,
	        at <= FW89_RINGTONE_BUILT_IN_COUNT + p->stock ? at : FW89_RINGTONE_BUILT_IN_COUNT);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool choose(struct pick *p, const char *tone) {
	if (fw89_ringtone_set(p->use, tone) < 0) {
		fw89_error_show(fw89_tr("sound.save_failed"));
		return false;
	}
	fw89_ringtone_get(p->use, p->tone, sizeof(p->tone));
	unsigned level = level_of(p->use);
	p->level = level ? level : TRY_LEVEL;
	fw89_ringtone_start_preview(p->tone, p->level);
	return true;
}

/* The volume keys come here once a tone was tried. A profile that doesn't ring stays so. */
static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct pick *p = fw89_screen_data(s);
	bool up = k->role == FW89_KEY_ROLE_VOLUME_UP;
	if (!up && k->role != FW89_KEY_ROLE_VOLUME_DOWN)
		return false;
	if (k->type == FW89_KEY_RELEASE && p->stepped) {
		p->stepped = false;
		fw89_ringtone_start_preview(p->tone, p->level);
	}
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return true;
	if (up ? p->level < FW89_VOLUME_MAX : p->level > 1) {
		p->level += up ? 1 : -1;
		if (level_of(p->use) && level_save(p->use, p->level) < 0) {
			fw89_error_show(fw89_tr("sound.save_failed"));
			return true;
		}
		p->stepped = k->type == FW89_KEY_REPEAT;
		if (!p->stepped)
			fw89_ringtone_start_preview(p->tone, p->level);
	}
	fw89_volume_overlay_show(p->level, FW89_VOLUME_MAX);
	return true;
}

static bool file_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	if (fw89_file_get_kind(path) != FW89_FILE_AUDIO || strlen(path) >= FW89_RINGTONE_SIZE) {
		fw89_error_show(fw89_tr("sound.not_a_sound"));
		return false;
	}
	return choose(ctx, path);
}

static void activate(fw89_screen *s, unsigned i) {
	struct pick *p = fw89_screen_data(s);
	if (i == FW89_RINGTONE_BUILT_IN_COUNT) {
		char dir[FW89_RINGTONE_SIZE];
		struct fw89_folder_picker def = {.title = fw89_tr("sound.tone_file"), .chosen = file_chosen};
		if (is_file(p)) {
			snprintf(dir, sizeof(dir), "%.*s", (int)fw89_path_parent_length(p->tone), p->tone);
			def.start_folder = dir;
		}
		fw89_ringtone_stop_preview();
		fw89_file_pick(fw89_screen_app(s), &def, p);
		return;
	}
	char tone[12];
	tone_at(i, tone);
	choose(p, tone);
	fw89_list_set_focused_row(s, i);
}

static void destroy(fw89_screen *s) {
	fw89_ringtone_stop_preview();
	free(fw89_screen_data(s));
}

static const struct fw89_screen_definition def = {
        .id = "ringtone", .build = build, .key = key, .row_chosen = activate, .destroy = destroy};

fw89_screen *fw89_ringtone_picker_push(fw89_app *app, int use) {
	if (use < 0 || use >= FW89_RINGTONE_USE_COUNT)
		return NULL;
	struct pick *p = calloc(1, sizeof(*p));
	if (!p)
		return NULL;
	p->use = use;
	fw89_screen *s = fw89_screen_push(app, &def, p);
	if (!s)
		free(p);
	return s;
}
