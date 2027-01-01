/* SPDX-License-Identifier: MIT */
/* What apps/files/file_actions.c needs, and that itself, for the apps with its options. */
#pragma once

#include <fw89/system/bluetooth.h>
#include "sdk_stand_in_files.h"

static __attribute__((unused)) char started[256]; /* the last app started: "ID ARG" */
int fw89_app_start(const char *id, const char *arg) {
	snprintf(started, sizeof(started), "%s %s", id, arg);
	return 0;
}

static struct fw89_bluetooth_status bt = {.state = FW89_BLUETOOTH_READY};
bool fw89_bluetooth_is_supported(void) {
	return true;
}
void fw89_bluetooth_get_status(struct fw89_bluetooth_status *out) {
	*out = bt;
}
unsigned fw89_bluetooth_bonds(char *out, unsigned capacity) {
	(void)out;
	(void)capacity;
	return 1;
}

static __attribute__((unused)) void (*answer)(fw89_screen *s, bool yes); /* the last question's */
static __attribute__((unused)) char asked_about[64];
void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d) {
	(void)s;
	answer = d->answered;
	snprintf(asked_about, sizeof(asked_about), "%s", d->subject);
}

/* Row LABEL of the last sheet. */
static inline void pick(fw89_screen *s, const char *label) {
	char items[sizeof(sheet_items)];
	int i = 0;
	strcpy(items, sheet_items);
	char *item = strtok(items, "|");
	while (item && strcmp(item, label)) {
		item = strtok(NULL, "|");
		i++;
	}
	CHECK(item != NULL);
	if (item)
		sheet_chosen(s, i);
}

#include "../../../apps/files/file_actions.c"
