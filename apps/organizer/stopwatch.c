/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/timer.h>
#include <fw89/ui.h>
#include <errno.h>
#include <stdio.h>
#include <time.h>
#include <string.h>

enum {
	LAP_LIMIT = 40
};
static struct {
	fw89_screen *screen;
	int refresh;
	fw89_element clock;
	uint64_t started, saved, laps[LAP_LIMIT];
	unsigned count;
	bool running;
} watch;

static uint64_t now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static uint64_t elapsed(void) {
	return watch.saved + (watch.running ? now() - watch.started : 0);
}

static void format(uint64_t ms, char *out, size_t cap) {
	unsigned seconds = ms / 1000;
	snprintf(out, cap, "%02u:%02u:%02u.%02u", seconds / 3600, seconds / 60 % 60, seconds % 60,
	        (unsigned)(ms / 10 % 100));
}

static void update(void *ctx) {
	(void)ctx;
	if (!watch.running)
		return;
	char time[24];
	format(elapsed(), time, sizeof(time));
	fw89_element_set_text(watch.screen, watch.clock, time);
}

static void pause_refresh(fw89_app *app) {
	(void)app;
	fw89_timer_stop(watch.refresh);
	watch.refresh = 0;
}

static void resume_refresh(fw89_app *app) {
	if (watch.running && watch.refresh <= 0)
		watch.refresh = fw89_timer_start_repeating(app, 100, update, NULL);
}

/* Back leaves it running, or paused with what it measured, until Reset. */
static bool in_use(void) {
	return watch.running || watch.saved || watch.count;
}

static void build(fw89_screen *s) {
	char time[24], laps[48];
	format(elapsed(), time, sizeof(time));
	fw89_screen_set_title(s, fw89_tr("stopwatch.name"));
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_M);
	fw89_element card = fw89_panel_add_box(s, root, FW89_ELEMENT_CARD | FW89_ELEMENT_ALIGN_CENTER | FW89_ELEMENT_FILL, FW89_GAP_S);
	watch.clock = fw89_panel_add_text(s, card, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_HEADLINE, FW89_COLOR_ACCENT, time);
	fw89_trn("utility.laps", watch.count, laps, sizeof(laps));
	fw89_panel_add_text(s, card, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, laps);
	fw89_screen_set_softkeys(s, in_use() ? fw89_tr("ui.options") : NULL,
	        watch.running ? FW89_ICON_PAUSE : FW89_ICON_PLAY, fw89_tr("ui.back"));
}

static void lap_row(fw89_screen *s, unsigned index, struct fw89_row *r) {
	(void)s;
	static char number[12], split[24], total[24];
	unsigned i = watch.count - index - 1;
	snprintf(number, sizeof(number), "%u", i + 1);
	r->number = number;
	format(watch.laps[i] - (i ? watch.laps[i - 1] : 0), split, sizeof(split));
	format(watch.laps[i], total, sizeof(total));
	r->label = split;
	r->second_line = total;
}

static void lap_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("utility.lap_times"));
	fw89_screen_set_list(s, watch.count, FW89_ROW_DOUBLE, lap_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static const struct fw89_screen_definition laps = {.id = "laps", .build = lap_build};

enum choice {
	LAP,
	LAP_TIMES,
	RESET
};
static uint8_t offered[3]; /* enum choice */

static void option(fw89_screen *s, int index) {
	if (index < 0)
		return;
	if (offered[index] == LAP) {
		if (watch.count < LAP_LIMIT)
			watch.laps[watch.count++] = elapsed();
		else
			fw89_toast_show(fw89_tr("utility.lap_limit"), FW89_ICON_INFO);
		fw89_screen_rebuild(s);
	} else if (offered[index] == LAP_TIMES) {
		fw89_screen_push(fw89_screen_app(s), &laps, NULL);
	} else {
		watch.saved = watch.count = 0;
		watch.running = false;
		pause_refresh(fw89_screen_app(s));
		fw89_app_set_keep_running(fw89_screen_app(s), false);
		fw89_screen_rebuild(s);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_KEY_ROLE_CENTER) {
		if (watch.running)
			watch.saved = elapsed();
		else
			watch.started = now();
		watch.running = !watch.running;
		fw89_app_set_keep_running(fw89_screen_app(s), in_use());
		if (watch.running)
			resume_refresh(fw89_screen_app(s));
		else
			pause_refresh(fw89_screen_app(s));
		fw89_screen_rebuild(s);
		return true;
	}
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		const char *choices[3];
		unsigned n = 0;
		if (watch.running) {
			offered[n] = LAP;
			choices[n++] = fw89_tr("utility.lap");
		}
		if (watch.count) {
			offered[n] = LAP_TIMES;
			choices[n++] = fw89_tr("utility.lap_times");
		}
		if (in_use()) {
			offered[n] = RESET;
			choices[n++] = fw89_tr("utility.reset");
			fw89_sheet(s, fw89_tr("ui.options"), choices, n, 0, option);
		}
		return true;
	}
	return false;
}

static const struct fw89_screen_definition screen = {.id = "stopwatch", .build = build, .key = key};

static int create(fw89_app *app) {
	memset(&watch, 0, sizeof(watch));
	watch.screen = fw89_screen_push(app, &screen, NULL);
	if (!watch.screen) {
		return -ENOMEM;
	}
	resume_refresh(app);
	return 0;
}

const struct fw89_app_definition fw89_app_stopwatch = {.id = "stopwatch",
        .name = "stopwatch.name",
        .icon = FW89_ICON_TIMER,
        .create = create,
        .pause = pause_refresh,
        .resume = resume_refresh};
