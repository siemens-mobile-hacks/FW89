/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/video.h>

#ifdef __cplusplus
extern "C" {
#endif

int fw89_video_decode_all(const char *path, uint32_t *frames, uint32_t *busy_ms, uint32_t *wall_ms);

/* Copies the newest picture into px (the view's size, stride pixels a line) when it isn't
   picture *seq, and updates *seq: true when it copied. Poll it from a timer (20 ms) and redraw
   the image element when it returns true. */
bool fw89_video_frame(fw89_video *v, uint16_t *px, int stride, uint32_t *seq);

/*
 * Since 0.35. Shows the newest picture, if it isn't picture *seq, straight on the panel at x, y of
 * the image element el, when nothing is drawn over that part of it. EL71 enables this by
 * default for VUY, full-range RGB565, Motion JPEG and Microsoft Video 1. 1: shown, *seq updated,
 * the element's own pixels left as they were; 0: nothing new; -1: not possible now (always so
 * without the switch or S75 opt-in), take the picture with fw89_video_frame and redraw as usual.
 * Call it instead of fw89_video_frame only while the app draws nothing over the picture.
 */
int fw89_video_frame_direct(fw89_video *v, fw89_screen *s, fw89_element el, int x, int y, uint32_t *seq);

/* 0.56. Same contract, using ordinary RGB565 panel writes only. Does not
   require or enable YUV conversion. Fall back to fw89_video_frame on -1. */
int fw89_video_frame_rgb_direct(
        fw89_video *v, fw89_screen *s, fw89_element el, int x, int y, uint32_t *seq);

/* A name with a video extension: .3gp .3g2 .3gpp .mp4 .m4v .mov .avi .flv .f4v .mkv .webm,
   and since 0.27 .ts .mts .m2ts .mpg .mpeg .vob .ogv. */
bool fw89_video_name(const char *name);

/*
 * Benchmarks (since 0.47). fw89_video_use_ffmpeg picks the FFmpeg the next opens call: NULL the
 * phone's own (built in, or the "ffmpeg" package where it isn't), or the name of a library
 * package that exports the same functions ("ffmpeg-hot"). 0, -EBUSY while a video is open,
 * -ENOENT or -ENOEXEC when there is no such ready library.
 *
 * fw89_video_decode_all decodes a whole file, every frame, without sound and without the clock,
 * at the screen's size, and returns when it ends: the frames shown, the CPU's busy time (not
 * idle, any thread) and the wall time in ms. Call it from a thread of the app's own, not the UI
 * thread. 0, fw89_video_open's errors, -EBUSY, or -EIO when the decode stopped early.
 */
int fw89_video_use_ffmpeg(const char *package);

/* The box the picture fits into and turns (0, or 1: a quarter clockwise); *w and *h get the
   picture's size, which fw89_video_frame fills from then on. */
void fw89_video_view(fw89_video *v, int box_w, int box_h, int turns, int *w, int *h);

#ifdef __cplusplus
}
#endif
