/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/fs.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fw89/fw89.h>

/* Slots have stable filenames across edits and removals. Each note is an atomic UTF-8 file. */
#define MAX_NOTES  128
#define NOTE_BYTES 1024
struct note {
	unsigned slot;
	time_t modified;
	char title[96];
};
static struct note notes[MAX_NOTES];
static unsigned count, slot; /* slot: the note of the open sheet or delete question */
static char text[NOTE_BYTES];

static int path(char out[128], unsigned id) {
	char name[20];
	snprintf(name, sizeof(name), "%u.txt", id);
	return fw89_app_get_file_path("notes", name, out, 128);
}
/* A note has no end mark. Its .tmp is all there is of it when this is asked, so what it holds is
   kept, whole or not. */
static bool has_text(const char *tmp, void *ctx) {
	(void)ctx;
	struct stat st;
	return stat(tmp, &st) || st.st_size > 0;
}
static int read_note(unsigned id, char *out, size_t cap) {
	char file[128];
	int rc = path(file, id);
	if (rc)
		return rc;
	int fd = fw89_file_open_legacy(file, has_text, NULL);
	if (fd < 0)
		return fd;
	FILE *f = fdopen(fd, "rb");
	if (!f) {
		close(fd);
		return -EIO;
	}
	size_t n = fread(out, 1, cap - 1, f);
	int err = ferror(f) || fgetc(f) != EOF ? -EIO : 0;
	fclose(f);
	out[n] = 0;
	return err;
}
static char query[64];
static int order;
static int compare(const void *a, const void *b) {
	const struct note *x = a, *y = b;
	if (order == 2 && x->modified != y->modified)
		return x->modified > y->modified ? -1 : 1;
	int c = fw89_name_compare(x->title, y->title);
	return c ? c : (int)x->slot - (int)y->slot;
}
static bool matches(void) {
	size_t len = strlen(query);
	if (!len)
		return true;
	size_t bytes = strlen(text);
	for (size_t i = 0; i + len <= bytes; i++) {
		char *p = text + i;
		if (((unsigned char)*p & 192) == 128 || ((unsigned char)p[len] & 192) == 128)
			continue;
		char end = p[len];
		p[len] = 0;
		bool found = fw89_name_equals(p, query);
		p[len] = end;
		if (found)
			return true;
	}
	return false;
}
static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->kind = FW89_ROW_SINGLE;
	r->icon = FW89_ICON_FILE_TEXT;
	r->label = notes[i].title;
	r->label_scrolls = true;
}
static void build(fw89_screen *s) {
	bool used[MAX_NOTES] = {0};
	count = 0;
	char directory[128];
	char *leaf = path(directory, 0) ? NULL : strrchr(directory, '/');
	if (leaf)
		*leaf = 0;
	DIR *dir = leaf ? opendir(directory) : NULL;
	if (dir) {
		struct dirent *entry;
		while ((entry = readdir(dir))) {
			unsigned id;
			if (sscanf(entry->d_name, "notes.%u.", &id) == 1 && id < MAX_NOTES) {
				char expected[40];
				int n = snprintf(expected, sizeof(expected), "notes.%u.txt", id);
				/* A power cut in a save can leave only the .tmp: read_note() takes it. */
				if (!strncmp(expected, entry->d_name, n) &&
				        (!entry->d_name[n] || !strcmp(entry->d_name + n, ".tmp")))
					used[id] = true;
			}
		}
		closedir(dir);
	}
	for (unsigned id = 0; id < MAX_NOTES; id++) {
		if (!used[id])
			continue;
		int err = read_note(id, text, sizeof(text));
		if (err == -ENOENT)
			continue; /* an empty .tmp */
		if (*query && (err || !matches()))
			continue;
		struct note *n = &notes[count++];
		char file[128];
		struct stat st;
		n->modified = order == 2 && !path(file, id) && !stat(file, &st) ? st.st_mtime : 0;
		n->slot = id;
		if (err)
			snprintf(n->title, sizeof(n->title), "%s", fw89_tr("tools.failed"));
		else {
			size_t len = strcspn(text, "\r\n");
			if (len >= sizeof(n->title)) {
				len = sizeof(n->title) - 1;
				while (len && ((unsigned char)text[len] & 0xc0) == 0x80)
					len--;
			}
			memcpy(n->title, text, len);
			n->title[len] = 0;
		}
	}
	if (order)
		qsort(notes, count, sizeof(*notes), compare);
	fw89_screen_set_title(s, *query ? query : fw89_tr("notes.name"));
	fw89_screen_set_softkeys(s, fw89_tr(count || *query ? "ui.options" : "tools.new"), FW89_ICON_PENCIL_SIMPLE,
	        fw89_tr("ui.back"));
	if (count)
		fw89_screen_set_list(s, count, FW89_ROW_SINGLE, row, 0);
	else
		fw89_screen_set_empty_message(
		        s, FW89_ICON_FILE_TEXT, fw89_tr(*query ? "extras.none" : "tools.no_notes"), NULL);
}
static bool taken(unsigned id) {
	char file[128 + 4];
	struct stat st;
	if (path(file, id) || stat(file, &st) == 0 || errno != ENOENT)
		return true;
	strcat(file, ".tmp");
	return stat(file, &st) == 0 || errno != ENOENT;
}
/* The editor's context is its note's slot plus one, or NULL for a new note: several can be open
   (Calculator sends notes while one is edited), so a new one takes its slot when it is saved. */
static bool save(fw89_screen *s, const char *value, const char **why, void *context) {
	(void)context;
	char file[128];
	unsigned id = (unsigned)(uintptr_t)fw89_screen_data(s);
	if (id)
		id--;
	else
		while (id < MAX_NOTES && taken(id))
			id++;
	int err = !*value || id == MAX_NOTES || path(file, id) ? -EINVAL
	                                                       : fw89_file_replace(file, value, strlen(value));
	if (err) {
		*why = fw89_tr(err == -ENOSPC ? "files.err_phone_full" : "tools.failed");
		return false;
	}
	return true;
}
static void editor(fw89_app *app, const char *value, uintptr_t note) {
	struct fw89_editor_definition ed = {
	        .title = fw89_tr("tools.note"), .text = value, .max_characters = NOTE_BYTES - 1, .done = save};
	fw89_prose_push(app, &ed, (void *)note);
}
static bool searched(fw89_screen *s, const char *v, const char **why, void *context) {
	(void)context;
	(void)s;
	(void)why;
	if (strlen(v) >= sizeof(query)) {
		*why = fw89_tr("tools.failed");
		return false;
	}
	strcpy(query, v);
	return true;
}
static void options(fw89_screen *s, int i) {
	if (i < 0)
		return;
	if (!i)
		editor(fw89_screen_app(s), "", 0);
	else if (i == 1) {
		struct fw89_editor_definition ed = {.title = fw89_tr("extras.search"),
		        .text = query,
		        .max_characters = sizeof(query) - 1,
		        .done = searched};
		fw89_editor_push(fw89_screen_app(s), &ed, NULL);
	} else {
		if (i == 4)
			*query = 0;
		else
			order = i - 1;
		fw89_screen_rebuild(s);
	}
}
static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_KEY_ROLE_SOFT_LEFT && (k->role != FW89_KEY_ROLE_CENTER || count)))
		return false;
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT && (count || *query)) {
		const char *items[] = {fw89_tr("tools.new"), fw89_tr("extras.search"),
		        fw89_tr("extras.title"), fw89_tr("extras.date"), fw89_tr("extras.clear")};
		fw89_sheet(s, fw89_tr("ui.options"), items, *query ? 5 : 4, 0, options);
	} else if (count < MAX_NOTES)
		editor(fw89_screen_app(s), "", 0);
	else
		fw89_error_show(fw89_tr("tools.failed"));
	return true;
}
static void unpin(unsigned id) {
	char name[128];
	if (fw89_app_get_file_path("notes", "pin", name, sizeof(name)))
		return;
	int fd = fw89_file_open_read(name);
	if (fd < 0)
		return;
	unsigned char value;
	bool same = read(fd, &value, 1) == 1 && value == id;
	close(fd);
	if (same)
		unlink(name);
}
static void remove_done(fw89_screen *s, bool yes) {
	char file[128];
	if (!yes)
		return;
	if (path(file, slot) || unlink(file))
		fw89_error_show(fw89_tr("tools.failed"));
	else
		unpin(slot);
	fw89_screen_rebuild(s);
}
static void choose(fw89_screen *s, int which) {
	/* text may hold another note by now: the list was built or Calculator sent one. */
	if ((which == 0 || which == 1) && read_note(slot, text, sizeof(text))) {
		fw89_error_show(fw89_tr("tools.failed"));
		return;
	}
	if (which == 2) {
		char name[128];
		unsigned char value = slot;
		if (fw89_app_get_file_path("notes", "pin", name, sizeof(name)) ||
		        fw89_file_replace(name, &value, 1))
			fw89_error_show(fw89_tr("tools.failed"));
		else
			fw89_toast_show(fw89_tr("extras.pinned"), FW89_ICON_CHECK);
	}
	if (which == 0)
		editor(fw89_screen_app(s), text, slot + 1);
	if (which == 1) {
		struct fw89_dialog d = {.title = fw89_tr("tools.delete"),
		        .text = text,
		        .accept_label = fw89_tr("tools.delete"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = remove_done};
		fw89_dialog_show(s, &d);
	}
}
static void activate(fw89_screen *s, unsigned i) {
	if (i >= count)
		return;
	slot = notes[i].slot;
	if (read_note(slot, text, sizeof(text))) {
		fw89_error_show(fw89_tr("tools.failed"));
		return;
	}
	const char *opts[] = {fw89_tr("tools.edit"), fw89_tr("tools.delete"), fw89_tr("extras.pin")};
	fw89_sheet(s, notes[i].title, opts, 3, 0, choose);
}
static const struct fw89_screen_definition def = {
        .id = "notes", .build = build, .key = key, .row_chosen = activate};
static int create(fw89_app *app) {
	*query = 0;
	return fw89_screen_push(app, &def, NULL) ? 0 : -ENOMEM;
}
static void import_note(fw89_app *app, const char *value) {
	if (!value || !*value)
		return;
	unsigned id = 0;
	while (id < MAX_NOTES && taken(id))
		id++;
	if (id == MAX_NOTES || strlen(value) >= NOTE_BYTES) {
		fw89_error_show(fw89_tr("tools.failed"));
		return;
	}
	editor(app, value, 0);
}
const struct fw89_app_definition fw89_app_notes = {.id = "notes",
        .name = "notes.name",
        .icon = FW89_ICON_PENCIL_SIMPLE,
        .create = create,
        .open = import_note};
