/* SPDX-License-Identifier: MIT */
/* The AMR-WB backend. Earlier firmware expects Vorbis in the same library. */
#include <fw89/package.h>

FW89_LIBRARY("codecs", FW89_CODECS_VERSION);
FW89_REQUIRES("core", "1.0");

FW89_EXPORT(dec_backend_amr_wb);
#ifdef FW89_AUDIO_FILTER_EXPORT
FW89_EXPORT(codec_set_pitch);
#endif
