/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/alarm.h>
#include <fw89/alarm.h>
#include <fw89/timer.h>
#include <fw89/ui.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static fw89_screen *view;
static int refresh;
static fw89_element clock_text, state_text;
static char duration[12];
static bool shown_running;
struct countdown {
	unsigned duration, remaining;
	bool running, finished;
};
static struct countdown current(void) {
	struct countdown v;
	v.remaining = fw89_countdown(0, FW89_COUNTDOWN_READ, &v.duration, &v.running);
	v.finished = !v.running && !v.remaining;
	return v;
}
static int set_duration(unsigned seconds) {
	if (!seconds || seconds >= 86400)
		return -EINVAL;
	fw89_countdown(seconds, FW89_COUNTDOWN_READ, NULL, NULL);
	return 0;
}

static void format(unsigned seconds, char *out, size_t cap) {
	snprintf(out, cap, "%02u:%02u:%02u", seconds / 3600 % 24, seconds / 60 % 60, seconds % 60);
}

static const char *status(struct countdown value) {
	return fw89_tr(value.finished                     ? "utility.timer_finished"
	               : value.running                    ? "utility.timer_running"
	               : value.remaining < value.duration ? "tools.paused"
	                                                  : "utility.timer_ready");
}

static void pause_refresh(fw89_app *app);
static void update(void *ctx) {
	(void)ctx;

	struct countdown value = current();
	if (!value.running)
		pause_refresh(NULL);
	char text[12];
	format(value.remaining, text, sizeof(text));
	fw89_element_set_text(view, clock_text, text);
	fw89_element_set_text(view, state_text, status(value));
	if (shown_running != value.running) {
		shown_running = value.running;
		fw89_screen_set_softkeys(view, fw89_tr("ui.options"), value.running ? FW89_ICON_PAUSE : FW89_ICON_PLAY,
		        fw89_tr("ui.back"));
	}
}

static void pause_refresh(fw89_app *app) {
	(void)app;
	fw89_timer_stop(refresh);
	refresh = 0;
}

static void resume_refresh(fw89_app *app) {
	if (current().running && refresh <= 0)
		refresh = fw89_timer_start_repeating(app, 1000, update, NULL);
}

static void build(fw89_screen *s) {
	struct countdown value = current();
	char text[12];
	format(value.remaining, text, sizeof(text));
	shown_running = value.running;
	fw89_screen_set_title(s, fw89_tr("countdown.name"));
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_M);
	fw89_element card = fw89_panel_add_box(s, root, FW89_ELEMENT_CARD | FW89_ELEMENT_ALIGN_CENTER | FW89_ELEMENT_FILL, FW89_GAP_S);
	clock_text = fw89_panel_add_text(s, card, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CLOCK, FW89_COLOR_ACCENT, text);
	state_text = fw89_panel_add_text(s, card, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_BODY, FW89_COLOR_TEXT_SECONDARY, status(value));
	format(value.duration, duration, sizeof(duration));
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), value.running ? FW89_ICON_PAUSE : FW89_ICON_PLAY,
	        fw89_tr("ui.back"));
}

static bool save(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	(void)s;
	unsigned h = 0, m = 0, sec = 0;
	bool valid = strspn(text, "0123456789:") == strlen(text);
	if (valid) {
		int n = 0;
		valid = (sscanf(text, "%2u:%2u:%2u%n", &h, &m, &sec, &n) == 3 && !text[n]) ||
		        (strlen(text) == 6 && sscanf(text, "%2u%2u%2u", &h, &m, &sec) == 3);
	}
	if (!valid || h > 23 || m > 59 || sec > 59 || set_duration(h * 3600 + m * 60 + sec)) {
		*why = fw89_tr("utility.timer_invalid");
		return false;
	}
	return true;
}

static void change(fw89_screen *s, int choice) {
	if (!choice) {
		struct fw89_editor_definition ed = {.title = fw89_tr("utility.timer_format"),
		        .text = duration,
		        .start_with_digits = true,
		        .max_characters = 8,
		        .done = save};
		fw89_editor_push(fw89_screen_app(s), &ed, NULL);
	} else if (choice == 1) {
		set_duration(current().duration);
		fw89_screen_rebuild(s);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_KEY_ROLE_CENTER) {
		if (current().running)
			fw89_countdown(0, FW89_COUNTDOWN_PAUSE, NULL, NULL);
		else
			fw89_countdown(0, FW89_COUNTDOWN_START, NULL, NULL);
		pause_refresh(NULL);
		resume_refresh(fw89_screen_app(s));
		fw89_screen_rebuild(s);
		return true;
	}
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		const char *options[] = {fw89_tr("utility.timer_duration"), fw89_tr("utility.reset")};
		fw89_sheet(s, fw89_tr("ui.options"), options, 2, 0, change);
		return true;
	}
	return false;
}

static const struct fw89_screen_definition screen = {.id = "countdown", .build = build, .key = key};

static int create(fw89_app *app) {
	refresh = 0;
	view = fw89_screen_push(app, &screen, NULL);
	if (!view) {
		return -ENOMEM;
	}
	resume_refresh(app);
	return 0;
}

const struct fw89_app_definition fw89_app_countdown = {.id = "countdown",
        .name = "countdown.name",
        .icon = FW89_ICON_HOURGLASS,
        .create = create,
        .pause = pause_refresh,
        .resume = resume_refresh};
