/* SPDX-License-Identifier: MIT */
/* Folders of installed theme files, each named by its id and a suffix (ui/theme/store.c). */
#pragma once

#include <stddef.h>

/* The ids of the files in dir, also of a file whose replacement was cut (its .tmp): up to max, each
   in id_size bytes at ids. */
unsigned ui_store_ids(const char *dir, const char *suffix, char *ids, size_t id_size, unsigned max);
/* Copies the file from to folder as ID<suffix>, with a number when that exists; its path is in
   path. */
int ui_store_export(const char *from, const char *folder, const char *id, const char *suffix,
        char *path, size_t len);
