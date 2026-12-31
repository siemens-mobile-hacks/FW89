/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/app.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_STRUCT_V_SCREEN_DEFINITION 1
struct fw89_screen_definition {
	const char *id;
	void (*build)(fw89_screen *screen);
	bool (*key)(fw89_screen *screen, const struct fw89_key *key);
	void (*row_chosen)(fw89_screen *screen, unsigned row);
	void (*destroy)(fw89_screen *screen);
	const char *(*switcher_subtitle)(fw89_screen *screen);
};

typedef void (*fw89_screen_callback)(fw89_screen *screen);

/* Borrows the owning app while the screen exists. */
fw89_app *fw89_screen_app(fw89_screen *screen);

/* Borrows the pointer supplied at push until this screen’s destroy returns. */
void *fw89_screen_data(fw89_screen *screen);

/* Removes the top screen only. Its destroy callback releases its data. Never pop an active launcher
 * root. */
void fw89_screen_pop(fw89_screen *screen);

/* Closes every screen above this one. Already on top succeeds. An invalid anchor leaves the stack
 * intact. */
int fw89_screen_pop_to(fw89_screen *screen);

/* Pushes a screen. Borrows its definition and data through destroy. NULL on failure leaves the
 * stack intact and data with the caller. */
fw89_screen *fw89_screen_push(
        fw89_app *app, const struct fw89_screen_definition *definition, void *data);

/* Invalidates the current elements and rows. A covered screen builds when shown. Coalesce requests
 * made inside callbacks. */
void fw89_screen_rebuild(fw89_screen *screen);

/* Requires a live anchor and definition. Prepare the new screen before closing any above the
 * anchor. NULL on failure preserves the stack. */
fw89_screen *fw89_screen_replace_above(
        fw89_screen *below, const struct fw89_screen_definition *definition, void *data);

/* Replaces the entire stack only after allocation succeeds. NULL preserves every old screen.
 * Forbidden for an active launcher root and inside a callback of a screen being removed. */
fw89_screen *fw89_screen_replace_root(
        fw89_app *app, const struct fw89_screen_definition *definition, void *data);

#ifdef __cplusplus
}
#endif
