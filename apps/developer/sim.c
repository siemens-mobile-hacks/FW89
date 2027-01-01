/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include "sim.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <fw89/system/sim.h>
#include <sys/stat.h>

#include "sim_text.h"

#define LOOK_MS 1000u
#define FOLDER  FW89_FOLDER_SYSTEM "/logs" /* where dmesg.log is, and where it goes while /data is away \
	                                  */
#define FOLDER2 FW89_FOLDER_CARD "/fw89var/logs"

static int timer;
static bool sheet;
static struct fw89_sim_info *shown; /* what the screen says */

/* Worth building the page again: not for every command that goes to the card. */
static bool changed(const struct fw89_sim_info *now) {
	return now->reading || shown->reading != now->reading || shown->up != now->up ||
	       shown->gsm_off != now->gsm_off || shown->down != now->down ||
	       shown->pin_open != now->pin_open || shown->starts != now->starts ||
	       shown->failures != now->failures ||
	       memcmp(shown->lists, now->lists, sizeof(now->lists)) != 0;
}

static void tick(void *ctx) {
	struct fw89_sim_info *now = malloc(sizeof(*now));

	if (now && shown && !sheet && fw89_sim_info(now) == 0 && changed(now)) {
		/* The PIN was given, or the card is back. */
		if (now->up && !now->reading && (!shown->up || (now->pin_open && !shown->pin_open)))
			fw89_sim_read(false);
		fw89_screen_rebuild(ctx);
	}
	free(now);
}

static void sim_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("developer.sim"));
	if (!shown)
		shown = malloc(sizeof(*shown));
	char *text = shown ? malloc(SIM_TEXT_SIZE) : NULL;
	int ret = text ? fw89_sim_info(shown) : -ENOMEM;
	if (ret == 0) {
		sim_text(shown, SIM_NUMBERS_WHOLE, SIM_READER_SCREEN, text, SIM_TEXT_SIZE);
		fw89_textview_dense(s, text);
	} else {
		fw89_textview(s, fw89_tr(ret == -ENODEV ? "developer.sim_unused" : "ui.no_memory"));
	}
	free(text);
	fw89_screen_set_softkeys(s, ret == 0 ? fw89_tr("ui.options") : NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
	if (timer <= 0 && ret == 0) {
		timer = fw89_timer_start_foreground(fw89_screen_app(s), LOOK_MS, tick, s);
		/* The stack reads only what it needs itself: the rest when somebody looks. */
		if (shown->up && !shown->reading && !shown->gsm_off)
			fw89_sim_read(false);
	}
}

static void sim_destroy(fw89_screen *s) {
	(void)s;
	fw89_timer_stop(timer);
	timer = 0;
	sheet = false;
	free(shown);
	shown = NULL;
}

static int write_to(const char *folder, const char *text, size_t n, char *path, size_t size) {
	const time_t now = time(NULL);
	struct stat st;
	struct tm tm;
	char stamp[24] = "0";

	if (stat(folder, &st) != 0)
		return -errno;
	if (gmtime_r(&now, &tm))
		strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
	snprintf(path, size, "%s/sim-%s.txt", folder, stamp);
	FILE *f = fopen(path, "w");
	if (!f)
		return -errno;
	bool ok = fwrite(text, 1, n, f) == n;
	ok = fclose(f) == 0 && ok;
	if (ok)
		return 0;
	remove(path);
	return -EIO;
}

static void save(bool numbers) {
	struct fw89_sim_info *i = malloc(sizeof(*i));
	char *text = malloc(SIM_TEXT_SIZE), path[64] = "", line[128];
	int ret = i && text ? fw89_sim_info(i) : -ENOMEM;

	if (ret == 0) {
		size_t n = sim_text(i, numbers ? SIM_NUMBERS_WHOLE : SIM_NUMBERS_START, SIM_READER_FILE,
		        text, SIM_TEXT_SIZE);
		ret = write_to(FOLDER, text, n, path, sizeof(path));
		if (ret < 0)
			ret = write_to(FOLDER2, text, n, path, sizeof(path));
	}
	free(text);
	free(i);
	if (ret == 0) {
		snprintf(line, sizeof(line), "%s %s", fw89_tr("developer.sim_saved"), path);
		fw89_toast_show(line, FW89_ICON_CHECK);
	} else {
		snprintf(line, sizeof(line), "%s (%d)", fw89_tr("developer.sim_save_failed"), ret);
		fw89_error_show(line);
	}
}

static void option(fw89_screen *s, int index) {
	sheet = false;
	if (index == 0) {
		int ret = fw89_sim_read(true);

		if (ret < 0)
			fw89_error_show(fw89_tr(ret == -EBUSY      ? "developer.sim_read_busy"
			                   : ret == -ENETDOWN ? "developer.sim_read_off"
			                                      : "developer.sim_read_none"));
		else
			fw89_screen_rebuild(s);
	} else if (index > 0) {
		save(index == 2);
	}
}

static bool sim_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT || timer <= 0)
		return false;
	const char *items[] = {fw89_tr("developer.sim_read"), fw89_tr("developer.sim_save"),
	        fw89_tr("developer.sim_save_numbers")};
	sheet = true;
	fw89_sheet(s, fw89_tr("ui.options"), items, 3, 0, option);
	return true;
}

const struct fw89_screen_definition sim_screen = {
        .id = "developer-sim", .build = sim_build, .key = sim_key, .destroy = sim_destroy};

void sim_print(void) {
	struct fw89_sim_info *i = malloc(sizeof(*i));
	char *text = malloc(SIM_TEXT_SIZE);
	int ret = i && text ? fw89_sim_info(i) : -ENOMEM;

	if (ret == 0) {
		sim_text(i, SIM_NUMBERS_NONE, SIM_READER_FILE, text, SIM_TEXT_SIZE);
		for (char *line = text, *end; *line; line = end) {
			end = line + strcspn(line, "\n");
			if (*end)
				*end++ = '\0';
			if (*line)
				printf("sim: %s\n", line);
		}
	} else {
		printf("sim: %d\n", ret);
	}
	fflush(stdout);
	free(text);
	free(i);
}
