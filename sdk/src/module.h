/* SPDX-License-Identifier: MIT */
/*
 * Modules loaded into RAM (D111, sdk/src/program.c): read, linked against the firmware's exports
 * (lib/elfload), code made read-only. For the console programs of program.c and the UI apps of
 * ui/appmgr (fw89_app_start_from_file).
 */
#pragma once

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct module;

/* Loads the module at PATH, which must be of KIND (FW89_MODULE_*). NULL with a line for the user
 * in WHY and the errno in *ERR. */
struct module *module_load(const char *path, int kind, char *why, size_t len, int *err);

/* Closes it. Nothing of it may run any more but threads it detached (threads.c): code in RAM is
 * freed once they have ended, and the store writes only then. */
void module_unload(struct module *m);

/* FN's fixed slot (sdk/slots.txt), what packages link to; SLOT_OF(FN) before its use. */
#ifdef FW89_SLOTS
#define SLOT_OF(fn) extern char slot_##fn __asm__("fw89_slot_" #fn);
#define SLOT(fn)    ((void *)&slot_##fn)
#else
#define SLOT_OF(fn)
#define SLOT(fn) ((void *)(fn))
#endif

/* What a module's pthread_create and pthread_exit link to. */
int module_thread_create(
        pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg);
void module_thread_exit(void *value);
/* The start address of a running module thread that started in [start, end); 0 for none. */
uintptr_t module_thread_in(uintptr_t start, uintptr_t end);

#define MODULE_ID_SIZE 64
/* Whose code is at ADDR: the running console program's name whatever library of it calls, else the
 * name of the module there, or a library's package. False for the firmware's own code. ADDR's
 * module must be running; any thread, without waiting for a store job. */
bool module_id_at(uintptr_t addr, char id[MODULE_ID_SIZE]);

/* Its entry point's address (main, or the UI app's struct fw89_app_definition). */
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

struct elfload_symbol;
struct elfload_abi;

/* A core export as a module of that kind links to it (a console program's malloc is tracked). */
/* A core export for a module: a console program's stand-ins (CONSOLE), and with FIRMWARE the
 * firmware-only names too (FW89's own packages, D131). 0 or -ENOENT. */
int module_resolve_core(const char *name, bool console, bool firmware, struct elfload_symbol *out);
/* The firmware's structure versions, for the linker. */
unsigned module_abi(struct elfload_abi *out, unsigned max);
/* Stops the console programs that run module NAME, as Ctrl-C does: how many. */
unsigned module_stop_named(const char *name);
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
/* The last store_open's times in microseconds (the start-time benchmark, D131): finding the
 * record, then mapping the data window (copying .data, zeroing .bss) and the hot window (copying
 * hot code), its libraries' included. */
struct store_open_times {
	uint32_t find_us, data_us, hot_us, total_us, data_bytes, hot_bytes;
};
void store_last_open(struct store_open_times *t);
/* The last mount's work (the relink after a new image, D131): its time, the part of it spent in
 * flash erases and programs, and what they did. */
struct store_mount_times {
	uint32_t ms, flash_ms, erases, kib, modules;
};
/* What a firmware update does at the next start: relinks every module, after making them stale
 * (here for the image's own core id too, so the next start relinks them once more). 0, -EBUSY
 * while a module is open or a job runs, or the mount's error. */
int store_relink_test(struct store_mount_times *t);
/* As store_relink_test, but leaves the relink to a FW89_STORE_JOB_RELINK as at the first start of
 * a new image: the modules to relink, or -EBUSY. */
int store_relink_prepare(void);
void store_close(const void *handle);
/* module_id_at for the modules the store opened. */
bool store_id_at(uintptr_t addr, char id[MODULE_ID_SIZE]);
