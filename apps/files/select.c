/* SPDX-License-Identifier: MIT */
/* The marked entries of a folder (files.h; doc/ui/README.md, "Selecting several entries"). */
#include <fw89/system/app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "files.h"

/* Sizes of rows that were not shown yet are read for the title for no longer than this. */
#define SIZES_MS 60

static struct files_folder *folder_of(fw89_screen *s) {
	return fw89_screen_data(s);
}

const char *files_marked_title(struct files_folder *d, char *buf, size_t len) {
	char size[24];
	uint64_t bytes = 0;
	uint32_t end = fw89_uptime_ms() + SIZES_MS;
	bool known = d->marked > 0;
	fw89_trn("files.marked", d->marked, buf, len);
	for (unsigned i = 0; known && i < d->n; i++) {
		struct files_entry *e = &d->e[i];
		if (!e->marked)
			continue;
		if (!e->sized && (int32_t)(end - fw89_uptime_ms()) > 0)
			files_entry_size(d, e, size, sizeof(size));
		known = !e->dir && e->sized && !e->unknown;
		bytes += e->size;
	}
	if (!known)
		return buf;
	size_t n = strlen(buf);
	fw89_format_size(size, sizeof(size), bytes);
	snprintf(buf + n, len - n, " · %s", size);
	/* On compact screens leave room for the position counter and drive numbers. */
	int width = fw89_theme_size(FW89_SIZE_SCREEN_W);
	if (width < 200 || fw89_text_part_width(FW89_TEXT_TITLE, buf, strlen(buf)) > width * 3 / 4)
		snprintf(buf, len, "%u · %s", d->marked, size);
	return buf;
}

/* The rows and the title, in place. */
static void show(fw89_screen *s) {
	char title[80];
	fw89_screen_set_title(s, files_marked_title(folder_of(s), title, sizeof(title)));
	if (folder_of(s)->gallery)
		fw89_screen_rebuild(s);
	else
		fw89_list_refresh_visible_rows(s);
}

static void begin(struct files_folder *d) {
	d->selecting = true;
	fw89_screen_rebuild(d->screen);
}

static void mark_all(struct files_folder *d, bool on) {
	for (unsigned i = 0; i < d->n; i++)
		d->e[i].marked = on;
	d->marked = on ? d->n : 0;
}

void files_mark(fw89_screen *s, unsigned row) {
	struct files_folder *d = folder_of(s);
	if (row >= d->n)
		return;
	d->e[row].marked = !d->e[row].marked;
	d->marked += d->e[row].marked ? 1u : -1u;
	if (d->selecting)
		show(s);
	else
		begin(d);
}

void files_select(fw89_screen *s, bool all) {
	struct files_folder *d = folder_of(s);
	bool on = d->selecting;
	if (!all) {
		if (!on)
			files_mark(s, files_focus(s));
		return;
	}
	mark_all(d, true);
	if (on)
		show(s);
	else
		begin(d);
}

void files_select_none(fw89_screen *s) {
	mark_all(folder_of(s), false);
	show(s);
}

void files_select_end(fw89_screen *s) {
	struct files_folder *d = folder_of(s);
	mark_all(d, false);
	d->selecting = false;
	fw89_screen_rebuild(s);
}

bool files_marked_dirs(const struct files_folder *d) {
	/* Folders come first in the list. */
	for (unsigned i = 0; i < d->n && d->e[i].dir; i++)
		if (d->e[i].marked)
			return true;
	return false;
}

struct fop_list *files_marked_list(const struct files_folder *d) {
	struct fop_list *l = fop_list_new(d->path);
	for (unsigned i = 0; l && i < d->n; i++)
		if (d->e[i].marked && fop_list_add(l, d->e[i].name, d->e[i].dir)) {
			fop_list_put(l);
			return NULL;
		}
	return l;
}

/* --- Marks and names ------------------------------------------------------------------------ */

static int by_bytes(const void *a, const void *b) {
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static bool among(const char *const *names, unsigned n, const char *name) {
	return n && bsearch(&name, names, n, sizeof(*names), by_bytes);
}

void files_marks_keep(struct files_folder *d, const struct files_entry *old, unsigned n) {
	const char **names = d->marked ? malloc(d->marked * sizeof(*names)) : NULL;
	d->marked = 0;
	/* A folder that took a file's name isn't what was marked, nor the other way round. */
	for (int dir = 0; names && dir < 2; dir++) {
		unsigned k = 0;
		for (unsigned i = 0; i < n; i++)
			if (old[i].marked && old[i].dir == dir)
				names[k++] = old[i].name;
		qsort(names, k, sizeof(*names), by_bytes);
		for (unsigned i = 0; i < d->n; i++)
			if (d->e[i].dir == dir && among(names, k, d->e[i].name)) {
				d->e[i].marked = true;
				d->marked++;
			}
	}
	free(names);
	if (!d->marked)
		d->selecting = false;
}

void files_marks_done(struct files_folder *d, const struct fop_list *list) {
	if (!d->marked)
		return;
	const char **names = malloc(list->n * sizeof(*names));
	unsigned k = 0;
	for (unsigned i = 0; names && i < list->n; i++)
		if (!list->items[i].err)
			names[k++] = fop_list_name(list, i);
	if (names)
		qsort(names, k, sizeof(*names), by_bytes);
	for (unsigned i = 0; i < d->n; i++)
		if (d->e[i].marked && among(names, k, d->e[i].name)) {
			d->e[i].marked = false;
			d->marked--;
		}
	free(names);
	if (!d->marked)
		d->selecting = false;
}
