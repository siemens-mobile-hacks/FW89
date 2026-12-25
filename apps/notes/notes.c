/* SPDX-License-Identifier: MIT */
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
	char title[96];
};
static struct note notes[MAX_NOTES];
static unsigned count, slot; /* slot: the note of the open sheet or delete question */
static char text[NOTE_BYTES];

static int path(char out[128], unsigned id) {
	char name[20];
	snprintf(name, sizeof(name), "%u.txt", id);
	return fw89_fs_app_path("notes", name, out, 128);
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
	int fd = fw89_fs_open(file, has_text, NULL);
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
static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->kind = FW89_ROW_SINGLE;
	r->icon = FW89_ICON_FILE_TEXT;
	r->label = notes[i].title;
	r->flags = FW89_ROW_DATA;
}
static void build(fw89_screen *s) {
	bool used[MAX_NOTES] = {0};
	count = 0;
	DIR *dir = opendir(FW89_DIR_APPS);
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
		struct note *n = &notes[count++];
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
	fw89_title(s, fw89_tr("notes.name"));
	fw89_softkeys(s, fw89_tr("tools.new"), FW89_ICON_PENCIL_SIMPLE, fw89_tr("ui.back"));
	if (count)
		fw89_list(s, count, FW89_ROW_SINGLE, row, 0);
	else
		fw89_empty(s, FW89_ICON_FILE_TEXT, fw89_tr("tools.no_notes"), NULL);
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
static bool save(fw89_screen *s, const char *value, const char **why) {
	char file[128];
	unsigned id = (unsigned)(uintptr_t)fw89_screen_ctx(s);
	if (id)
		id--;
	else
		while (id < MAX_NOTES && taken(id))
			id++;
	int err = !*value || id == MAX_NOTES || path(file, id) ? -EINVAL
	                                                       : fw89_fs_replace(file, value, strlen(value));
	if (err) {
		*why = fw89_tr(err == -ENOSPC ? "files.err_phone_full" : "tools.failed");
		return false;
	}
	return true;
}
static void editor(fw89_app *app, const char *value, uintptr_t note) {
	struct fw89_editor_def ed = {
	        .title = fw89_tr("tools.note"), .text = value, .max = NOTE_BYTES - 1, .done = save};
	fw89_prose_push(app, &ed, (void *)note);
}
static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_ROLE_SOFT_LEFT && (k->role != FW89_ROLE_CENTER || count)))
		return false;
	if (count < MAX_NOTES)
		editor(fw89_screen_app(s), "", 0);
	else
		fw89_error(fw89_tr("tools.failed"));
	return true;
}
static void remove_done(fw89_screen *s, bool yes) {
	char file[128];
	if (!yes)
		return;
	if (path(file, slot) || unlink(file))
		fw89_error(fw89_tr("tools.failed"));
	fw89_screen_rebuild(s);
}
static void choose(fw89_screen *s, int which) {
	/* text may hold another note by now: the list was built or Calculator sent one. */
	if ((which == 0 || which == 1) && read_note(slot, text, sizeof(text))) {
		fw89_error(fw89_tr("tools.failed"));
		return;
	}
	if (which == 0)
		editor(fw89_screen_app(s), text, slot + 1);
	if (which == 1) {
		struct fw89_dialog d = {.title = fw89_tr("tools.delete"),
		        .text = text,
		        .left = fw89_tr("tools.delete"),
		        .right = fw89_tr("ui.cancel"),
		        .done = remove_done};
		fw89_dialog_show(s, &d);
	}
}
static void activate(fw89_screen *s, unsigned i) {
	if (i >= count)
		return;
	slot = notes[i].slot;
	if (read_note(slot, text, sizeof(text))) {
		fw89_error(fw89_tr("tools.failed"));
		return;
	}
	const char *opts[] = {fw89_tr("tools.edit"), fw89_tr("tools.delete")};
	fw89_sheet(s, notes[i].title, opts, 2, 0, choose);
}
static const struct fw89_screen_def def = {
        .id = "notes", .build = build, .key = key, .activate = activate};
static int create(fw89_app *app) {
	return fw89_screen_push(app, &def, NULL) ? 0 : -ENOMEM;
}
static void import_note(fw89_app *app, const char *value) {
	if (!value || !*value)
		return;
	unsigned id = 0;
	while (id < MAX_NOTES && taken(id))
		id++;
	if (id == MAX_NOTES || strlen(value) >= NOTE_BYTES) {
		fw89_error(fw89_tr("tools.failed"));
		return;
	}
	editor(app, value, 0);
}
const struct fw89_app_def fw89_app_notes = {.id = "notes",
        .name = "notes.name",
        .icon = FW89_ICON_PENCIL_SIMPLE,
        .create = create,
        .open = import_note};
