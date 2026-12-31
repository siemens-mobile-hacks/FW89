/* SPDX-License-Identifier: MIT */
/*
 * Files. Apps use POSIX (open, read, opendir, stat, statvfs, rename, ...) on two roots: the
 * phone's memory and the memory card. Paths are POSIX only, no drive letters (D17). The card can
 * go at any time: follow FW89_EVENT_CARD (fw89/bus.h) and expect EIO or ENOENT from open files.
 *
 * Rules for /data (the phones' own file system, sieffs, on NOR; D67, D68; doc/architecture.md
 * section 6, "Storage"):
 * - Apps keep their files in the shared FW89_FOLDER_APPS, named after the app (fw89_app_get_file_path).
 * - A file on /data is never rewritten in place: replace it (fw89_file_replace or begin/write/
 *   commit), and read it with fw89_file_open_read, which finishes a replace that a power cut interrupted
 *   (D28): a rename over an existing file removes it first, as the phone's firmware does.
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

/* "<FW89_FOLDER_APPS>/<app_id>.<name>" into buf; makes FW89_FOLDER_APPS if needed. 0, -ENAMETOOLONG (the
   name is over FW89_FILE_NAME_MAX_UTF16_UNITS or buf too small), -EINVAL, or the error of mkdir. */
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
