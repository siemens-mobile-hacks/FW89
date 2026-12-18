/* SPDX-License-Identifier: MIT */
/*
 * Modules loaded into RAM (D111, sdk/src/program.c): read, linked against the firmware's exports
 * (lib/elfload), code made read-only. For the console programs of program.c and the UI apps of
 * ui/appmgr (fw89_app_start_file).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

struct module;

/* Loads the module at PATH, which must be of KIND (FW89_MODULE_*). NULL with a line for the user
 * in WHY and the errno in *ERR. */
struct module *module_load(const char *path, int kind, char *why, size_t len, int *err);

/* Frees it: its code becomes writable again first. Nothing of it may run any more. */
void module_unload(struct module *m);

/* Its entry point's address (main, or the UI app's struct fw89_app_def). */
uintptr_t module_entry(const struct module *m);

/* Its manifest name. */
const char *module_name(const struct module *m);

/* Its code: [start, end). */
void module_code(const struct module *m, uintptr_t *start, uintptr_t *end);
