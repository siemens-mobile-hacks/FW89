/* SPDX-License-Identifier: MIT */
/* The "codecs" package's library "flacdec" (D131), dr_flac: FLAC where the DSP doesn't decode it. */
#include <fw89/package.h>

FW89_LIBRARY("flacdec", "1.0");

FW89_EXPORT(dec_backend_flac);
FW89_EXPORT(dec_drflac_frames);
