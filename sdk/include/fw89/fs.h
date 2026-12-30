/* SPDX-License-Identifier: MIT */
/*
 * Files. Apps use POSIX (open, read, opendir, stat, statvfs, rename, ...) on two roots: the
 * phone's memory and the memory card. Paths are POSIX only, no drive letters (D17). The card can
 * go at any time: follow FW89_EV_CARD (fw89/bus.h) and expect EIO or ENOENT from open files.
 *
 * Rules for /data (the phones' own file system, sieffs, on NOR; D67, D68; doc/architecture.md
 * section 6, "Storage"):
 * - Apps keep their files in the shared FW89_DIR_APPS, named after the app (fw89_fs_app_path).
 * - A file on /data is never rewritten in place: replace it (fw89_fs_replace or begin/write/
 *   commit), and read it with fw89_fs_open, which finishes a replace that a power cut interrupted
 *   (D28): a rename over an existing file removes it first, as the phone's firmware does.
 * - Names are at most FW89_NAME_MAX_DATA characters (fw89_name_units()), and case does not tell
 *   two apart ("A" and "a" are one file, kept in the case it was last given).
 * - A write that finds no room fails with ENOSPC. A RAM-boot image (D38) writes the phone's own
 *   FFS on its flash, as a flash image writes its /data.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FW89_DATA_VOLATILE 0
#define FW89_DIR_DATA      "/data"
#define FW89_DIR_CARD      "/card"
/* FW89's own files (D113): settings, caches, logs, the apps' files; shown in Files like any
   other folder. platform/paths.h's FW89_VAR for the firmware (test_sdk checks they agree). */
#define FW89_DIR_VAR       "/data/fw89var"
#define FW89_DIR_APPS      FW89_DIR_VAR "/apps"
/* The phone's other stock FFS volumes, there only while /data is the phone's own FFS (FFS_1 and
   FFS_2 of the SGOLD2 phones, FFS_B and FFS_C of the S66): its cache and its configuration. A
   volume mounted read-only reports no write permission on its root. */
#define FW89_DIR_CACHE     "/cache"
#define FW89_DIR_CONFIG    "/config"
/* The drives in the order in which every list of them shows them. A phone doesn't have all of them.
   A further one goes before FW89_DRIVE_APPS. platform/paths.h has the same order for the firmware. */
enum fw89_drive {
	FW89_DRIVE_PHONE,  /* FW89_DIR_DATA */
	FW89_DRIVE_CACHE,  /* FW89_DIR_CACHE */
	FW89_DRIVE_CONFIG, /* FW89_DIR_CONFIG */
	FW89_DRIVE_APPS,   /* /app, the installed packages */
	FW89_DRIVE_CARD,   /* FW89_DIR_CARD */
	FW89_DRIVES
};
#define FW89_NAME_MAX_DATA 126 /* UTF-16 units of a file name on /data; no more bytes always fit */

/* A UTF-8 name's length as the drives count it, in UTF-16 units: FW89_NAME_MAX_DATA on /data, 255
   on the card. A path has room for 255 bytes of it on either. */
static inline size_t fw89_name_units(const char *name) {
	size_t n = 0;
	for (; *name; name++)
		n += ((unsigned char)*name & 0xC0) == 0x80 ? 0 : (unsigned char)*name >= 0xF0 ? 2 : 1;
	return n;
}

/* "<FW89_DIR_APPS>/<app_id>.<name>" into buf; makes FW89_DIR_APPS if needed. 0, -ENAMETOOLONG (the
   name is over FW89_NAME_MAX_DATA or buf too small), -EINVAL, or the error of mkdir. */
int fw89_fs_app_path(const char *app_id, const char *name, char *buf, size_t len);

/* Replaces path with len bytes of data (writes path.tmp, syncs it, renames it over path). */
int fw89_fs_replace(const char *path, const void *data, size_t len);

/* A replace in steps, for files written in pieces. */
typedef struct fw89_file_update fw89_file_update;
fw89_file_update *fw89_fs_begin(const char *path); /* NULL with errno set */
int fw89_fs_write(fw89_file_update *u, const void *data, size_t len);
/* Syncs and renames into place, then frees u. If the final rename fails after removal
 * of the old file, the complete replacement stays in path.tmp for recovery. */
int fw89_fs_commit(fw89_file_update *u);
/* Gives up: path keeps the old version; frees u. */
void fw89_fs_abort(fw89_file_update *u);

/*
 * Opens a replaced file for reading (O_RDONLY), first finishing a replace that a cut interrupted:
 * when path is missing and path.tmp is there, valid(tmp, ctx) says whether the .tmp is complete
 * (a size, a checksum or an end marker in the file's format). With valid NULL a lone .tmp is
 * deleted, though it is the only copy when the cut came after the old file was removed: a power cut
 * can then lose the file. Pass NULL only for what the app can do without; for a format with no such
 * check, accept a .tmp that isn't empty. Returns the descriptor or a negative errno.
 */
int fw89_fs_open(const char *path, bool (*valid)(const char *tmp, void *ctx), void *ctx);

/* Bytes free for apps and in all on the volume of dir (statvfs's f_bavail and f_blocks, in f_frsize
   units), and that unit in *unit if not NULL. In a debug build with the test setting free=fixed,
   half the total is free, whatever the volume holds (screenshots of free space). */
bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit);

/* Where screenshots go (Settings → Storage → Screenshot location; SDK 0.55): the folder chosen
   with fw89_screenshot_folder_set while it is a folder, else "Screenshots" on the card while it
   is in, else on the phone (/data). Returns 1 for the chosen folder, 0 for the default, -1 for
   the default because the chosen folder is missing (card out, folder deleted). */
int fw89_screenshot_folder(char *buf, size_t len);
/* The folder chosen, "" for the default (whether it is there or not). */
void fw89_screenshot_folder_chosen(char *buf, size_t len);
/* path: a folder, or NULL or "" for the default. 0, or the error of the save. */
int fw89_screenshot_folder_set(const char *path);

/* Path strings (lib/path): pure string work, no file system access. */
/* Joins base and rel into dst and normalises the result ("." and ".." resolved). */
int fw89_path_join(char *dst, size_t cap, const char *base, const char *rel);
/* The last component: "song.mp3" of "/card/Music/song.mp3". Points into path. */
const char *fw89_path_name(const char *path);
/* The length of the parent part: 11 ("/card/Music") for "/card/Music/song.mp3". */
size_t fw89_path_parent_len(const char *path);
/* The extension without the dot, or "". */
const char *fw89_path_ext(const char *path);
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
int fw89_file_kind(const char *name);
/* True if path is dir or inside it. */
bool fw89_path_within(const char *path, const char *dir);
