/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/media.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The index of id in a view, or FW89_MEDIA_NONE. */
uint32_t fw89_media_find(int view, uint32_t parent, uint32_t id);

#ifdef __cplusplus
}
#endif
