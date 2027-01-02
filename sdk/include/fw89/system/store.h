/* SPDX-License-Identifier: MIT */
/*
 * The apps store, for FW89's own apps (D111): Files, the terminal, Settings and the Apps menu.
 * Not part of the SDK's table of exports (tools/sdk/gen_api_table.py reads the headers directly in fw89/ only), so
 * no package can install, uninstall or write the apps area. Call from the UI thread.
 *
 * Installed programs run by path: /app/bin/<name> (fw89_program_start, fw89_app_start_from_file).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/ui.h>

#define FW89_STORE_FILES 4 /* a bundle's files; 1-3 are FW89_MODULE_* */
/* Bytes for what the store says of a package, in any language. */
#define FW89_STORE_TEXT_SIZE 400

enum fw89_store_state {
	FW89_STORE_READY,
	FW89_STORE_WAITING, /* missing: the library it waits for */
	FW89_STORE_REBUILD, /* missing: the import that is gone */
	FW89_STORE_STALE,   /* not relinked yet; missing: the free space that takes, "150 KB" */
};

struct fw89_store_item {
	const char *name, *version, *bundle, *missing;
	const char *title; /* friendly name, English (files: their package's), or NULL */
	int kind, state;
	uint16_t icon; /* an app's, from its struct fw89_app_definition, or FW89_ICON_NONE */
	bool launcher; /* UI module eligible to be home when ready */
	bool hidden;   /* not in the Apps menu (FW89_HIDDEN_IN_MENU) */
	bool system;   /* a library that the firmware itself opens (codecs, fonts, T9, icon packs) */
	uint32_t size;      /* in the apps area */
	uint32_t code_size; /* code and read-only data */
	uint32_t hot_size;  /* hot code, in RAM while open */
	uint32_t data_size; /* variables, in RAM while open */
	unsigned files;     /* FW89_STORE_FILES: how many */
	bool open;          /* running (or a library of something running) */
	bool memory;        /* run from its file, not installed: gone at a restart */
	bool flasher_only;  /* in flash the phone doesn't write: only the flasher replaces it */
};

/* Mounts the store at the UI's start. Returns how many modules a new core left to relink: the UI
 * then relinks them with fw89_store_run(FW89_STORE_JOB_RELINK), its progress shown, before any of
 * them runs. Every other call mounts the store too if need be, and relinks at once. */
int fw89_store_start(void);

/*
 * A library the image keeps open whenever the store isn't writing (D131: the CJK font,
 * ui/theme/cjk_font.c). The store opens it once it is installed and linked, resolves the count
 * names into addrs and calls changed(true); before it writes anything, changed(false), then it
 * closes it; after the write it opens it again. changed runs with the store held, on the thread
 * that writes: it must not call the store. pin stays valid. 0, or -ENOSPC past FW89_STORE_PINS.
 */
#define FW89_STORE_PINS 5 /* cjkfont, emoji, icons, t9en, t9ru */
struct fw89_store_pin {
	const char *library;
	const char *const *names;
	unsigned count;
	void **addrs;
	void (*changed)(bool open);
	/* With a single requested export, optionally accept an older name instead.
	 * Supply two address slots. Only the matching one will be non-NULL. */
	const char *fallback;
};
int fw89_store_pin(const struct fw89_store_pin *pin);
/* Whether the phone has an apps area (none in a RAM boot). */
bool fw89_store_available(void);
/* Installed packages, libraries and bundles' files, by name, and those in memory
 * (FW89_STORE_JOB_RUN), which hide installed ones of the same name. */
int fw89_store_count(void);
/* Borrowed manifest data, under the store lock. Don't re-enter the store. */
typedef void (*fw89_widget_visitor)(const char *owner, const char *record, uint16_t icon);
unsigned fw89_store_revision(void);
bool fw89_store_widgets(fw89_widget_visitor visit);
int fw89_store_item(int index, struct fw89_store_item *out);
/* The friendly name (fw89/package.h FW89_TITLE, English), into OUT: of a package or
 * module as fw89_store_uninstall names it, of an installed file under /app, or of a module's file or a
 * .pkg89 elsewhere (read from the file). 0, or -ENOENT for none: show the name then. */
int fw89_store_title(const char *what, char *out, size_t len);
/* About how much of the apps area the module or .pkg89 at PATH takes once installed, or 0: its
 * package doesn't say. */
uint32_t fw89_store_needs(const char *path);
/* Whether the .pkg89 at PATH has only libraries: nothing to run without installing it. */
bool fw89_store_is_library(const char *path);
/* The index of NAME (a program, app or library), or -ENOENT. */
int fw89_store_find(const char *name);
/* NAME is installed. Without the ordered walk of fw89_store_find, so a screen can ask for every tile.
 * True while packages are written, when nobody can tell. */
bool fw89_store_has(const char *name);
/* First ready UI module by name that declares this extension. */
bool fw89_store_handler(const char *ext, char *name, size_t len);
/* Requirement K of item INDEX: 1 with the provider and its minimum version, 0 past the last. */
int fw89_store_requires(int index, unsigned k, char *provider, size_t plen, char *min, size_t mlen);
/* The K-th library that item INDEX links to or opens while it runs: 1, or 0 past the last ("core" is
 * among them). */
int fw89_store_library(int index, unsigned k, char *name, size_t len);

/*
 * What a user sees as one thing (sdk/src/store_packages.c), of the items above: a package with its
 * programs, libraries and files. A library that another package uses too is one of its own while its
 * package has an app or a program, since it stays when that is uninstalled.
 */
#define FW89_STORE_PARTS 16
struct fw89_store_package {
	char name[32];   /* the package's, or such a library's */
	char target[40]; /* for fw89_store_uninstall and its job: "NAME.pkg89", "NAME.so" */
	char title[64];  /* the friendly name, or NAME */
	char version[16];
	char app[32];    /* the app or program that opening it runs, "" for libraries */
	char users[96];  /* the titles of the packages that use its libraries, "A, B" */
	char missing[32];
	int kind, state; /* of that app or program, else FW89_MODULE_LIBRARY or FW89_STORE_FILES; the first
	                  * state of its parts that isn't READY */
	uint16_t icon;
	uint32_t size; /* in the apps area, all its parts */
	bool system, open, memory, flasher_only; /* of any of its parts */
	uint8_t parts, part[FW89_STORE_PARTS];   /* the items' numbers; more than those aren't listed */
};
/* All of them, those with an app or a program first, then by title, in *OUT (free it; NULL to count
 * them only): how many, 0 while a job runs, or -ENOMEM. */
int fw89_store_packages(struct fw89_store_package **out);
/* The one of this name, else the one that has a module of it: 0, -ENOENT or -ENOMEM. */
int fw89_store_package(const char *name, struct fw89_store_package *out);
/* An uninstall's line WHY with TITLE for the name of TARGET in front: "Java uninstalled", not "j2me ...".
 * In OUT, which it returns. */
const char *fw89_store_titled(const char *title, const char *target, const char *why, char *out, size_t len);
/* Nothing needs it: no app or program, no other package and not the firmware. */
bool fw89_store_unused(const struct fw89_store_package *p);

/* Bytes free and in all of the apps area. */
void fw89_store_space(uint32_t *free_bytes, uint32_t *total);

/* Installs an .elf or .so (one module) or a .pkg89: a zip of modules and share/ files, one bundle
 * named after the file, or one of packages, each installed as itself. A failure among those leaves
 * the ones before it installed. 0 or a negative errno, with a line for the user in WHY either way. */
int fw89_store_install(const char *path, char *why, size_t len);
/* Uninstalls package NAME ("NAME.pkg89", or a bare NAME a package has: its modules, its libraries
 * no other package uses, its files), else module NAME ("NAME.elf", "NAME.so": with an app or a program go
 * its bundle's libraries nothing else uses). */
int fw89_store_uninstall(const char *name, char *why, size_t len);
/* What an uninstall of library NAME, or of a package NAME of libraries only, would leave without
 * it: how many modules, their packages whole, and in LIST the names of their apps and of packages
 * without one, "A, B, C". 0 for anything else. FW89_STORE_JOB_UNINSTALL_USERS uninstalls them with
 * it. UI thread. */
unsigned fw89_store_users(const char *name, char *list, size_t len);
/* The text of the question before an uninstall of NAME: those users and what is closed first.
 * Returns fw89_store_users'. */
unsigned fw89_store_uninstall_text(const char *name, char *text, size_t len);

/*
 * The two calls above keep the store, in the caller's thread, for as long as the flash takes:
 * about a second per erase block on the phone, and refuse while any installed module is open
 * ("Close X first"): a write may move any module's code. The UI runs them as a job instead, on a
 * thread of its own below the UI's and the services' priority, and shows its progress. While a
 * job runs, the other calls answer at once as if nothing were installed (count 0, -ENOENT, -EBUSY
 * for a program or /app), so that no thread waits for the flash.
 *
 * A job first closes every installed app and program that runs (D111): an app
 * as the switcher closes it, a console program as Ctrl-C stops it, then it waits up to 10 s for
 * them to be unloaded ("Couldn't close X" and nothing written if one isn't). FW89's own apps are
 * not installed and are never closed. Then what in the image still holds an installed library is
 * stopped (owner, the same day): music through the codecs package where it is (mediad keeps the
 * queue and the position), a MIDlet; one that doesn't let go in 10 s is reported as an app is.
 * If the job replaces or removes the initiating app, it fails with "Close X first".
 * Otherwise an installed caller closes with the other apps and receives no done callback.
 * A confirmation of a write says so with fw89_store_close_note; the
 * terminal names what it closed and stopped (fw89_store_job_closed).
 */
enum fw89_store_job_kind {
	FW89_STORE_JOB_INSTALL,
	FW89_STORE_JOB_UNINSTALL,
	FW89_STORE_JOB_RELINK,
	FW89_STORE_JOB_UNINSTALL_USERS, /* with fw89_store_users */
	/* Loads the .pkg89 at PATH into memory without installing it, or "PATH\nNAME" package NAME of
	 * a collection: it is then as if installed, before one that is, until the phone restarts or
	 * it is uninstalled. A library it needs that isn't there comes from the collection or from
	 * <library>.pkg89 in the file's folder. Works without an apps area (a RAM boot). It closes only
	 * what runs of that package. */
	FW89_STORE_JOB_RUN,
	FW89_STORE_JOB_UPDATE, /* fw89_release_run only */
};
/* The program or app of the last FW89_STORE_JOB_RUN that worked, and its FW89_MODULE_*; "" when it
 * had only libraries. It runs by path: /app/bin/<name>. */
const char *fw89_store_ran(int *kind);
/* The packages with an app or a program in the collection at PATH, in *OUT (free it): how many, 0
 * for a file that isn't a collection, or a negative errno. */
struct fw89_store_member {
	char name[32], title[48];
};
int fw89_store_members(const char *path, struct fw89_store_member **out);
/* Starts a job on PATH (an install) or NAME (an uninstall): 0, -EBUSY while another runs, or
 * -ENOMEM. */
int fw89_store_job_start(int kind, const char *arg);
/* 1 while the job runs (NAME: the package's, PERCENT: how far by time, STEP: what it does, for
 * the user), 0 once it ended (collect it with fw89_store_job_end), -ENOENT if there is none. */
int fw89_store_job_get(char *name, size_t nlen, unsigned *percent, const char **step);
/* Collects an ended job: its result, and the line for the user in WHY. -EBUSY while it runs. */
int fw89_store_job_end(int *ret, char *why, size_t len);
/* After fw89_store_job_end: the line naming the apps and programs the job closed and what it
 * stopped ("Closed X, Y; stopped music"), "" for none; how many. */
unsigned fw89_store_job_closed(char *line, size_t len);
/* The line for a confirmation of an install or uninstall: the installed apps and programs that run
 * now, by name, and what holds an installed library (music), which it will close or stop, or a
 * general line while none runs; how many. */
unsigned fw89_store_close_note(char *text, size_t len);
/* Runs a job with a progress dialog on S: the package's name and a bar. Then DONE(S, ret, why),
 * or only a toast if the user closed the dialog meanwhile. Call from the UI thread. 0, or why it
 * didn't start (a toast says it). */
int fw89_store_run(fw89_screen *s, int kind, const char *arg,
        void (*done)(fw89_screen *s, int ret, const char *why));
/* On successful start, the job owns this temporary file and removes it even if S closes. */
int fw89_store_install_temporary(fw89_screen *s, const char *path, bool upgrade,
        void (*done)(fw89_screen *, int, const char *));
/* Install a downloaded .pkg89 into the apps area. On success the job owns the buffer contents. */
struct fw89_download_buffer;
int fw89_store_install_ram(fw89_screen *s, const struct fw89_download_buffer *ram,
        const char *title, bool upgrade, void (*done)(fw89_screen *, int, const char *));
/* Install the .pkg89 of SIZE bytes with digest SHA at URL while it is received. Its new version is
 * written over the old one, which is gone if that is cut off. The dialog has Cancel, after which DONE
 * gets -ECANCELED. fw89_release_fault() has a transfer's failure. -ENOMEM: too little memory. */
struct url;
int fw89_store_install_stream(fw89_screen *s, const struct url *url, const char *sha, uint32_t size,
        const char *title, bool upgrade, void (*done)(fw89_screen *, int, const char *));
/* The last install failed and cost the app that it was to update. */
bool fw89_store_update_broke(void);
/* A job of fw89_store_run() goes on. UI thread. */
bool fw89_store_running(void);
