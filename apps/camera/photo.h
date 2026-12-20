/* SPDX-License-Identifier: MIT */
#pragma once

#define PHOTO_PATH_SIZE 64

/* Creates folder/PREFIX_NNNN.ext (IMG for photos, VID for videos) with the first number no
   file of that prefix has in any of the Camera's formats. The open descriptor, or -errno. */
int photo_create(const char *folder, const char *prefix, const char *ext, char *path);
/* Closes fd and removes the file if ret, the save's result, is an error. The first error. */
int photo_finish(int fd, const char *path, int ret);
