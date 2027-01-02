/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/device.h>
#include <fw89/fs.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A format-specific validator may promote an old .tmp when the destination is missing. */
int fw89_file_open_legacy(const char *path, bool (*valid)(const char *, void *), void *ctx);

/* fw89_app_get_path for the app named app_id. Not in the SDK: an app gets its own folder only. */
int fw89_app_path_of(const char *app_id, const char *name, char *buf, size_t len);

/* fw89_app_get_large_path, likewise. */
int fw89_app_large_path_of(const char *app_id, const char *name, char *buf, size_t len);

/* fw89_app_path_of for what is only read: makes no folder (the idle screen reads at every start). */
int fw89_app_path_to_read_of(const char *app_id, const char *name, char *buf, size_t len);

/* 0.46: how many internal drives are read-only because their last format was interrupted, for
   example by a power loss (D125). fw89_app_start("storage-format", NULL) from Settings asks the
   user, drive by drive, whether to format them. */
unsigned fw89_drive_count_interrupted_formats(void);

/* Where screenshots go (Settings → Storage → Screenshot location; SDK 0.55): the folder chosen
   with fw89_screenshot_set_folder while it is a folder, else "Screenshots" on the card while it
   is in, else on the phone (/data). Returns 1 for the chosen folder, 0 for the default, -1 for
   the default because the chosen folder is missing (card out, folder deleted). */
int fw89_screenshot_get_folder(char *buf, size_t len);

/* The folder chosen, "" for the default (whether it is there or not). */
void fw89_screenshot_get_chosen_folder(char *buf, size_t len);

/* path: a folder, or NULL or "" for the default. 0, or the error of the save. */
int fw89_screenshot_set_folder(const char *path);

/* Work on files that the phone's switch-off waits for, as it does for fw89_work_start()'s. Any
   thread. False once the phone is going off: the work must not begin. For Files, not exported. */
bool fw89_unfinished_begin(void);
void fw89_unfinished_end(void);

/* Bytes free for apps and in all on the volume of dir (statvfs's f_bavail and f_blocks, in f_frsize
   units), and that unit in *unit if not NULL. In a debug build with the test setting free=fixed,
   half the total is free, whatever the volume holds (screenshots of free space). */
bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit);

#ifdef __cplusplus
}
#endif
