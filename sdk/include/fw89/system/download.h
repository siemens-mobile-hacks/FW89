/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct fw89_download_buffer {
	uint8_t *data;
	struct zip_preview *preview; /* checked app members owned with the archive */
	unsigned size, capacity; /* firmware reserves space after the archive for the updater */
};

#define DOWNLOAD_PATH 160
#define STORE_PART    "/Downloads/.fw89-transfer.part"
#define STORE_UPDATE  "/Downloads/.fw89-install.upd89"
#define STORE_PACKAGE "/Downloads/.fw89-install.pkg89"
#define STORE_SHOT    "/Downloads/.fw89-preview.png"

/* A transaction keeps its partial file private until the digest matches.
   On EEXIST, path identifies the existing destination. */
void *fw89_download_begin(
        bool card, const char *name, unsigned size, const char *sha, char path[DOWNLOAD_PATH]);
/* Reserves the entire transfer before starting. No filesystem access or fallback. */
void *fw89_download_begin_ram(bool firmware, unsigned size, const char *sha);
int fw89_download_write(void *ctx, const char *data, size_t len);
void fw89_download_abort(void *ctx);
void fw89_download_free(struct fw89_download_buffer *ram);
/* On RAM success pass the buffer to the installer or call fw89_download_free.
 * Disk downloads accept NULL for ram. Failure and abort release all storage. */
int fw89_download_finish(void *ctx, struct fw89_download_buffer *ram);
