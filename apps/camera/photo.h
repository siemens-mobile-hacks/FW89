/* SPDX-License-Identifier: MIT */
#pragma once

#define PHOTO_PATH_SIZE 64

/* Creates folder/IMG_NNNN.ext with the first number no photo of either format has. The open
   descriptor, or -errno. */
int photo_create(const char *folder, const char *ext, char *path);
/* Closes fd and removes the file if ret, the save's result, is an error. The first error. */
int photo_finish(int fd, const char *path, int ret);
