/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/app.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Settings chooses an eligible installed module, or "" for the built-in home. */
int fw89_launcher_select(const char *name);
const char *fw89_launcher_selected(void);

/* Finds a built-in app by ID. Returns its borrowed definition or NULL. Installed launcher entries
 * come from the filtered list. */
const struct fw89_app_definition *fw89_app_find(const char *app_id);

/* Borrows a running app’s immutable definition until its module unloads. */
const struct fw89_app_definition *fw89_app_get_definition(fw89_app *app);

const struct fw89_app_definition *fw89_app_at(unsigned index);

/* The apps of this build, in menu order: count, then each def (NULL past the end). */
unsigned fw89_app_count(void);

/* A size as the UI shows it, in the interface language: "612 B", "88 KB", "7.3 MB", "3.8 GB". */
void fw89_format_size(char *buf, size_t len, uint64_t bytes);

/* Unpacks raw deflate data (RFC 1951, as zlib's wbits -15 writes it) into out. Returns the bytes
   unpacked; -EINVAL if the data isn't deflate or unpacks to more than out_len bytes, -ENOMEM. */
long fw89_inflate(void *out, size_t out_len, const void *in, size_t in_len);

/* The translated string of a key in assets/strings/<lang>.toml; the key itself if missing. */
const char *fw89_tr(const char *key);

/* The plural form for n, with "{n}" replaced by n, into buf. Returns buf. */
const char *fw89_trn(const char *key, long n, char *buf, size_t len);

#ifdef __cplusplus
}
#endif
