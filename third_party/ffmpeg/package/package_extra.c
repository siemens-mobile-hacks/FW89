/* SPDX-License-Identifier: MIT */
/* The "ffmpeg-extra" library package: extra.c's decoders (HEVC, Theora, VP6, AC-3). The video
 * engine opens it for a file that needs one of them (services/video/src/ff.c). */
#include <fw89/package.h>

#include "extra.h"

FW89_LIBRARY("ffmpeg-extra", "9.1");

FW89_EXPORT(ffmpeg_extra_use);
