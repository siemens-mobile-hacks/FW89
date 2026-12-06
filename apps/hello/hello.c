/* SPDX-License-Identifier: MIT */
/*
 * Hello (debug builds only): the SDK's sample app (sdk/README.md) and its acceptance test
 * (test/ui/hello.walk). A panel with text, icons, a surface and a bar; the battery and card
 * lines follow FW89_EV_BATTERY and FW89_EV_CARD; Left and Right count presses without building the
 * screen again; Centre starts a one-second timer; the left softkey opens a list. Uses only the
 * SDK and POSIX.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>

#define PRESSES_MAX 10

struct hello {
	fw89_app *app;
	fw89_screen *main;
	struct fw89_surface *wave;
	int sub;
	unsigned presses;
	fw89_el battery_icon, battery, card_icon, card, count, bar;
};

static uint16_t battery_icon(const struct fw89_status *st) {
	if (st->charging)
		return FW89_ICON_BATTERY_CHARGING | FW89_ICON_FILL;
	if (st->battery <= 10)
		return FW89_ICON_BATTERY_WARNING | FW89_ICON_FILL;
	return (st->battery >= 80          ? FW89_ICON_BATTERY_FULL
	               : st->battery >= 55 ? FW89_ICON_BATTERY_HIGH
	               : st->battery >= 30 ? FW89_ICON_BATTERY_MEDIUM
	                                   : FW89_ICON_BATTERY_LOW) |
	       FW89_ICON_FILL;
}

static void battery_text(const struct fw89_status *st, char *buf, size_t len) {
	if (st->charging)
		snprintf(buf, len, "%s %u %% · %s", fw89_tr("hello.battery"), st->battery,
		        fw89_tr("hello.charging"));
	else
		snprintf(buf, len, "%s %u %%", fw89_tr("hello.battery"), st->battery);
}

static const char *card_text(const struct fw89_status *st) {
	return fw89_tr(st->card == FW89_CARD_MOUNTED ? "ui.card_in" : "ui.no_card");
}

/* A sine over two periods in the accent colour on the surface colour. */
static void draw_wave(struct fw89_surface *w) {
	static const int8_t sine[16] = {
	        0, 38, 71, 92, 100, 92, 71, 38, 0, -38, -71, -92, -100, -92, -71, -38};
	fw89_surface_fill(w, 0, 0, w->w, w->h, fw89_rgb565(FW89_C_SURFACE));
	uint16_t c = fw89_rgb565(FW89_C_ACCENT);
	int mid = w->h / 2, amp = w->h / 2 - 2, px = 0, py = mid;
	for (int x = 0; x < w->w; x++) {
		int phase = x * 32 / w->w;
		int y = mid - sine[phase % 16] * amp / 100;
		if (x)
			fw89_surface_line(w, px, py, x, y, c);
		px = x;
		py = y;
	}
}

/* --- Main screen ---------------------------------------------------------------------------- */

static void main_build(fw89_screen *s) {
	struct hello *h = fw89_app_data(fw89_screen_app(s));
	struct fw89_status st;
	char buf[64];
	fw89_status_get(&st);
	fw89_title(s, fw89_tr("hello.title"));

	fw89_el root = fw89_panel(s, FW89_GAP_S);
	fw89_el row = fw89_el_box(s, root, FW89_EL_ROW, FW89_GAP_XS);
	fw89_el_icon(s, row, 0, FW89_ICON_DEVICE_MOBILE | FW89_ICON_FILL, FW89_ICONSIZE_INLINE,
	        FW89_C_ACCENT);
	unsigned v = fw89_api_version();
	snprintf(buf, sizeof(buf), "%s %u.%u", fw89_tr("hello.sdk"), v >> 8, v & 0xFF);
	fw89_el_text(s, row, 0, FW89_TEXT_BODY_STRONG, FW89_C_TEXT, buf);

	fw89_el card = fw89_el_box(s, root, FW89_EL_CARD | FW89_EL_FILL, FW89_GAP_XS);
	row = fw89_el_box(s, card, FW89_EL_ROW, FW89_GAP_XS);
	h->battery_icon =
	        fw89_el_icon(s, row, 0, battery_icon(&st), FW89_ICONSIZE_INLINE, FW89_C_TEXT2);
	battery_text(&st, buf, sizeof(buf));
	h->battery = fw89_el_text(s, row, 0, FW89_TEXT_CAPTION, FW89_C_TEXT, buf);
	row = fw89_el_box(s, card, FW89_EL_ROW, FW89_GAP_XS);
	h->card_icon = fw89_el_icon(s, row, 0,
	        FW89_ICON_SIM_CARD | (st.card == FW89_CARD_MOUNTED ? FW89_ICON_FILL : 0),
	        FW89_ICONSIZE_INLINE, FW89_C_TEXT2);
	h->card = fw89_el_text(s, row, 0, FW89_TEXT_CAPTION, FW89_C_TEXT, card_text(&st));

	if (h->wave) {
		draw_wave(h->wave);
		fw89_el_image(s, root, 0, h->wave->px, h->wave->w, h->wave->h, h->wave->stride);
	}

	h->count = fw89_el_text(s, root, 0, FW89_TEXT_CAPTION, FW89_C_TEXT2,
	        fw89_trn("hello.presses", (long)h->presses, buf, sizeof(buf)));
	h->bar = fw89_el_bar(s, root, FW89_EL_FILL, 0, h->presses, PRESSES_MAX);
	fw89_softkeys(s, fw89_tr("hello.list"), FW89_ICON_TIMER, fw89_tr("ui.back"));
}

static void timer_fired(void *ctx) {
	(void)ctx;
	fw89_toast(fw89_tr("hello.timer_fired"), FW89_ICON_TIMER);
}

static const struct fw89_screen_def list_def;

static bool main_key(fw89_screen *s, const struct fw89_key *k) {
	struct hello *h = fw89_app_data(fw89_screen_app(s));
	char buf[48];
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	switch (k->role) {
		case FW89_ROLE_LEFT:
		case FW89_ROLE_RIGHT:
			if (k->role == FW89_ROLE_RIGHT && h->presses < PRESSES_MAX)
				h->presses++;
			else if (k->role == FW89_ROLE_LEFT && h->presses > 0)
				h->presses--;
			fw89_el_set_text(
			        s, h->count, fw89_trn("hello.presses", (long)h->presses, buf, sizeof(buf)));
			fw89_el_set_value(s, h->bar, h->presses);
			return true;
		case FW89_ROLE_CENTER:
			if (k->type == FW89_KEY_PRESS)
				fw89_timer_start(h->app, 1000, false, timer_fired, h);
			return true;
		case FW89_ROLE_SOFT_LEFT:
			if (k->type == FW89_KEY_PRESS)
				fw89_screen_push(h->app, &list_def, NULL);
			return true;
		default:
			return false;
	}
}

static void main_destroy(fw89_screen *s) {
	struct hello *h = fw89_app_data(fw89_screen_app(s));
	h->main = NULL;
}

static const struct fw89_screen_def main_def = {
        .id = "main", .build = main_build, .key = main_key, .destroy = main_destroy};

/* The status changed: the lines change in place. */
static void status_event(const struct fw89_event *ev, void *ctx) {
	struct hello *h = ctx;
	struct fw89_status st;
	char buf[64];
	if (!h->main)
		return;
	fw89_status_get(&st);
	if (ev->type == FW89_EV_BATTERY) {
		fw89_el_set_icon(h->main, h->battery_icon, battery_icon(&st));
		battery_text(&st, buf, sizeof(buf));
		fw89_el_set_text(h->main, h->battery, buf);
	} else {
		fw89_el_set_icon(h->main, h->card_icon,
		        FW89_ICON_SIM_CARD | (st.card == FW89_CARD_MOUNTED ? FW89_ICON_FILL : 0));
		fw89_el_set_text(h->main, h->card, card_text(&st));
	}
}

/* --- Features list -------------------------------------------------------------------------- */

static const struct {
	const char *label, *sub;
	uint16_t icon;
} features[] = {
        {"hello.panel", "hello.panel_sub", FW89_ICON_SQUARES_FOUR},
        {"hello.timer", "hello.timer_sub", FW89_ICON_TIMER},
        {"hello.events", "hello.events_sub", FW89_ICON_BATTERY_HIGH},
};

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->icon = features[i].icon;
	r->label = fw89_tr(features[i].label);
	r->sub = fw89_tr(features[i].sub);
}

static void list_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("hello.features"));
	fw89_list(s, sizeof(features) / sizeof(features[0]), FW89_ROW_DOUBLE, list_row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static const struct fw89_screen_def list_def = {.id = "features", .build = list_build};

/* --- The app -------------------------------------------------------------------------------- */

static int hello_create(fw89_app *app) {
	struct hello *h = calloc(1, sizeof(*h));
	if (!h)
		return -ENOMEM;
	h->app = app;
	int pad = fw89_ui_size(FW89_SIZE_PAD);
	h->wave = fw89_surface_new(
	        fw89_ui_size(FW89_SIZE_SCREEN_W) - 2 * pad, fw89_ui_size(FW89_SIZE_COVER_THUMB) / 2);
	h->sub = fw89_subscribe(
	        app, FW89_EV_MASK(FW89_EV_BATTERY) | FW89_EV_MASK(FW89_EV_CARD), status_event, h);
	fw89_app_set_data(app, h);
	h->main = fw89_screen_push(app, &main_def, NULL);
	return 0;
}

static void hello_destroy(fw89_app *app) {
	struct hello *h = fw89_app_data(app);
	fw89_surface_free(h->wave);
	free(h);
}

const struct fw89_app_def fw89_app_hello = {
        .id = "hello",
        .name = "hello.name",
        .status = "hello.status",
        .icon = FW89_ICON_DEVICE_MOBILE,
        .create = hello_create,
        .destroy = hello_destroy,
};
