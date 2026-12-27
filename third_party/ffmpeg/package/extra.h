/* SPDX-License-Identifier: MIT */
/* The one function of the "ffmpeg-extra" library package (extra.c). */
#ifndef FW89_FFMPEG_EXTRA_H
#define FW89_FFMPEG_EXTRA_H

#include <stdbool.h>

/* Adds the package's decoders to the FFmpeg it is linked to, or takes them away again before the
   package is closed. Returns the name of the FFmpeg build both were made for. */
const char *ffmpeg_extra_use(bool on);

#endif
