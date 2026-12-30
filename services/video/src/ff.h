/* SPDX-License-Identifier: MIT */
/* The FFmpeg functions the engine calls (engine.c, pcm.c), through one table: FFmpeg built into
 * the image, or the "ffmpeg" library package found by name in the apps store (D111). Include it
 * after every other header; ff.c, which fills the table, defines FF_TABLE first. */
#ifndef FW89_VIDEO_FF_H
#define FW89_VIDEO_FF_H

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/pixdesc.h>

#define FF_FUNCS(X) \
	X(av_channel_layout_channel_from_index) \
	X(av_channel_layout_custom_init) \
	X(av_channel_layout_default) \
	X(av_channel_layout_uninit) \
	X(av_dict_free) \
	X(av_dict_get) \
	X(av_dict_set) \
	X(av_frame_alloc) \
	X(av_frame_free) \
	X(av_frame_ref) \
	X(av_frame_unref) \
	X(av_free) \
	X(av_freep) \
	X(av_get_pix_fmt_name) \
	X(av_guess_sample_aspect_ratio) \
	X(av_malloc) \
	X(av_packet_alloc) \
	X(av_packet_free) \
	X(av_packet_get_side_data) \
	X(av_packet_move_ref) \
	X(av_packet_unref) \
	X(av_pix_fmt_desc_get) \
	X(av_read_frame) \
	X(av_rescale_q) \
	X(av_sample_fmt_is_planar) \
	X(avcodec_alloc_context3) \
	X(avcodec_find_decoder) \
	X(avcodec_flush_buffers) \
	X(avcodec_free_context) \
	X(avcodec_open2) \
	X(avcodec_parameters_to_context) \
	X(avcodec_receive_frame) \
	X(avcodec_send_packet) \
	X(avformat_alloc_context) \
	X(avformat_close_input) \
	X(avformat_find_stream_info) \
	X(avformat_open_input) \
	X(avformat_seek_file) \
	X(avio_alloc_context) \
	X(avio_context_free) \
	/* Last: a package made before it has the others (ff.c), and the pointer is NULL. */ \
	X(avcodec_lend_private)

struct ff_api {
#define FF_FIELD(name) __typeof__(name) *name;
	FF_FUNCS(FF_FIELD)
#undef FF_FIELD
};

/* The table the engine calls through: built in (or NULL without it) until video_ffmpeg_use(). */
extern const struct ff_api *g_ff;
/* An open video holds the table: video_ffmpeg_use() is refused meanwhile. Without one
   (FFmpeg not built in) the errors of video_library_ops.open for the "ffmpeg" package. */
int ff_hold(void);
/* Adds the decoders of the "ffmpeg-extra" package until the last ff_release(): 0, -ELIBACC (not
   installed), -ELIBBAD (not made for the FFmpeg in use), -EAGAIN (the store is writing) or -ENOMEM.
   Between ff_hold() and ff_release(). */
int ff_hold_extra(void);
/* The optional Vorbis packet decoder, valid until ff_release(). */
const struct dec_vorbis_packets *ff_hold_vorbis(void);
void ff_release(void);

#ifndef FF_TABLE
#define av_channel_layout_channel_from_index (g_ff->av_channel_layout_channel_from_index)
#define av_channel_layout_custom_init (g_ff->av_channel_layout_custom_init)
#define av_channel_layout_default (g_ff->av_channel_layout_default)
#define av_channel_layout_uninit (g_ff->av_channel_layout_uninit)
#define av_dict_free (g_ff->av_dict_free)
#define av_dict_get (g_ff->av_dict_get)
#define av_dict_set (g_ff->av_dict_set)
#define av_frame_alloc (g_ff->av_frame_alloc)
#define av_frame_free (g_ff->av_frame_free)
#define av_frame_ref (g_ff->av_frame_ref)
#define av_frame_unref (g_ff->av_frame_unref)
#define av_free (g_ff->av_free)
#define av_freep (g_ff->av_freep)
#define av_get_pix_fmt_name (g_ff->av_get_pix_fmt_name)
#define av_guess_sample_aspect_ratio (g_ff->av_guess_sample_aspect_ratio)
#define av_malloc (g_ff->av_malloc)
#define av_packet_alloc (g_ff->av_packet_alloc)
#define av_packet_free (g_ff->av_packet_free)
#define av_packet_get_side_data (g_ff->av_packet_get_side_data)
#define av_packet_move_ref (g_ff->av_packet_move_ref)
#define av_packet_unref (g_ff->av_packet_unref)
#define av_pix_fmt_desc_get (g_ff->av_pix_fmt_desc_get)
#define av_read_frame (g_ff->av_read_frame)
#define av_rescale_q (g_ff->av_rescale_q)
#define av_sample_fmt_is_planar (g_ff->av_sample_fmt_is_planar)
#define avcodec_alloc_context3 (g_ff->avcodec_alloc_context3)
#define avcodec_find_decoder (g_ff->avcodec_find_decoder)
#define avcodec_flush_buffers (g_ff->avcodec_flush_buffers)
#define avcodec_free_context (g_ff->avcodec_free_context)
#define avcodec_open2 (g_ff->avcodec_open2)
#define avcodec_parameters_to_context (g_ff->avcodec_parameters_to_context)
#define avcodec_receive_frame (g_ff->avcodec_receive_frame)
#define avcodec_send_packet (g_ff->avcodec_send_packet)
#define avformat_alloc_context (g_ff->avformat_alloc_context)
#define avformat_close_input (g_ff->avformat_close_input)
#define avformat_find_stream_info (g_ff->avformat_find_stream_info)
#define avformat_open_input (g_ff->avformat_open_input)
#define avformat_seek_file (g_ff->avformat_seek_file)
#define avio_alloc_context (g_ff->avio_alloc_context)
#define avio_context_free (g_ff->avio_context_free)
#define avcodec_lend_private (g_ff->avcodec_lend_private)
#endif

#endif
