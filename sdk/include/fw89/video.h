/* SPDX-License-Identifier: MIT */
/*
 * Video files (the Video player; doc/video.md): 3GP, MP4/M4V/MOV, AVI, FLV and MKV/WebM with
 * H.264 (8-bit), MPEG-4 Part 2 (Xvid, DivX), H.263, Sorenson, DivX 3, MJPEG, VP8 and VP6, and
 * sound in AAC, MP3, AMR-NB, AMR-WB, PCM, ADPCM, Opus, Vorbis (codecs package) and other
 * formats listed in doc/video.md. Unsupported sound plays silent.
 *
 * The picture comes as RGB565 at the size of a view: a box it fits into with its aspect kept,
 * optionally turned a quarter clockwise (landscape). Decoding runs on a thread of its own; the
 * sound plays through the phone's audio (the volume is fw89/audio.h's) and is the clock. When
 * decoding can't keep up, frames are dropped and the sound goes on.
 *
 * One video at a time. The calls are for the UI thread and return at once, except
 * fw89_video_open, which reads the file's headers (up to a second for a long MP4).
 *
 * Errors are negative errno values: -ENOENT, -EIO, -EINVAL (damaged, or not a video), -ENOTSUP
 * (no picture in a codec FW89 decodes), -EFBIG (too large for the memory: "Video too large"),
 * -ENOMEM, -EBUSY (another video is open).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/ui.h>

typedef struct fw89_video fw89_video;

enum fw89_video_state {
	FW89_VIDEO_PAUSED,
	FW89_VIDEO_PLAYING,
	FW89_VIDEO_ENDED,
	FW89_VIDEO_FAILED, /* a read or decode error stopped it */
};

#define FW89_STRUCT_V_VIDEO_INFO 1
struct fw89_video_info {
	char container[8]; /* "3GP", "MP4", "MOV", "AVI", "FLV", "MKV", "WebM", "TS", "MPEG",
	                      "VOB", "Ogg" */
	char video[12];    /* "H.264", "MPEG-4", "H.263", "Sorenson", "DivX 3", "MJPEG", "VP8", ... */
	char audio[12];    /* "AAC", "MP3", "AMR-NB", ...; "" without sound */
	int w, h;          /* the picture's size in the file */
	uint32_t fps_x100; /* frames per second times 100; 0 when unknown */
	uint32_t video_bps, audio_bps; /* bits per second; 0 when unknown */
	uint32_t duration_ms;          /* 0 when unknown */
	uint32_t audio_rate;
	uint8_t audio_channels;
	bool sound;   /* the sound plays (false: none, or a codec not decoded) */
	bool reduced; /* decoded at half or a quarter size */
	/* 0.33, each "" when unknown. The picture's may be known only once its first frame is
	   decoded: call fw89_video_info again for them. */
	char profile[24];       /* the picture's: "High", "Advanced Simple", "Main 10", ... */
	char level[12];         /* "4.1" (H.264, H.265), "5" (MPEG-4 Part 2), "Main" (MPEG-2) */
	char pix_fmt[16];       /* the decoded pictures' format, FFmpeg's name: "yuv420p", ... */
	char audio_profile[12]; /* "LC", "HE-AAC", "HE-AACv2", ... (AAC) */
};

#define FW89_STRUCT_V_VIDEO_STATS 1
struct fw89_video_stats {
	uint32_t shown;   /* frames shown */
	uint32_t dropped; /* frames decoded too late to show, and frames skipped undecoded */
	int32_t av_ms;    /* the last frame shown against the sound: + after it, - before */
	uint32_t decoded; /* 0.27: frames decoded (shown, or decoded too late) */
};

/* A name with a video extension: .3gp .3g2 .3gpp .mp4 .m4v .mov .avi .flv .f4v .mkv .webm,
   and since 0.27 .ts .mts .m2ts .mpg .mpeg .vob .ogv. */
bool fw89_video_name(const char *name);
/* The file starts like a video (MP4/3GP/MOV, AVI, FLV, Matroska; since 0.27 an MPEG transport or
   program stream, Ogg with Theora); MP4 music (M4A) and Ogg sound do not. */
bool fw89_video_probe(const char *path);

/* Opens a file, paused at its start. -ENOPKG (since 0.47): the phone plays videos only with the
   "ffmpeg" library package installed (the S66), and it isn't. -ENOEXEC: that package isn't for
   this firmware. -EAGAIN: a package is being installed or removed. -EBUSY: another video is open.
   Since 0.100 for a picture that needs the "ffmpeg-extra" library package: -ELIBACC, it isn't
   installed; -ELIBBAD, it is, but not for the installed "ffmpeg". */
int fw89_video_open(const char *path, fw89_video **out);
/* 0.55. Flags for one open. SMOOTH permits half/quarter decoding down to a
   160-pixel long side when supported. DIRECT opts an S75 into experimental
   direct display. The app still calls fw89_video_frame_direct for each frame. */
enum fw89_video_flags {
	FW89_VIDEO_SMOOTH = 1,
	FW89_VIDEO_DIRECT = 2,
	/* Silent preview on a worker. Use only view, play, frame, state and close there.
	   A preview never takes the audio device or evicts packages. */
	FW89_VIDEO_PREVIEW = 4
};
int fw89_video_open_ex(const char *path, unsigned flags, fw89_video **out);
/* Whether changing FW89_VIDEO_SMOOTH would change the current decode size. */
bool fw89_video_can_smooth(fw89_video *v);
void fw89_video_close(fw89_video *v);
void fw89_video_info(fw89_video *v, struct fw89_video_info *out);
/* Since 0.100. Why the video plays without its sound when that needs the "ffmpeg-extra" package:
   -ELIBACC or -ELIBBAD, as fw89_video_open. 0: it plays, or there is another reason. */
int fw89_video_sound_error(fw89_video *v);
/* The box the picture fits into and turns (0, or 1: a quarter clockwise); *w and *h get the
   picture's size, which fw89_video_frame fills from then on. */
void fw89_video_view(fw89_video *v, int box_w, int box_h, int turns, int *w, int *h);
int fw89_video_play(fw89_video *v);
int fw89_video_pause(fw89_video *v);
/* To the key frame at or before ms. */
int fw89_video_seek(fw89_video *v, uint32_t ms);
enum fw89_video_state fw89_video_state(fw89_video *v);
uint32_t fw89_video_position(fw89_video *v);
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
int fw89_video_frame_direct(fw89_video *v, fw89_screen *s, fw89_el el, int x, int y, uint32_t *seq);
/* 0.56. Same contract, using ordinary RGB565 panel writes only. Does not
   require or enable YUV conversion. Fall back to fw89_video_frame on -1. */
int fw89_video_frame_rgb_direct(
        fw89_video *v, fw89_screen *s, fw89_el el, int x, int y, uint32_t *seq);
/*
 * Since 0.80. Text over the pictures of fw89_video_frame_direct: a mask of w x h pixels at x, y of
 * the picture, each a gray in RGB565, or 0 for the picture darkened. It stays the app's, unchanged
 * until the next call; NULL ends it. When it can't be drawn, fw89_video_frame_direct returns -1.
 * Negative when this phone's video engine has no such masks. UI thread.
 */
int fw89_video_over(fw89_video *v, const uint16_t *mask, int x, int y, int w, int h);
void fw89_video_stats(fw89_video *v, struct fw89_video_stats *out);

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
int fw89_video_decode_all(const char *path, uint32_t *frames, uint32_t *busy_ms, uint32_t *wall_ms);
