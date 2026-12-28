/* SPDX-License-Identifier: MIT */
/* FFmpeg as a library package (D111): the functions FW89's video engine calls
 * (services/video/src/ff.h lists the same names), then what the "ffmpeg-extra" package takes. The engine finds them by name in the apps
 * store; built in, it calls them directly. tools/sdk/ffmpeg_package.py builds it; the benchmark's
 * copy with its hot code in SDRAM is named "ffmpeg-hot". */
#include <fw89/package.h>

#ifndef FW89_FFMPEG_PACKAGE
#define FW89_FFMPEG_PACKAGE "ffmpeg"
#endif

FW89_LIBRARY(FW89_FFMPEG_PACKAGE, "9.1");

FW89_EXPORT(av_channel_layout_channel_from_index);
FW89_EXPORT(av_channel_layout_custom_init);
FW89_EXPORT(av_channel_layout_default);
FW89_EXPORT(av_channel_layout_uninit);
FW89_EXPORT(av_dict_free);
FW89_EXPORT(av_dict_get);
FW89_EXPORT(av_dict_set);
FW89_EXPORT(av_frame_alloc);
FW89_EXPORT(av_frame_free);
FW89_EXPORT(av_frame_ref);
FW89_EXPORT(av_frame_unref);
FW89_EXPORT(av_free);
FW89_EXPORT(av_freep);
FW89_EXPORT(av_get_pix_fmt_name);
FW89_EXPORT(av_guess_sample_aspect_ratio);
FW89_EXPORT(av_malloc);
FW89_EXPORT(av_packet_alloc);
FW89_EXPORT(av_packet_free);
FW89_EXPORT(av_packet_get_side_data);
FW89_EXPORT(av_packet_move_ref);
FW89_EXPORT(av_packet_unref);
FW89_EXPORT(av_pix_fmt_desc_get);
FW89_EXPORT(av_read_frame);
FW89_EXPORT(av_rescale_q);
FW89_EXPORT(av_sample_fmt_is_planar);
FW89_EXPORT(avcodec_alloc_context3);
FW89_EXPORT(avcodec_find_decoder);
FW89_EXPORT(avcodec_flush_buffers);
FW89_EXPORT(avcodec_free_context);
FW89_EXPORT(avcodec_lend_private);
FW89_EXPORT(avcodec_open2);
FW89_EXPORT(avcodec_parameters_to_context);
FW89_EXPORT(avcodec_receive_frame);
FW89_EXPORT(avcodec_send_packet);
FW89_EXPORT(avformat_alloc_context);
FW89_EXPORT(avformat_close_input);
FW89_EXPORT(avformat_find_stream_info);
FW89_EXPORT(avformat_open_input);
FW89_EXPORT(avformat_seek_file);
FW89_EXPORT(avio_alloc_context);
FW89_EXPORT(avio_context_free);

/* Only a build of ffmpeg-extra from the same sources imports this name (extra.c). */
#define EXPORT_BUILD(name) FW89_EXPORT(name)
const char FW89_FFMPEG_BUILD[] = FW89_STR(FW89_FFMPEG_BUILD);
EXPORT_BUILD(FW89_FFMPEG_BUILD);
#include "exports_extra.h"
