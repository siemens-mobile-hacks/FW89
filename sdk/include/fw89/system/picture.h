/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/picture.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The name ends in one of the formats' extensions (.jpg, .png, .webp, ...; any case). */
bool fw89_picture_name(const char *name);

#ifdef __cplusplus
}
#endif
