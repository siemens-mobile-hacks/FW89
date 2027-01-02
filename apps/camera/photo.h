/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PHOTO_PATH_SIZE 288 /* a save location of up to 255 bytes and the name */

/* Creates folder/PREFIX_YYYYMMDD_HHmmss.ext in local time (IMG for photos, VID for videos).
   If the stem is taken in any Camera format, tries -1, -2, ... before the extension.
   Returns the open descriptor or -errno. */
int photo_create(const char *folder, const char *prefix, const char *ext, char *path);
/* Closes fd and removes the file if ret, the save's result, is an error. The first error. */
int photo_finish(int fd, const char *path, int ret);

/* Milliseconds since the start of the phone. */
uint64_t camera_ms(void);

/* Whether path is the card or on it. */
bool photo_on_card(const char *path);
/* Where a photo (name "Pictures") or a video ("Videos") goes, into buf: location (Settings' save
   location) while it is a folder, on the card only while the card is in; else name on the card
   while it is in, else on the phone. 1 for the location, 0 for the default, -1 for the default
   because the location is missing. */
int photo_folder(const char *location, bool card, const char *name, char *buf, size_t len);
