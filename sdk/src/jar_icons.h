/* SPDX-License-Identifier: MIT */
/* Between the list of Java programs (jars.c) and their kept icons (jar_icons.c); not for apps. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* What an icon's record says of the drive: 0 for the phone's, else the card's. */
#define JAR_ICONS_CARD(id) ((id) ? (id) : 1u)

/* Reads the file's table, unless it is in memory. */
void jar_icons_load(void);
/* These n programs are all there are on that drive: the icons of others on it go. */
void jar_icons_prune(uint32_t card, const char *(*path)(const void *ctx, unsigned i),
        const void *ctx, unsigned n);
/* The file's folder instead of FW89_VAR_CACHE, and nothing in memory (jars_roots()). */
void jar_icons_dir(const char *dir);

/* jars.c: the drive of path, as a record has it. */
uint32_t jars_drive(const char *path);
/* A detached thread at the list's priority, below everything that anyone waits for. */
bool jars_thread(void *(*run)(void *));
