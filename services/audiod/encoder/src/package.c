/* SPDX-License-Identifier: MIT */
/* The "codecs" package's library "aacenc" (D131), which src/library.c opens. */
#include <fw89/package.h>

FW89_LIBRARY("aacenc", "1.1");

FW89_EXPORT(aacenc_open);
FW89_EXPORT(aacenc_close);
FW89_EXPORT(aacenc_config);
FW89_EXPORT(aacenc_frame);
FW89_EXPORT(aacenc_limit);
#ifdef FW89_AUDIO_FILTER_EXPORT
FW89_EXPORT(codec_set_corr);
#endif
