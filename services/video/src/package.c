/* SPDX-License-Identifier: MIT */
/* The video engine as the "videoengine" library of the video package (D131): what
   services/video/src/shim.c calls in an image without the engine. */
#include <fw89/package.h>

FW89_LIBRARY("videoengine", "1.1");

FW89_EXPORT(video_set_library_ops);
FW89_EXPORT(video_ffmpeg_use);
FW89_EXPORT(video_open);
FW89_EXPORT(video_close);
FW89_EXPORT(video_get_info);
FW89_EXPORT(video_set_view);
FW89_EXPORT(video_play);
FW89_EXPORT(video_pause);
FW89_EXPORT(video_seek);
FW89_EXPORT(video_state);
FW89_EXPORT(video_position);
FW89_EXPORT(video_frame);
FW89_EXPORT(video_get_stats);
FW89_EXPORT(video_set_vuy);
FW89_EXPORT(video_view_size);
FW89_EXPORT(video_frame_direct);
FW89_EXPORT(video_over);
FW89_EXPORT(video_sound_error);
#ifdef FW89_DIAGNOSTICS
FW89_EXPORT(video_bench_read);
#endif
