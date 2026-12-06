/* SPDX-License-Identifier: MIT */
/* FW89's build unit for dr_flac: only the decoder, no stdio, Ogg, wide-char or SIMD paths. */
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_WCHAR
#define DR_FLAC_NO_SIMD
#include "dr_flac.h"
