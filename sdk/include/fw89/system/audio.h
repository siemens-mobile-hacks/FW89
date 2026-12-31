/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

void fw89_ima_encode(int *state, const int16_t *pcm, uint8_t *out);

#ifdef __cplusplus
}
#endif
