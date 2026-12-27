/* SPDX-License-Identifier: MIT */
/* The decoders and parsers of the "ffmpeg-extra" library package (doc/video.md, "Two packages"),
 * for the FFmpeg of the "ffmpeg" package, which has the rest and the functions these call. */
#include "libavcodec/codec_internal.h"
#include "libavcodec/parser_internal.h"

#include "extra.h"
#ifndef FW89_FFMPEG_BUILD
#include "ffmpeg_build.h"
#endif

extern const FFCodec ff_ac3_fixed_decoder, ff_hevc_decoder, ff_theora_decoder, ff_vp3_decoder,
        ff_vp6_decoder, ff_vp6a_decoder, ff_vp6f_decoder;
extern const FFCodecParser ff_hevc_parser;

static const FFCodec *const decoders[] = {&ff_hevc_decoder, &ff_theora_decoder, &ff_vp3_decoder,
        &ff_vp6_decoder, &ff_vp6a_decoder, &ff_vp6f_decoder, &ff_ac3_fixed_decoder, NULL};
static const FFCodecParser *const parsers[] = {&ff_hevc_parser, NULL};

/* An import whose name changes with FFmpeg's sources: FFmpeg's structures and functions are not a
   stable interface, so the store must refuse to link this package to any other build. */
extern const char FW89_FFMPEG_BUILD[];

const char *ffmpeg_extra_use(bool on) {
	ff_set_extra_codecs(on ? decoders : NULL);
	ff_set_extra_parsers(on ? parsers : NULL);
	return FW89_FFMPEG_BUILD;
}
