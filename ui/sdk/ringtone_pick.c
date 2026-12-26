/* SPDX-License-Identifier: MIT */
/* The screen that chooses a ringtone (fw89/sound.h), on the SDK's own lists, for any app. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <audiod/audiod.h>
#include <fw89/fw89.h>

#include "sdk_port.h"

#define TRY_LEVEL 9

/* The rows: the built-in tones, the file, the stock's tones. */
struct pick {
	int use;
	unsigned stock;
	char tone[FW89_RINGTONE_MAX];
	char name[FW89_NAME_MAX_DATA * 3 + 1];
};

static bool is_file(const struct pick *p) {
	return p->tone[0] == '/';
}

static void tone_at(unsigned i, char tone[12]) {
	if (i < FW89_RINGTONES)
		snprintf(tone, 12, "tone:%u", i);
	else
		snprintf(tone, 12, AUDIOD_STOCK_TONE "%u", (i - FW89_RINGTONES) % 1000u);
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct pick *p = fw89_screen_ctx(s);
	static char name[64];
	if (i == FW89_RINGTONES) {
		r->kind = is_file(p) ? FW89_ROW_DOUBLE : FW89_ROW_SINGLE;
		r->icon = FW89_ICON_FOLDER_SIMPLE;
		r->label = fw89_tr("sound.tone_file");
		if (is_file(p)) {
			fw89_ringtone_name(p->tone, p->name, sizeof(p->name));
			r->sub = p->name;
		}
		r->tail = FW89_TAIL_NEXT;
		return;
	}
	char tone[12];
	tone_at(i, tone);
	fw89_ringtone_name(tone, name, sizeof(name));
	r->label = name;
	r->tail = FW89_TAIL_RADIO;
	r->on = !strcmp(tone, p->tone);
}

static void build(fw89_screen *s) {
	static const char *const titles[FW89_RINGTONE_USES] = {
	        "sound.tone_call", "sound.tone_message", "sound.tone_for_alarm"};
	struct pick *p = fw89_screen_ctx(s);
	fw89_ringtone_get(p->use, p->tone, sizeof(p->tone));
	fw89_title(s, fw89_tr(titles[p->use]));
	unsigned at = FW89_RINGTONES;
	if (!strncmp(p->tone, AUDIOD_STOCK_TONE, sizeof(AUDIOD_STOCK_TONE) - 1))
		at += (unsigned)atoi(p->tone + sizeof(AUDIOD_STOCK_TONE) - 1);
	else if (!is_file(p))
		at = (unsigned)(p->tone[5] - '0');
	p->stock = sdk_audio_stock_tones();
	fw89_list(s, FW89_RINGTONES + 1 + p->stock, -1, row,
	        at <= FW89_RINGTONES + p->stock ? at : FW89_RINGTONES);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool choose(struct pick *p, const char *tone) {
	if (fw89_ringtone_set(p->use, tone) < 0) {
		fw89_error(fw89_tr("sound.save_failed"));
		return false;
	}
	fw89_ringtone_get(p->use, p->tone, sizeof(p->tone));
	fw89_ringtone_try(p->tone, TRY_LEVEL);
	return true;
}

static bool file_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	if (fw89_file_kind(path) != FW89_FILE_AUDIO || strlen(path) >= FW89_RINGTONE_MAX) {
		fw89_error(fw89_tr("sound.not_a_sound"));
		return false;
	}
	return choose(ctx, path);
}

static void activate(fw89_screen *s, unsigned i) {
	struct pick *p = fw89_screen_ctx(s);
	if (i == FW89_RINGTONES) {
		char dir[FW89_RINGTONE_MAX];
		struct fw89_folder_pick def = {.title = fw89_tr("sound.tone_file"), .done = file_chosen};
		if (is_file(p)) {
			snprintf(dir, sizeof(dir), "%.*s", (int)fw89_path_parent_len(p->tone), p->tone);
			def.start = dir;
		}
		fw89_ringtone_stop();
		fw89_file_pick(fw89_screen_app(s), &def, p);
		return;
	}
	char tone[12];
	tone_at(i, tone);
	choose(p, tone);
	fw89_list_set_focus(s, i);
}

static void destroy(fw89_screen *s) {
	fw89_ringtone_stop();
	free(fw89_screen_ctx(s));
}

static const struct fw89_screen_def def = {
        .id = "ringtone", .build = build, .activate = activate, .destroy = destroy};

fw89_screen *fw89_ringtone_pick(fw89_app *app, int use) {
	if (use < 0 || use >= FW89_RINGTONE_USES)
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
