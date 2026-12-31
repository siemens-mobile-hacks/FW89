/* SPDX-License-Identifier: MIT */
/* The parts of Apps: the lists (apps.c), FW89's packages (packages.c), the Java programs (java.c,
   java_options.c, uninstall.c). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/fw89.h>
#include <fw89/system/jars.h>
#include <fw89/system/store.h>

#define DETAIL_ROWS 28 /* a package's parts and needs too */

/* The rows of an information screen. */
struct detail {
	unsigned n;
	const char *label[DETAIL_ROWS];
	char value[DETAIL_ROWS][FW89_JAVA_PATH_MAX + 1];
};

void detail_add(struct detail *d, const char *label, const char *value);
void detail_list(fw89_screen *s, struct detail *d);

/* Called on s after an uninstall that worked. */
typedef void (*gone_fn)(fw89_screen *s);

/* packages.c */
void package_show(fw89_app *app, const char *name);
void package_uninstall(fw89_screen *s, const char *name, gone_fn gone);
/* A store job refuses every question about the packages: screen S is built again once it has
   ended. One screen at a time, the front one; packages_wait_end() when S goes. */
void packages_wait(fw89_screen *s);
void packages_wait_end(fw89_screen *s);
const char *package_state(int state, const char *missing, char *buf, size_t len);

/* java.c */
void java_show(fw89_app *app, const struct java_jar *jar);
/* The confirmation, then the deletion. */
void java_uninstall(fw89_screen *s, const struct java_jar *jar, gone_fn gone);
/* A deletion runs: its dialog leaves the keys to the screen. */
bool java_removing(void);
/* The app closes: a deletion goes on by itself. */
void java_stop(void);
/* apps.c: a listed jar other than this one keeps its saved data under the same name. */
bool java_shares_data(const struct java_jar *jar);

/* java_options.c */
void java_options_show(fw89_app *app, const struct java_jar *jar);

/* uninstall.c, any thread. */

/* The bytes of what FW89 keeps for the jar: record stores and options. */
uint64_t java_data_size(const char *path);
/* Deletes the jar, then its .jad, what FW89 keeps for it (unless keep_data) and the folder of its
   own when nothing else is in it. *gone: the jar is deleted; while it isn't, nothing else is. 0 or
   the first error: -ENODEV when its drive has gone. */
int java_delete(const struct java_jar *jar, bool keep_data, bool *gone);
