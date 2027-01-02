/* SPDX-License-Identifier: MIT */
/*
 * The Files app (doc/ui/README.md, "File manager"): the drives, folders, the options, the
 * destination picker, delete, rename, new folder and info. Long operations run on a thread
 * (fop.h) behind the progress dialog. It uses only the SDK and POSIX.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <string.h>

#include <fw89/fw89.h>

#include <fw89/system/card.h>
#include <fw89/system/fop.h>
#include <fw89/system/store.h>

/* The Apps drive opens here: a package is one entry, under its friendly name. /app's other folders
   (bin, lib, share) have its parts one by one and aren't in the way to it. */
#define FILES_PACKAGES "/app/packages"

enum files_drive {
	DRIVE_NONE = -1,
	DRIVE_PHONE = FW89_DRIVE_PHONE,
	DRIVE_CACHE = FW89_DRIVE_CACHE,
	DRIVE_CONFIG = FW89_DRIVE_CONFIG,
	DRIVE_APPS = FW89_DRIVE_APPS, /* /app, the installed packages (D111): read-only */
	DRIVE_CARD = FW89_DRIVE_CARD,
	DRIVE_COUNT = FW89_DRIVE_COUNT
};

struct files_entry {
	char *name;
	bool dir;
	bool sized;   /* size was read: when the row shows (files_entry_size) */
	bool unknown; /* and couldn't be */
	bool marked;
	uint64_t size;
	time_t modified;
	int32_t items; /* folders: the entries in it, -1 until counted */
	bool more;     /* and others, not counted */
	uint16_t icon;
	const struct fw89_store_package *package; /* in FILES_PACKAGES: what is installed */
};

/* A folder screen's context. */
enum files_view {
	EXTENDED,
	COMPACT,
	GALLERY
};
enum files_sort {
	NAME,
	EXTENSION,
	SIZE,
	MODIFIED
};
struct files_prefs {
	uint32_t version;
	/* Preserve the on-disk offsets of the remaining preferences. */
	uint8_t active, restore, reserved, hidden, drives, full, keep_lit;
	uint8_t bindings[2][12];
	struct panel {
		char path[FOP_PATH_MAX], name[256], mask[64];
		uint8_t view, sort, reverse;
	} panels[2];
	struct favorite {
		char path[FOP_PATH_MAX], name[80];
	} favorites[12];
};
struct files_folder {
	unsigned at;
	bool sorted, gallery, reset, external;
	bool returns; /* files_tags()'s */
	uint8_t pending;
	unsigned extra;
	struct grid *grid;
	struct panel *panel;
	char path[FOP_PATH_MAX];
	struct files_entry *e;
	unsigned n;
	struct fw89_store_package *packages; /* the entries' */
	bool stale;                          /* read the folder again at the next build */
	int err;                             /* of the last read */
	int cut;                             /* why it ended before all entries were in the list */
	char focus_name[256]; /* focus this entry at the next build (a renamed or new one) */
	bool selecting;       /* Centre marks entries (select.c) */
	unsigned marked;
	fw89_screen *screen;
	struct files_edit *edit;   /* of the editor above it */
	struct tags *tags;         /* of the tag questions and editor above it (id3.c) */
	struct files_folder *next; /* the app's folders */
};

/* The destination picker's context. */
struct files_pick {
	int kind;               /* FOP_COPY or FOP_MOVE */
	struct fop_list *list;  /* what is copied or moved */
	char src[FOP_PATH_MAX]; /* its first entry, usually the only one */
	bool src_dir;
	char at[FOP_PATH_MAX]; /* the folder shown; "" for the drives */
	char **dirs;           /* its sub-folders */
	unsigned ndirs;
	fw89_screen *from; /* the folder screen it was opened from */
	/* Once "Copy here" has looked: */
	char dst[FOP_PATH_MAX];
	struct fop_scan scan;
	struct fop_there there;
};

/* A running operation. */
typedef void (*files_scanned)(fw89_screen *, const char *, const struct fop_scan *);

struct files_op {
	files_scanned scanned;
	const char *cant; /* and the title of its error */
	fop *op;
	int kind;
	fw89_screen *screen; /* showing the progress dialog */
	fw89_screen *from;   /* the folder screen to show the result on */
	struct fop_list *list;
	char src[FOP_PATH_MAX], dst[FOP_PATH_MAX]; /* src: the first of them */
	int poll;
	bool cancelled;
	enum fop_onto onto;
	uint32_t both, folders;       /* files and folders whose place is taken, not asked about yet */
	bool asked;                   /* the sheet about the one that waits is open */
	uint8_t answers[4], nanswers; /* its rows: enum fop_both, then the same for all */
	const struct files_job *job;  /* another one (install.h), instead of kind */
};

/* What the editor of a name works on. Several can be open, each above its own folder screen, and
   that folder can be renamed or deleted meanwhile. For a favorite, DIR is its path. */
struct files_edit {
	char dir[FOP_PATH_MAX];
	char old[256]; /* the name renamed; "" for a new one */
	bool file;     /* a favorite: its path is edited, not its name */
	struct fop_list *list; /* what goes into a new archive */
	int level;             /* and its compression */
};

struct files {
	fw89_app *app;
	struct files_prefs prefs;
	fw89_screen *carrier; /* the picker that only carries a paste */
	char *location[2][DRIVE_COUNT];
	unsigned remove_faves;
	unsigned available;
	uint32_t prefs_stamp;
	unsigned set, clear, bit_count;
	unsigned attributes; /* of the entry, when it is the only one */
	bool recursive, has_dirs;
	char *archive_arg;
	struct files_folder *other;
	char previous[2][256];
	char mask[64];
	struct fop_list *clip, *pending_list;
	unsigned clip_index, clip_page;
	int transfer_kind;
	int sub;
	uint8_t card; /* enum fw89_card_state, as last seen */
	struct files_folder *folders;
	fw89_screen *front;
	bool away; /* another app is in front */
	struct fop_scan delete_scan;
	struct fop_there there; /* of the last scan with a destination */
	bool confirmed_dir;
	struct files_op op; /* op.op is NULL when nothing runs */
	int rescan;
	int store_wait; /* the packages are read again after a store job */
	unsigned rescan_tries;
	const char *edit_cant; /* an editor's failure, for the dialog once the editor is gone */
	int edit_err, edit_drive;
	char dialog_path[FOP_PATH_MAX]; /* target of the install, uninstall or delete question */
	struct fop_list *dialog_list;   /* of the question about marked entries */
	struct jarinst *jars;           /* what is installed, or asked about (install.c) */
	bool jars_run;                  /* and runs then: Java can't run it where it is */
};

/* A refresh can replace the focused row behind a destructive confirmation. */
static inline struct files_entry *files_confirmed_target(
        const struct files *f, const struct files_folder *d, unsigned focus) {
	if (focus >= d->n)
		return NULL;
	struct files_entry *e = &d->e[focus];
	size_t n = strlen(d->path);
	if (e->dir != f->confirmed_dir || strncmp(f->dialog_path, d->path, n) ||
	        f->dialog_path[n] != '/' || strcmp(f->dialog_path + n + 1, e->name))
		return NULL;
	return e;
}

struct files *files_of(fw89_screen *s);
void files_front(fw89_screen *s);
void files_screen_gone(fw89_screen *s);

/* Drives and paths. */
int files_drive_of(const char *path);
const char *files_drive_root(int drive);
const char *files_drive_name(int drive);
bool files_drive_ready(int drive);
/* Cache or Config mounted read-only (its root has no write permission), or /app: browse and copy
   only. */
bool files_drive_readonly(int drive);
/* An .elf, .so or .pkg89 that can be installed. */
bool files_is_package(const char *name);
/* Asks whether to install the package at path into the apps area (D111). */
void files_ask_install_package(fw89_screen *s, const char *path);
/* Opens the .pkg89 at PATH: asks whether to run it from memory or install it. */
void files_open_package(fw89_screen *s, const char *path);
/* Runs the package at PATH from memory (FW89_STORE_JOB_RUN) and opens its app. */
void files_run_package(fw89_screen *s, const char *path);
/* Asks whether to install the firmware update at path. */
void files_ask_update(fw89_screen *s, const char *path);
/* Chooses the option with string KEY on the focused entry, as the sheet would. */
int files_option(fw89_screen *s, const char *key);
/* The drives the drive list shows now, in the order of enum fw89_drive: the phone and the card slot
   always, the others while they are there. */
unsigned files_drives(int out[DRIVE_COUNT]);
/* "Memory card/Music/Кино" for /card/Music/Кино. */
void files_display_path(char *buf, size_t len, const char *path);
/* The longest file name the drive takes, in fw89_file_name_utf16_units(). */
size_t files_name_max(int drive);
/* Free and total bytes of a drive; false when it can't be read. */
bool files_space(int drive, uint64_t *avail, uint64_t *total, uint64_t *bsize);
/* "{size} free" */
void files_free_text(char *buf, size_t len, uint64_t bytes);
/* fw89_tr(key) with "{name}" replaced by value. */
const char *files_subst(
        char *buf, size_t len, const char *key, const char *name, const char *value);
/* The message for an error of an operation on drive (the card's if it was involved and is gone
   now: "was removed"). */
const char *files_error_text(char *buf, size_t len, int err, int drive);
/* A warning on s, or over everything while another app is in front. */
void files_warn(fw89_screen *s, const char *title, const char *text);
/* The same with title key and files_error_text(). */
void files_error(fw89_screen *s, const char *title_key, int err, int drive);

/* The type of a file by its name. */
bool files_is_jar(const char *name);
/* An FW89 program or app (D111), ".elf", and a library, ".so", by the name. */
bool files_is_program(const char *name);
bool files_is_library(const char *name);
/* Opens the file at P as its type wants: a player, a viewer, Java, a program (S: a Files screen).
 */
void files_open_file(fw89_screen *s, const char *p);
/* Whether Java runs the jar at path where it is (fw89_java_start_program's limits). */
bool files_jar_runs_here(const char *path);
/* Asks to install the jar at path, and the .jad beside it, on the phone (install.c), then runs it
   there. */
void files_ask_install(fw89_screen *s, const char *path);
uint16_t files_icon(const char *name, bool dir);

/* Folders (folder.c). */
extern const struct fw89_screen_definition files_drives_def, files_folder_def;
void files_push_folder(fw89_app *app, const char *path);
/* A file's size, read the first time it is asked for; "" when it can't be read. */
const char *files_entry_size(
        const struct files_folder *d, struct files_entry *e, char *buf, size_t len);
/* Opens a folder's entry: a folder, or a file in its app (the viewer for unknown types). */
void files_open_entry(fw89_screen *s, unsigned row);
/* Files changed: every folder is read again at its next build; the screen in front now. */
void files_refresh(struct files *f);
/* The card went or came: screens on it close or show it. */
void files_card_changed(struct files *f);
/* mediad reads its folders again if path is in one of them: the card, /data/Music, /data/Sounds. */
void files_media_changed(struct files *f, const char *path);

/* Operations (ops.c). */
void files_options(fw89_screen *s);
/* The picker for list, which it holds. */
void files_push_picker(fw89_screen *from, int kind, struct fop_list *list);
void files_push_info(fw89_screen *from, const char *path);
bool files_busy(struct files *f);

/* Marked entries (select.c). They are entries of the folder's list: a mark costs no memory. */
void files_select(fw89_screen *s, bool all); /* starts with the focused entry, or with all */
void files_select_none(fw89_screen *s);
void files_select_end(fw89_screen *s);
void files_mark(fw89_screen *s, unsigned row); /* or unmarks it; starts it if need be */
/* "3 marked", with their size once it is known. */
const char *files_marked_title(struct files_folder *d, char *buf, size_t len);
bool files_marked_dirs(const struct files_folder *d);
/* The marked entries, the caller's to put; NULL without memory. */
struct fop_list *files_marked_list(const struct files_folder *d);
/* What an operation has done of LIST is no longer marked; without a mark left, selecting ends. */
void files_marks_done(struct files_folder *d, const struct fop_list *list);
/* After the folder was read again: marks what was marked in OLD. */
void files_marks_keep(struct files_folder *d, const struct files_entry *old, unsigned n);

void files_prefs_load(struct files *f);
void files_prefs_save(struct files *f);
void files_release(struct files_folder *d);
/* NULL after an error dialog. The folder keeps it, in place of the one before. */
struct files_edit *files_edit_new(struct files_folder *d);
void files_edit_free(struct files_edit *ed);
void files_new_file(fw89_screen *s);
bool files_shortcut(fw89_screen *s, const struct fw89_key *k);
void files_extra(fw89_screen *s, int index);
void files_menu(fw89_screen *s, const char *title, const char *const *keys, unsigned n,
        void (*done)(fw89_screen *, int));
void files_create_zip(fw89_screen *s);
unsigned files_more(fw89_screen *s, const char **items);
unsigned files_focus(fw89_screen *s);
void files_go(fw89_screen *s, unsigned i);
void files_navigate(fw89_screen *s, const char *path, const char *name);
void files_switch(fw89_screen *s);
bool files_match(const char *pattern, const char *name);
bool files_grid(fw89_screen *s);
void files_grid_focus(fw89_screen *s, unsigned pos);
void files_grid_stop(struct files_folder *d);
void files_grid_cancel(struct files_folder *d);
void files_sort(struct files_folder *d);
void files_transfer(fw89_screen *s, int kind, bool direct);
void files_clipboard(fw89_screen *s);
void files_paste(fw89_screen *s);
void files_clip_free(struct files *f);
void files_new_dir(fw89_screen *s);
void files_metadata(struct files_folder *d);

void files_pick_at(fw89_screen *s, int kind, struct fop_list *l, const char *path);
void files_clip_done(struct files *f, struct fop_list *l);

/* returns: once the questions end, the folder closes and the app that asked is in front again. */
void files_tags(fw89_screen *s, const char *path, bool returns);
/* The folder is in front again: the questions end if their editor was cancelled. */
void files_tags_front(fw89_screen *s);
/* For a song that earlier firmware was saving when the power went: its path from that of its .bak, and
   true if the .bak is in its place again (id3.c). */
char *files_tags_interrupted(const char *path);
bool files_tags_put_back(const char *song);
/* Asks for a paired device and sends the file there. */
void files_send(fw89_screen *s, const char *path);

void files_zip_clip(fw89_screen *s);
