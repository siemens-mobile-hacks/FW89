/* SPDX-License-Identifier: MIT */
/*
 * Every app started with too little memory (test/ui/app-memory.walk): the sources of this program
 * allocate through app_malloc() and its likes, which fail from the Nth call of an app's create on,
 * for every N up to the first create that needs no more. An app that couldn't start must close
 * without a trace and leave the app that started it in front, one that got by without the memory
 * must run and close.
 */
#include <fw89/system/app.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"

#include <fw89/fw89.h>

#include "ui/core.h"
#include "ui/port.h"

#undef malloc
#undef calloc
#undef realloc
#undef strdup
void *malloc(size_t n);
void *calloc(size_t n, size_t size);
void *realloc(void *p, size_t n);
char *strdup(const char *s);

/* The UI thread's alone: an app's own threads allocate as they like. */
static _Thread_local bool armed;
static _Thread_local unsigned calls, first_failure;

static bool fails(void) {
	return armed && ++calls >= first_failure;
}

void *app_malloc(size_t n) {
	return fails() ? NULL : malloc(n);
}

void *app_calloc(size_t n, size_t size) {
	return fails() ? NULL : calloc(n, size);
}

void *app_realloc(void *p, size_t n) {
	return fails() ? NULL : realloc(p, n);
}

char *app_strdup(const char *s) {
	return fails() ? NULL : strdup(s);
}

#define APPS(X)                                                                                    \
	X(about)                                                                                       \
	X(alarm) X(apps) X(calculator) X(calendar) X(calls) X(cellmon) X(contacts) X(converter) X(countdown) \
	        X(date_calc) X(developer) X(disk_usage) X(archives) X(pdfviewer) X(files) X(gallery) X(j2me)       \
	                X(market) X(messages) X(music) X(notes) X(pictures) X(recorder) X(settings)    \
	                        X(shortcuts) X(simmenu) X(stopwatch) X(terminal) X(usb) X(video)       \
	                                X(viewer) X(world_time)
#define DECLARE(id) extern const struct fw89_app_definition fw89_app_##id;
#define ENTRY(id)   &fw89_app_##id,
#define TABLE(id)   &defs[N_##id],
#define NUMBER(id)  N_##id,
APPS(DECLARE)
static const struct fw89_app_definition *const real[] = {APPS(ENTRY)};
enum {
	APPS(NUMBER) N_APPS
};

static struct fw89_app_definition defs[N_APPS];

static struct fw89_app *started; /* the slot the last create was for: it stays */

static int create(fw89_app *app) {
	started = app;
	size_t i = (size_t)(fw89_app_get_definition(app) - defs);
	calls = 0;
	armed = first_failure != 0;
	int ret = real[i]->create(app);
	armed = false;
	return ret;
}

static int command(fw89_app *app, int argc, char *argv[]);

static void home_build(fw89_screen *s) {
	fw89_screen_set_title(s, "home");
}

static int home_create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "home", .build = home_build};
	fw89_app_set_keep_running(app, true);
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

static const struct fw89_app_definition home = {
        .id = "app-memory", .create = home_create, .console_command = command};

const struct fw89_app_definition *const fw89_app_table[] = {APPS(TABLE) & home, NULL};
UI_APP_TABLE_FITS;

__attribute__((constructor)) static void fill(void) {
	for (int i = 0; i < N_APPS; i++) {
		defs[i] = *real[i];
		defs[i].create = create;
	}
}

static int command(fw89_app *app, int argc, char *argv[]) {
	(void)argc, (void)argv;
	int bad = 0;
	for (int i = 0; i < N_APPS; i++) {
		unsigned refused = 0;
		for (first_failure = 1; first_failure < 500; first_failure++) {
			fw89_app_start(home.id, NULL);
			int ret = fw89_app_start(defs[i].id, NULL);
			bool done = calls < first_failure;
			struct fw89_app *a = started->running ? started : NULL;
			refused += ret < 0;
			if ((ret < 0) != !a || (done && ret < 0 && ret != -EIO)) {
				printf("app-memory: FAIL %s: start %d with %u allocations, %s\n", defs[i].id, ret,
				        first_failure - 1, a ? "runs" : "not running");
				bad++;
			}
			if (ret < 0 && ui_front()->app != app) {
				printf("app-memory: FAIL %s: refused, and its caller is gone\n", defs[i].id);
				bad++;
			}
			lv_refr_now(NULL);
			if (a)
				fw89_app_close(a);
			ui_core_tick();
			lv_refr_now(NULL);
			if (done)
				break;
		}
		printf("app-memory: %s allocates %u times, refused %u starts\n", defs[i].id, calls,
		        refused);
		first_failure = 0;
	}
	return bad ? -1 : 0;
}
