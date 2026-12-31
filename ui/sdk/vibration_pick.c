/* SPDX-License-Identifier: MIT */
/* The screen that chooses a vibration pattern (fw89/sound.h), on the SDK's own lists, for any
 * app. The pattern under the focus plays once, to feel it before it is chosen. */
#include <fw89/system/app.h>
#include <fw89/system/sound.h>
#include <errno.h>
#include <stdlib.h>

#include <fw89/fw89.h>
#include <powerd/powerd.h>

#include "ui/sounds.h"

#define REST_MS 300 /* the focus stays on a row before it plays */

struct pick {
	int use;
	unsigned n, played;
	uint8_t number[POWERD_PATTERN_END];
	fw89_app *app;
	fw89_screen *screen;
	int timer;
	bool told;
};

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct pick *p = fw89_screen_data(s);
	r->label = ui_vibration_name(p->number[i]);
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = p->number[i] == ui_vibration_get(p->use);
}

static void build(fw89_screen *s) {
	static const char *const titles[FW89_RINGTONE_USE_COUNT] = {
	        "sound.vibration_call", "sound.vibration_message", "sound.vibration_alarm"};
	struct pick *p = fw89_screen_data(s);
	int ring, now = ui_vibration_get(p->use);
	uint32_t offered = ui_vibrations(&ring);
	unsigned at = 0;
	p->n = 0;
	for (int i = 0; i < POWERD_PATTERN_END; i++)
		if (offered ? offered >> i & 1 : i == ring) {
			if (i == now)
				at = p->n;
			p->number[p->n++] = (uint8_t)i;
		}
	p->played = at;
	fw89_screen_set_title(s, fw89_tr(titles[p->use]));
	fw89_screen_set_list(s, p->n, FW89_ROW_SINGLE, row, at);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void play(struct pick *p, unsigned i) {
	p->played = i;
	if (!ui_vibration_try(p->number[i]) && !p->told) {
		p->told = true;
		fw89_toast_show(fw89_tr("sound.vibration_locked"), FW89_ICON_VIBRATE);
	}
}

static void rests(void *ctx) {
	struct pick *p = ctx;
	p->timer = 0;
	unsigned i = fw89_list_focused_row(p->screen);
	if (i < p->n && i != p->played)
		play(p, i);
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct pick *p = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	if (k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN) {
		ui_vibration_stop();
		fw89_timer_stop(p->timer);
		p->timer = fw89_timer_start_once(p->app, REST_MS, rests, p);
	}
	return false; /* the list moves */
}

static void activate(fw89_screen *s, unsigned i) {
	struct pick *p = fw89_screen_data(s);
	fw89_timer_stop(p->timer);
	p->timer = 0;
	if (ui_vibration_set(p->use, p->number[i]) < 0)
		fw89_error_show(fw89_tr("sound.save_failed"));
	else
		play(p, i);
	fw89_list_set_focused_row(s, i);
}

static void destroy(fw89_screen *s) {
	struct pick *p = fw89_screen_data(s);
	fw89_timer_stop(p->timer);
	ui_vibration_stop();
	free(p);
}

static const struct fw89_screen_definition def = {.id = "vibration",
        .build = build,
        .key = key,
        .row_chosen = activate,
        .destroy = destroy};

fw89_screen *fw89_vibration_pattern_picker_push(fw89_app *app, int use) {
	if (use < 0 || use >= FW89_RINGTONE_USE_COUNT)
		return NULL;
	struct pick *p = calloc(1, sizeof(*p));
	if (!p)
		return NULL;
	p->use = use;
	p->app = app;
	p->screen = fw89_screen_push(app, &def, p);
	if (!p->screen) {
		free(p);
		return NULL;
	}
	return p->screen;
}
