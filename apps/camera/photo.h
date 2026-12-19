/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>

#define PHOTO_PATH_SIZE 64

int save_photo(const uint8_t *pixels, const char *folder, char *path);
