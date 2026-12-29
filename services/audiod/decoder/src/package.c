/* SPDX-License-Identifier: MIT */
/* The "codecs" package's library of the same name (D131): the Ogg Vorbis and AMR-WB backends
   that services/audiod/decoder/src/dec_library.c opens for a stream. */
#include <fw89/package.h>

FW89_LIBRARY("codecs", "1.3");

FW89_EXPORT(dec_backend_vorbis);
FW89_EXPORT(dec_backend_amr_wb);
#ifdef FW89_AUDIO_FILTER_EXPORT
FW89_EXPORT(codec_set_pitch);
#endif
