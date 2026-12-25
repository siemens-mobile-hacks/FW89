/* SPDX-License-Identifier: MIT */
#include <fw89/alarm.h>
#include <fw89/timer.h>
#include <fw89/ui.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static fw89_screen *view;
static fw89_timer *refresh;
static fw89_el clock_text, state_text;
static char duration[12];
static bool shown_running;
struct countdown {
	unsigned duration, remaining;
	bool running, finished;
};
static struct countdown timer = {.duration = 300, .remaining = 300};
static fw89_timer *alarm_timer;
static uint32_t deadline;

static struct countdown current(void) {
	if (timer.running) {
		int32_t left = (int32_t)(deadline - fw89_ms());
		timer.remaining = left > 0 ? ((unsigned)left + 999) / 1000 : 0;
	}
	return timer;
}

static void pause_refresh(fw89_app *app);
static void resume_refresh(fw89_app *app);

static void expired(void *ctx) {
	(void)ctx;
	alarm_timer = NULL;
	timer.running = false;
	pause_refresh(fw89_screen_app(view));
	fw89_app_keep_running(fw89_screen_app(view), false);
	timer.finished = true;
	timer.remaining = 0;
	fw89_screen_rebuild(view);
	if (fw89_alarm_ring(fw89_tr("countdown.name")) != 0)
		fw89_toast(fw89_tr("utility.timer_finished"), FW89_ICON_TIMER);
}

static void stop(void) {
	current();
	fw89_timer_stop(alarm_timer);
	alarm_timer = NULL;
	timer.running = false;
	pause_refresh(fw89_screen_app(view));
	fw89_app_keep_running(fw89_screen_app(view), false);
}

static int set_duration(unsigned seconds) {
	if (!seconds || seconds >= 86400)
		return -EINVAL;
	stop();
	timer = (struct countdown){.duration = seconds, .remaining = seconds};
	return 0;
}

static void start(fw89_app *app) {
	if (!timer.remaining)
		timer.remaining = timer.duration;
	deadline = fw89_ms() + timer.remaining * 1000;
	alarm_timer = fw89_timer_start(app, timer.remaining * 1000, false, expired, NULL);
	if (!alarm_timer) {
		fw89_error(fw89_tr("tools.failed"));
		return;
	}
	timer.running = true;
	timer.finished = false;
	fw89_app_keep_running(app, true);
	resume_refresh(app);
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

static void update(void *ctx) {
	(void)ctx;

	struct countdown value = current();
	char text[12];
	format(value.remaining, text, sizeof(text));
	fw89_el_set_text(view, clock_text, text);
	fw89_el_set_text(view, state_text, status(value));
	if (shown_running != value.running) {
		shown_running = value.running;
		fw89_softkeys(view, fw89_tr("ui.options"), value.running ? FW89_ICON_PAUSE : FW89_ICON_PLAY,
		        fw89_tr("ui.back"));
	}
}

static void pause_refresh(fw89_app *app) {
	(void)app;
	fw89_timer_stop(refresh);
	refresh = NULL;
}

static void resume_refresh(fw89_app *app) {
	if (timer.running && !refresh)
		refresh = fw89_timer_start(app, 1000, true, update, NULL);
}

static void build(fw89_screen *s) {
	struct countdown value = current();
	char text[12];
	format(value.remaining, text, sizeof(text));
	shown_running = value.running;
	fw89_title(s, fw89_tr("countdown.name"));
	fw89_el root = fw89_panel(s, FW89_GAP_M);
	fw89_el card = fw89_el_box(s, root, FW89_EL_CARD | FW89_EL_CENTER | FW89_EL_FILL, FW89_GAP_S);
	clock_text = fw89_el_text(s, card, FW89_EL_CENTER, FW89_TEXT_CLOCK, FW89_C_ACCENT, text);
	state_text = fw89_el_text(s, card, FW89_EL_CENTER, FW89_TEXT_BODY, FW89_C_TEXT2, status(value));
	format(value.duration, duration, sizeof(duration));
	fw89_softkeys(s, fw89_tr("ui.options"), value.running ? FW89_ICON_PAUSE : FW89_ICON_PLAY,
	        fw89_tr("ui.back"));
}

static bool save(fw89_screen *s, const char *text, const char **why) {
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
		struct fw89_editor_def ed = {.title = fw89_tr("utility.timer_format"),
		        .text = duration,
		        .digits = true,
		        .max = 8,
		        .done = save};
		fw89_editor_push(fw89_screen_app(s), &ed, NULL);
	} else if (choice == 1) {
		set_duration(timer.duration);
		fw89_screen_rebuild(s);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_ROLE_CENTER) {
		if (current().running)
			stop();
		else
			start(fw89_screen_app(s));
		fw89_screen_rebuild(s);
		return true;
	}
	if (k->role == FW89_ROLE_SOFT_LEFT) {
		const char *options[] = {fw89_tr("utility.timer_duration"), fw89_tr("utility.reset")};
		fw89_sheet(s, fw89_tr("ui.options"), options, 2, 0, change);
		return true;
	}
	return false;
}

static const struct fw89_screen_def screen = {.id = "countdown", .build = build, .key = key};

static int create(fw89_app *app) {
	timer = (struct countdown){.duration = 300, .remaining = 300};
	alarm_timer = refresh = NULL;
	view = fw89_screen_push(app, &screen, NULL);
	if (!view) {
		return -ENOMEM;
	}
	resume_refresh(app);
	return 0;
}

const struct fw89_app_def fw89_app_countdown = {.id = "countdown",
        .name = "countdown.name",
        .icon = FW89_ICON_HOURGLASS,
        .create = create,
        .pause = pause_refresh,
        .resume = resume_refresh};
