/* SPDX-License-Identifier: MIT */
/*
 * Firmware updates, .upd89 files (doc/updates.md), for FW89's own apps. Not part of the SDK's table
 * of exports, so no package can write the firmware. Call from the UI thread.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct fw89_update_info {
	char name[64];
	char version[32];
	char description[512];
	uint32_t size;    /* bytes written to the phone */
	bool older;       /* its SDK is older than the phone's: newer apps won't open */
	const char *note; /* what installing does, for the user */
};

/* Reads the update at PATH and checks that it is one for this phone: 0, or a negative errno with
 * the reason for the user in WHY. */
int fw89_update_read(const char *path, struct fw89_update_info *out, const char **why);
/* Whether the phone would start an update now, which is worth asking before a download: 0, or a
 * negative errno with the reason for the user in WHY, -EAGAIN for a low battery. */
int fw89_update_ready(const char **why);
/* Installs it: ends everything that runs, and the phone restarts when it is written. Returns only
 * if that can't start: a negative errno with the reason for the user in WHY; or 0 and FW89 is about
 * to end. Nothing stops it then. */
int fw89_update_install(const char *path, const char **why);

/* Verified .upd89 download with updater space reserved by fw89_download_begin_ram.
 * Only a successful install takes ownership of its data. */
struct fw89_download_buffer;
int fw89_update_read_ram(
        const struct fw89_download_buffer *ram, struct fw89_update_info *out, const char **why);
int fw89_update_install_ram(const struct fw89_download_buffer *ram, const char **why);
