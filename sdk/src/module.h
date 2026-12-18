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

/* Fills WHY from the string KEY ({name}, {n}, {detail}). */
void module_say(char *why, size_t len, const char *key, const char *name, long n,
        const char *detail);

/* The whole file at PATH, at most MAX bytes; NULL with *ERR. */
uint8_t *module_read_file(const char *path, size_t max, size_t *len, int *err);

#ifdef __NuttX__
#include <stdbool.h>

struct elfload_symbol;
struct elfload_abi;

/* A core export as a module of that kind links to it (a console program's malloc is tracked). */
int module_resolve_core(const char *name, bool console, struct elfload_symbol *out);
/* The firmware's structure versions, for the linker. */
unsigned module_abi(struct elfload_abi *out, unsigned max);
#endif

/* An installed module opened for running (sdk/src/store.c). */
struct store_run {
	const void *handle;
	uintptr_t entry, code, code_end;
	uint32_t stack;
};

/* Opens installed module NAME of KIND (FW89_MODULE_*): its variables and hot code mapped. 0, or a
 * negative errno with a line for the user in WHY. */
int store_open(const char *name, int kind, struct store_run *run, char *why, size_t len);
void store_close(const void *handle);
