/* SPDX-License-Identifier: MIT */
/* The built-in Store owns the parsed response and pins its digest for retries. */
#pragma once
#include <fw89/system/fetch.h>
#include <fw89/system/url.h>
#include <fw89/ui.h>

enum fw89_update_mode {
	FW89_UPDATE_SYSTEM,
	FW89_UPDATE_CORE,
	FW89_UPDATE_APPS
};
bool fw89_release_enabled(void);
struct fw89_release;
struct fw89_offer {
	unsigned bytes, core_bytes, changes; /* changed parts of packages */
	unsigned apps;                       /* packages to install */
	char sha[65], commit[16], removed[256];
	char blocked[48]; /* the app that would stop working, set with -EPROTO from the check */
	bool resume;
};
/* Takes ownership of body, including on error. */
int fw89_release_open(struct fw89_release **out, char *body, size_t len, const struct url *endpoint,
        const char *platform, const char *channel, const char *commit);
void fw89_release_free(struct fw89_release *update);
int fw89_release_check(struct fw89_release *update, unsigned mode, struct fw89_offer *offer);
const char *fw89_release_commit(const struct fw89_release *update);
/* The immutable exports file is required only when changing the firmware. */
const char *fw89_release_exports(const struct fw89_release *update);
int fw89_release_load_exports(struct fw89_release *update, char *body, size_t len);
int fw89_release_cached(char **body, size_t *len);
/* -EDQUOT, also from the check, when the phone's disk has no room for the approval itself. */
int fw89_release_prepare(struct fw89_release *update, bool disk, bool card, bool *use_card);
/* Whether a connection makes no difference to a resumed update: its packages are all on the drive,
 * or that is the card and it's out. */
bool fw89_release_offline(const struct fw89_release *update);
/* Transfers ownership to the store job on success. DONE is still called after the progress was
 * hidden, and with the screen below once S has closed. When the app's last screen closes, packages
 * that wait for the firmware are given up. TITLE is the build's name. */
int fw89_release_run(fw89_screen *s, struct fw89_release *update, const char *title,
        void (*done)(fw89_screen *, int, const char *));
/* The transfer that made the last update job fail, without its body, or NULL. UI thread. */
const struct fetch_result *fw89_release_fault(void);
/* The build an update job works on, or NULL. UI thread. */
const char *fw89_release_running(void);
/* Its progress again, on S, which gets DONE. -ENOENT when none runs. */
int fw89_release_show(fw89_screen *s, void (*done)(fw89_screen *, int, const char *));
bool fw89_release_pending(char digest[65], char channel[8], unsigned *mode);
/* Deletes the approval and every package that was downloaded ahead. */
int fw89_release_cancel(void);

/* UI thread. The user has started an update: retry by itself a minute after an attempt that failed,
 * and wait twice as long after each further one. The Store's open() gets "continue" then, or
 * "offline" without a connection, and may be behind another screen. */
void fw89_release_schedule(void);
/* UI thread. An attempt to finish an approved update has ended, with 0 or a negative errno. */
void fw89_release_ended(int err);
