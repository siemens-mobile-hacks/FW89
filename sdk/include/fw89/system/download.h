/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define DOWNLOAD_PATH 160
#define STORE_PART    "/Downloads/.fw89-transfer.part"
#define STORE_UPDATE  "/Downloads/.fw89-install.upd89"
#define STORE_PACKAGE "/Downloads/.fw89-install.pkg89"
#define STORE_SHOT    "/Downloads/.fw89-preview.png"

/* A transaction keeps its partial file private until the digest matches.
   On EEXIST, path identifies the existing destination. */
void *fw89_download_begin(
        bool card, const char *name, unsigned size, const char *sha, char path[DOWNLOAD_PATH]);
int fw89_download_write(void *ctx, const char *data, size_t len);
void fw89_download_abort(void *ctx);
int fw89_download_finish(void *ctx);
