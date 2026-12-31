/* SPDX-License-Identifier: MIT */
/*
 * The SDK's screens and timers for the tests that run an app's own code without the UI: screens
 * are pushed, built and popped, drawing does nothing, and a timer runs when the test fires it.
 * Included once by the test's source.
 */
#pragma once

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>

static int failures;

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

struct fw89_app {
	void *data;
	fw89_screen *top;
};

struct fw89_screen {
	fw89_app *app;
	fw89_screen *below;
	const struct fw89_screen_def *def;
	void *ctx;
	fw89_row_fn row; /* the list it was built with */
	unsigned rows;
	bool empty; /* built as fw89_empty's text */
};

struct fw89_timer {
	void (*fn)(void *ctx);
	void *ctx;
	bool repeat;
};

static fw89_app the_app;
static struct fw89_timer *timers[8];
static void (*sheet_chosen)(fw89_screen *s, int index); /* of the last sheet */
static char sheet_title[64];
static __attribute__((unused)) char sheet_items[400]; /* each with a | after it */
static __attribute__((unused)) int title_done = -1;   /* fw89_title_progress()'s last */
static char empty_line[64];

void *fw89_app_data(fw89_app *a) {
	return a->data;
}

void fw89_app_set_data(fw89_app *a, void *data) {
	a->data = data;
}

fw89_app *fw89_screen_app(fw89_screen *s) {
	return s->app;
}

void *fw89_screen_ctx(fw89_screen *s) {
	return s->ctx;
}

void fw89_screen_rebuild(fw89_screen *s) {
	s->row = NULL;
	s->rows = 0;
	s->empty = false;
	if (s == s->app->top)
		s->def->build(s);
}

fw89_screen *fw89_screen_push(fw89_app *a, const struct fw89_screen_def *def, void *ctx) {
	fw89_screen *s = calloc(1, sizeof(*s));
	if (!s)
		abort();
	*s = (fw89_screen){.app = a, .below = a->top, .def = def, .ctx = ctx};
	a->top = s;
	fw89_screen_rebuild(s);
	return s;
}

void fw89_screen_pop(fw89_screen *s) {
	CHECK(s == s->app->top);
	s->app->top = s->below;
	if (s->def->destroy)
		s->def->destroy(s);
	free(s);
}

fw89_screen *fw89_screen_first(fw89_app *a, const struct fw89_screen_def *def, void *ctx) {
	while (a->top)
		fw89_screen_pop(a->top);
	return fw89_screen_push(a, def, ctx);
}

fw89_screen *fw89_screen_above(fw89_screen *below, const struct fw89_screen_def *def, void *ctx) {
	fw89_app *a = below->app;
	while (a->top != below)
		fw89_screen_pop(a->top);
	if (def)
		return fw89_screen_push(a, def, ctx);
	fw89_screen_rebuild(below);
	return below;
}

void fw89_list(fw89_screen *s, unsigned count, int kind, fw89_row_fn row, unsigned focus) {
	(void)kind;
	(void)focus;
	s->rows = count;
	s->row = row;
}

void fw89_empty(fw89_screen *s, uint16_t icon, const char *line, const char *hint) {
	(void)icon;
	snprintf(empty_line, sizeof(empty_line), "%s", line ? line : "");
	(void)hint;
	s->empty = true;
}

void fw89_softkeys(fw89_screen *s, const char *left, uint16_t centre, const char *right) {
	(void)s;
	(void)left;
	(void)centre;
	(void)right;
}

void fw89_sheet(fw89_screen *s, const char *title, const char *const *items, unsigned count,
        unsigned focus, void (*chosen)(fw89_screen *s, int index)) {
	sheet_chosen = chosen;
	snprintf(sheet_title, sizeof(sheet_title), "%s", title ? title : "");
	(void)s;
	(void)focus;
	sheet_items[0] = 0;
	for (size_t i = 0, at = 0; i < count && at < sizeof(sheet_items); i++)
		at += (size_t)snprintf(sheet_items + at, sizeof(sheet_items) - at, "%s|", items[i]);
}

void fw89_title_progress(fw89_screen *s, int permille) {
	(void)s;
	title_done = permille;
}

void fw89_title(fw89_screen *s, const char *title) {
	(void)s;
	(void)title;
}

void fw89_title_data(fw89_screen *s, const char *title) {
	(void)s;
	(void)title;
}

static char last_error[64];
void fw89_error(const char *text) {
	snprintf(last_error, sizeof(last_error), "%s", text);
}

static __attribute__((unused)) char last_toast[64];
void fw89_toast(const char *text, uint16_t icon) {
	snprintf(last_toast, sizeof(last_toast), "%s", text);
	(void)icon;
}

const char *fw89_tr(const char *key) {
	return key;
}

fw89_timer *fw89_timer_start(
        fw89_app *a, unsigned ms, bool repeat, void (*fn)(void *ctx), void *ctx) {
	(void)a;
	(void)ms;
	for (unsigned i = 0; i < sizeof(timers) / sizeof(timers[0]); i++)
		if (!timers[i]) {
			timers[i] = malloc(sizeof(*timers[i]));
			if (!timers[i])
				abort();
			*timers[i] = (struct fw89_timer){fn, ctx, repeat};
			return timers[i];
		}
	abort();
}

void fw89_timer_stop(fw89_timer *t) {
	for (unsigned i = 0; t && i < sizeof(timers) / sizeof(timers[0]); i++)
		if (timers[i] == t) {
			free(t);
			timers[i] = NULL;
			return;
		}
	CHECK(!t);
}

/* Every timer once; a one-shot timer is gone after its call. */
static inline void fire_timers(void) {
	for (unsigned i = 0; i < sizeof(timers) / sizeof(timers[0]); i++) {
		struct fw89_timer *t = timers[i];
		if (!t)
			continue;
		void (*fn)(void *) = t->fn;
		void *ctx = t->ctx;
		if (!t->repeat)
			fw89_timer_stop(t);
		fn(ctx);
	}
}

void fw89_screen_style(fw89_screen *s, unsigned flags) {
	(void)s;
	(void)flags;
}
