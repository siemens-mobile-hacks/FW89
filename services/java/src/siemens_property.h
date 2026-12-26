/* SPDX-License-Identifier: MIT */
/*
 * System.getProperty for "com.siemens.…" as the stock phones answer it (doc/hw/stock-java.md fact 17):
 * in any case, and with or without "mp." after the prefix. What FW89 doesn't tell a MIDlet is null: the
 * network's codes, the own number and the SIM menu's title.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>

struct siemens_phone {
	const char *imei, *version;
	const char *language; /* "en" */
	bool h24;
};

static inline const char *siemens_property(const char *name, const struct siemens_phone *p) {
	/* The stock's folders, relative to the root: its FFS is FW89's /data. */
	static const char *const values[][2] = {
		{"systemfolder.pictures", "0:/Pictures/"},
		{"systemfolder.pictures.frames", "0:/Pictures/Frames/"},
		{"systemfolder.pictures.icons", "0:/Pictures/Icons/"},
		{"systemfolder.camera", "0:/Pictures/"},
		{"systemfolder.ringingtone", "0:/Sounds/"},
		{"systemfolder.voicememo", "0:/Recordings/"},
		{"systemfolder.mp3", "0:/music/"},
		{"systemfolder.videos", "0:/Videos/"},
		{"systemfolder.misc", "0:/Misc/"},
		{"systemfolder.java", "0:/Java/"},
		{"systemfolder.java.games", "0:/Games/"},
		{"systemfolder.java.applications", "0:/Java/"},
		/* FW89 writes a date in one way, "26.12.2026". */
		{"dateformat.long", "dd.MM.yyyy"},
		{"dateformat.short", "dd.MM.yy"},
		{"DateFormat", "EU"},
		{"isoyearoffset", "0"},
	};
	if (strncasecmp(name, "com.siemens.", 12) != 0)
		return NULL;
	name += 12;
	if (strncasecmp(name, "mp.", 3) == 0)
		name += 3;
	if (strcasecmp(name, "IMEI") == 0)
		return p->imei;
	if (strcasecmp(name, "OSVersion") == 0)
		return p->version;
	if (strcasecmp(name, "language") == 0)
		return p->language;
	if (strcasecmp(name, "timeformat.short") == 0)
		return p->h24 ? "HH:mm" : "hh:mma";
	if (strcasecmp(name, "timeformat.long") == 0)
		return p->h24 ? "HH:mm:ss" : "hh:mm:ssa";
	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		if (strcasecmp(name, values[i][0]) == 0)
			return values[i][1];
	}
	return NULL;
}
