/* SPDX-License-Identifier: MIT */
/* Install for .jar files (install.c), and what it takes from ops.c. */
#pragma once

#include "files.h"
#include "jarinst.h"

/* Whether Install is offered for e of d: a .jar, or a .jad with its .jar, that isn't in one of the
   Java folders. NULL: for all that is marked. */
bool files_can_install(const struct files_folder *d, const struct files_entry *e);
/* Asks and installs list's .jar and .jad files. */
void files_install(fw89_screen *s, struct fop_list *list);

/* Another job behind the progress dialog. */
struct files_job {
	fop_work run;
	void (*release)(void *ctx); /* on any thread, once run has returned or never started */
	/* On the UI thread; not when the app was closed. */
	void (*ended)(fw89_screen *s, struct fop_list *list, const struct fop_progress *p);
	uint16_t icon;
	const char *title, *cant; /* string keys: the dialog's, and of an error's */
};
void files_run(fw89_screen *s, struct fop_list *list, const struct files_job *job, void *ctx);
/* The image has the app whose id is file's name up to its dot. */
bool files_own_app(const char *file);
void files_space_dialog(fw89_screen *s, uint64_t need, uint64_t avail);
