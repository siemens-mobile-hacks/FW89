/* SPDX-License-Identifier: MIT */
/* The "codecs" package's library of the same name (D131): the Ogg Vorbis and AMR-WB backends
   that services/audiod/decoder/src/dec_library.c opens for a stream. */
#include <fw89/package.h>

FW89_LIBRARY("codecs", "1.1");

FW89_EXPORT(dec_backend_vorbis);
FW89_EXPORT(dec_backend_amr_wb);
