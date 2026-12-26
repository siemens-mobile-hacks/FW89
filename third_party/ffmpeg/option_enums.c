/* SPDX-License-Identifier: MIT */
/* FW89's, not FFmpeg's (PROVENANCE). av_opt_set() writes these fields as an int, but the phone's ABI
   gives an enum the smallest type that holds its values: patch 0024 widens them. */
#include <libavcodec/avcodec.h>
#include <libavutil/iamf.h>

#define INT_FIELD(type, field) \
	_Static_assert(sizeof(((type *)0)->field) == sizeof(int), #type "." #field)

INT_FIELD(AVCodecContext, alpha_mode);
INT_FIELD(AVCodecContext, audio_service_type);
INT_FIELD(AVCodecContext, chroma_sample_location);
INT_FIELD(AVCodecContext, color_primaries);
INT_FIELD(AVCodecContext, color_range);
INT_FIELD(AVCodecContext, color_trc);
INT_FIELD(AVCodecContext, colorspace);
INT_FIELD(AVCodecContext, field_order);
INT_FIELD(AVCodecContext, pix_fmt);
INT_FIELD(AVCodecContext, request_sample_fmt);
INT_FIELD(AVCodecContext, skip_frame);
INT_FIELD(AVSubtitleRect, type);
INT_FIELD(AVIAMFMixGain, animation_type);
INT_FIELD(AVIAMFLayer, ambisonics_mode);
INT_FIELD(AVIAMFAudioElement, audio_element_type);
INT_FIELD(AVIAMFSubmixElement, headphones_rendering_mode);
INT_FIELD(AVIAMFSubmixLayout, layout_type);
