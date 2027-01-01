/* SPDX-License-Identifier: MIT */
/*
 * Files. Apps use POSIX (open, read, opendir, stat, statvfs, rename, ...) on two roots: the
 * phone's memory and the memory card. Paths are POSIX only, no drive letters (D17). The card can
 * go at any time: follow FW89_EVENT_CARD (fw89/bus.h) and expect EIO or ENOENT from open files.
 *
 * Rules for /data (the phones' own file system, sieffs, on NOR; D67, D68; doc/architecture.md
 * section 6, "Storage"):
 * - Every app keeps its files in a folder of its own, FW89_FOLDER_APPS/<app's ID>, with any
 *   subfolders it likes (fw89_app_get_path).
 * - A file on /data is never rewritten in place: replace it (fw89_file_replace or begin/write/
 *   commit), and read it with fw89_file_open_read, which finishes a replace that a power cut interrupted
 *   (D28). rename() never replaces a file: a name that is taken fails with EEXIST, as in the phone's
 *   firmware.
 * - Names are at most FW89_FILE_NAME_MAX_UTF16_UNITS characters (fw89_file_name_utf16_units()), and case does not tell
 *   two apart ("A" and "a" are one file, kept in the case it was last given).
 * - A write that finds no room fails with ENOSPC. A RAM-boot image (D38) writes the phone's own
 *   FFS on its flash, as a flash image writes its /data.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_DATA_VOLATILE 0
#define FW89_FOLDER_PHONE      "/data"
#define FW89_FOLDER_CARD      "/card"
/* FW89's own files (D113): settings, caches, logs, the apps' files; shown in Files like any
   other folder. platform/paths.h's FW89_VAR for the firmware (test_sdk checks they agree). */
#define FW89_FOLDER_SYSTEM       "/data/fw89var"
#define FW89_FOLDER_APPS      FW89_FOLDER_SYSTEM "/apps"
/* The phone's other stock FFS volumes, there only while /data is the phone's own FFS (FFS_1 and
   FFS_2 of the SGOLD2 phones, FFS_B and FFS_C of the S66): its cache and its configuration. A
   volume mounted read-only reports no write permission on its root. */
#define FW89_FOLDER_CACHE     "/cache"
#define FW89_FOLDER_CONFIG    "/config"
/* The drives in the order in which every list of them shows them. A phone doesn't have all of them.
   A further one goes before FW89_DRIVE_APPS. platform/paths.h has the same order for the firmware. */
enum fw89_drive {
	FW89_DRIVE_PHONE,  /* FW89_FOLDER_PHONE */
	FW89_DRIVE_CACHE,  /* FW89_FOLDER_CACHE */
	FW89_DRIVE_CONFIG, /* FW89_FOLDER_CONFIG */
	FW89_DRIVE_APPS,   /* /app, the installed packages */
	FW89_DRIVE_CARD,   /* FW89_FOLDER_CARD */
	FW89_DRIVE_COUNT
};
#define FW89_FILE_NAME_MAX_UTF16_UNITS 126 /* UTF-16 units of a file name on /data; no more bytes always fit */

/* A UTF-8 name's length as the drives count it, in UTF-16 units: FW89_FILE_NAME_MAX_UTF16_UNITS on /data, 255
   on the card. A path has room for 255 bytes of it on either. */
static inline size_t fw89_file_name_utf16_units(const char *name) {
	size_t n = 0;
	for (; *name; name++)
		n += ((unsigned char)*name & 0xC0) == 0x80 ? 0 : (unsigned char)*name >= 0xF0 ? 2 : 1;
	return n;
}

/* fw89_app_get_path's and fw89_app_get_large_path's, which apps call. */
int fw89_app_resolve_path(const char *name, char *buf, size_t len);
int fw89_app_resolve_large_path(const char *name, char *buf, size_t len);

/*
 * The path of one of the calling app's own files (SDK 1.1): "<FW89_FOLDER_APPS>/<ID>/<name>" into
 * buf. FW89 finds the ID from the code that calls, on any thread: an app's or program's name in
 * its manifest, a library's package. name may have subfolders:
 *
 *   fw89_app_get_path("state", ...)            /data/fw89var/apps/myapp/state
 *   fw89_app_get_path("saves/1", ...)             .../myapp/saves/1
 *   fw89_app_get_path("saves/", ...)           .../myapp/saves, a folder
 *   fw89_app_get_path("", ...)                 .../myapp
 *
 * It is always in the phone's memory, so settings, saves and other small files are there with the
 * memory card in or out. For what takes much room use fw89_app_get_large_path.
 *
 * It makes the folders, not the file. On a full or read-only drive it can't, and answers 0 all the
 * same: reading then finds no file, and a fw89_file_update names the reason. What an older
 * version kept as "<ID>.<name>", or as a file of at most 64 KB on the card, is moved there first.
 * 0, or -EINVAL (an empty part, "." or "..", a backslash, a "/" in front), -ENAMETOOLONG (a part
 * over FW89_FILE_NAME_MAX_UTF16_UNITS, or buf too small), -ENOTSUP (not called from an app),
 * -ENOMEM, or the error of mkdir; buf is then "".
 */
static inline int fw89_app_get_path(const char *name, char *buf, size_t len) {
#ifdef FW89_BUILTIN_APP /* linked into the firmware, whose build names it */
	int fw89_app_path_of(const char *app_id, const char *name, char *buf, size_t len);
	return fw89_app_path_of(FW89_BUILTIN_APP, name, buf, len);
#else
	int ret = fw89_app_resolve_path(name, buf, len);
	__asm__ volatile(""); /* no tail call: the return address must lie in the app */
	return ret;
#endif
}

/*
 * The same for large files such as caches, recordings and downloaded data (SDK 1.2): in
 * "fw89var/apps/<ID>" on FW89_FOLDER_CARD while a memory card is in the phone, else in the phone's
 * memory. What is in the phone already stays there, by the first part of name: a "cache/" begun
 * without a card goes on in the phone. Files on the card come first. The card can go at any time, so
 * ask again after fw89_card_get_state changes, don't rename between two drives, and keep
 * nothing here that the user would miss without the card.
 */
static inline int fw89_app_get_large_path(const char *name, char *buf, size_t len) {
#ifdef FW89_BUILTIN_APP
	int fw89_app_large_path_of(const char *app_id, const char *name, char *buf, size_t len);
	return fw89_app_large_path_of(FW89_BUILTIN_APP, name, buf, len);
#else
	int ret = fw89_app_resolve_large_path(name, buf, len);
	__asm__ volatile("");
	return ret;
#endif
}

/* As fw89_app_get_path for an app named by the caller, without subfolders, but the old
   "<ID>.<name>" while the app has no folder. Deprecated since SDK 1.1: use fw89_app_get_path. */
int fw89_app_get_file_path(const char *app_id, const char *name, char *buf, size_t len);

/* The .~fw and .~fw.tmp suffixes are reserved for completed and pending replacements.
 * Only one update may own a path. A successful begin requires exactly one commit or cancel.
 * Commit consumes the handle on failure too. A failed write prevents commit. */
typedef struct fw89_file_update fw89_file_update;
int fw89_file_replace(const char *path, const void *data, size_t len);
int fw89_file_update_begin(const char *path, fw89_file_update **out);
int fw89_file_update_write(fw89_file_update *update, const void *data, size_t size);
int fw89_file_update_commit(fw89_file_update *update);
void fw89_file_update_cancel(fw89_file_update *update);

/* Both readers return -EBUSY, at once, while an update of the same file is under way or another
 * thread is opening it. Try again then: -EBUSY doesn't mean that there is no file. */
/* Recover first. Returns a descriptor (including zero) or negative errno. Close it after use. */
int fw89_file_open_read(const char *path);
/* Binary read with no terminator. Returns bytes read or -EFBIG if capacity is too small. */
int fw89_file_read_all(const char *path, void *buffer, size_t capacity);

/* Path strings (lib/path): pure string work, no file system access. */
/* Joins base and rel into dst and normalises the result ("." and ".." resolved). */
int fw89_path_join(const char *base, const char *rel, char *dst, size_t cap);
/* The last component: "song.mp3" of "/card/Music/song.mp3". Points into path. */
const char *fw89_path_file_name(const char *path);
/* The length of the parent part: 11 ("/card/Music") for "/card/Music/song.mp3". */
size_t fw89_path_parent_length(const char *path);
/* The extension without the dot, or "". */
const char *fw89_path_extension(const char *path);
/* What a file is by its name's extension (SDK 0.68). Kinds this phone has no app for are
   FW89_FILE_OTHER. An .srt file is one of the stock phones' tones or subtitles: with a full path
   it is looked into (SDK 0.83), by its name alone it is FW89_FILE_OTHER. */
enum fw89_file_kind {
	FW89_FILE_OTHER,
	FW89_FILE_AUDIO,
	FW89_FILE_VIDEO,
	FW89_FILE_PICTURE,
	FW89_FILE_DOCUMENT, /* PDFs and archives */
	FW89_FILE_PROGRAM,  /* what runs or installs: .elf, .pkg89, .upd89, .jar, .jad */
};
enum fw89_file_kind fw89_file_get_kind(const char *name);
/* True if path is dir or inside it. */
bool fw89_path_is_within(const char *path, const char *dir);

enum fw89_card_state { FW89_CARD_NONE, FW89_CARD_MOUNTED, FW89_CARD_FAILED };
enum fw89_card_state fw89_card_get_state(void);
int fw89_drive_get_space(const char *path, uint64_t *free_bytes, uint64_t *total_bytes);

#ifdef __cplusplus
}
#endif
