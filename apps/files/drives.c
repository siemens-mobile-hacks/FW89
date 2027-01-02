/* SPDX-License-Identifier: MIT */
/* The drives screen (doc/ui/README.md, "files"). */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <stdio.h>
#include <string.h>

#include <fw89/system/store.h>
#include <fw89/system/usb.h>

#include "files.h"

/* The drives as the list shows them, from its last build. */
static int shown[DRIVE_COUNT];
static unsigned nshown;

static bool narrow(void) {
	return fw89_theme_size(FW89_SIZE_SCREEN_W) < 200;
}

/* What the installed packages take of the apps area, which only the store writes. False without an
   area (packages in memory, in a RAM boot) and while an install runs. */
static bool apps_used(char *sub, size_t len, int16_t *usage) {
	char used[32], size[32], part[64];
	uint32_t avail, total;
	fw89_store_space(&avail, &total);
	if (!total || avail > total)
		return false;
	fw89_format_size(used, sizeof(used), total - avail);
	fw89_format_size(size, sizeof(size), total);
	/* "6.2 of 20.0 MB": one unit is enough. */
	char *unit = strrchr(used, ' ');
	const char *same = strrchr(size, ' ');
	if (unit && same && !strcmp(unit, same))
		*unit = 0;
	files_subst(
	        part, sizeof(part), narrow() ? "files.used_of_short" : "files.used_of", "used", used);
	const char *at = strstr(part, "{total}");
	if (at)
		snprintf(sub, len, "%.*s%s%s", (int)(at - part), part, size, at + strlen("{total}"));
	else
		snprintf(sub, len, "%s", part);
	*usage = (int16_t)((uint64_t)(total - avail) * 1000 / total);
	return true;
}

static void drives_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char sub[64];
	uint64_t avail, total;
	struct fw89_status st;
	int drive = shown[i];
	static const char *const nums[] = {"\t0", "\t1", "\t2", "\t3", "\t4"};
	r->number = nums[drive];
	r->icon = drive == DRIVE_CARD     ? FW89_ICON_SIM_CARD
	          : drive == DRIVE_CONFIG ? FW89_ICON_GEAR_SIX
	          : drive == DRIVE_APPS   ? FW89_ICON_SQUARES_FOUR
	                                  : FW89_ICON_DEVICE_MOBILE;
	r->label = files_drive_name(drive);
	if (drive == DRIVE_APPS && apps_used(sub, sizeof(sub), &r->usage_per_mille)) {
		r->second_line = sub;
		return;
	}
	if (files_drive_readonly(drive)) {
		r->second_line = fw89_tr("files.read_only");
		return;
	}
	if (files_space(drive, &avail, &total, NULL)) {
		files_free_text(sub, sizeof(sub), avail);
		r->second_line = sub;
		r->usage_per_mille = (int16_t)((total - avail) * 1000 / total);
		return;
	}
	fw89_status_get(&st);
	if (drive == DRIVE_CARD) {
		r->second_line = fw89_tr(st.card == FW89_CARD_FAILED
		                         ? (narrow() ? "files.card_failed_short" : "files.card_failed")
		                 : fw89_usb_has_card() ? "usb.card"
		                                       : "files.not_inserted");
		r->dimmed = true;
	}
}

static void drives_build(fw89_screen *s) {
	files_front(s);
	fw89_screen_set_title(s, fw89_tr("files.name"));
	nshown = files_drives(shown);
	unsigned n = 0;
	for (unsigned i = 0; i < nshown; i++)
		if (!(files_of(s)->prefs.drives & (1u << shown[i])))
			shown[n++] = shown[i];
	nshown = n;
	fw89_screen_set_list(s, nshown, FW89_ROW_DOUBLE, drives_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void drives_activate(fw89_screen *s, unsigned row) {
	struct fw89_status st;
	if (row >= nshown)
		return;
	int drive = shown[row];
	if (files_drive_ready(drive)) {
		files_push_folder(
		        fw89_screen_app(s), drive == DRIVE_APPS ? FILES_PACKAGES : files_drive_root(drive));
		return;
	}
	if (drive != DRIVE_CARD) {
		fw89_screen_rebuild(s);
		return;
	}
	fw89_status_get(&st);
	if (st.card == FW89_CARD_FAILED)
		fw89_error_show(fw89_tr("files.card_failed"));
	else
		fw89_toast_show(fw89_tr(fw89_usb_has_card() ? "usb.card" : "files.insert_card"),
		        FW89_ICON_SIM_CARD);
}

static void exit_done(fw89_screen *s, bool yes) {
	if (yes)
		fw89_app_close(fw89_screen_app(s));
}
static bool drives_key(fw89_screen *s, const struct fw89_key *k) {
	struct files *f = files_of(s);
	int digit = fw89_key_digit(k);
	for (unsigned i = 0; k->type == FW89_KEY_PRESS && digit >= 0 && i < nshown; i++)
		if (shown[i] == digit) {
			fw89_list_set_focused_row(s, i);
			drives_activate(s, i);
			return true;
		}
	if (k->role != FW89_KEY_ROLE_SOFT_RIGHT || k->type != FW89_KEY_PRESS || !f->clip || !f->clip->n)
		return false;
	struct fw89_dialog dlg = {.icon = FW89_ICON_COPY,
	        .title = fw89_tr("files.clipboard"),
	        .text = fw89_tr("files.clip_exit"),
	        .accept_label = fw89_tr("ui.ok"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = exit_done};
	fw89_dialog_show(s, &dlg);
	return true;
}
const struct fw89_screen_definition files_drives_def = {.key = drives_key,
        .id = "drives",
        .build = drives_build,
        .row_chosen = drives_activate,
        .destroy = files_screen_gone};
