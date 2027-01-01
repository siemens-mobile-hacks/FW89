/* SPDX-License-Identifier: MIT */
/* The built-in Store owns the parsed response and pins its digest for retries. */
#pragma once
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
int fw89_release_prepare(struct fw89_release *update, bool disk, bool card, bool *use_card);
/* Transfers ownership to the store job on success. */
int fw89_release_run(fw89_screen *s, struct fw89_release *update,
        void (*done)(fw89_screen *, int, const char *));
bool fw89_release_pending(char digest[65], char channel[8], unsigned *mode);
int fw89_release_cancel(void);

/* UI thread. Arm a retry after starting a manual update. */
void fw89_release_schedule(void);
