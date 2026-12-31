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

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fw89_video fw89_video;

enum fw89_video_rotation {
	FW89_VIDEO_UPRIGHT,
	FW89_VIDEO_TURNED_CLOCKWISE
};
enum fw89_video_frame_result {
	FW89_VIDEO_FRAME_SHOWN,
	FW89_VIDEO_FRAME_NOT_NEW,
	FW89_VIDEO_FRAME_MUST_COPY /* call fw89_video_copy_frame() and draw it yourself */
};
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
	char video_codec[12];    /* "H.264", "MPEG-4", "H.263", "Sorenson", "DivX 3", "MJPEG", "VP8", ... */
	char audio_codec[12];    /* "AAC", "MP3", "AMR-NB", ...; "" without has_sound */
	int width, height;          /* the picture's size in the file */
	uint32_t frames_per_second_x100; /* frames per second times 100; 0 when unknown */
	uint32_t video_bits_per_second, audio_bits_per_second; /* bits per second; 0 when unknown */
	uint32_t duration_ms;          /* 0 when unknown */
	uint32_t audio_sample_rate_hz;
	uint8_t audio_channels;
	bool has_sound;   /* the has_sound plays (false: none, or a codec not decoded) */
	bool reduced_size; /* decoded at half or a quarter size */
	/* 0.33, each "" when unknown. The picture's may be known only once its first frame is
	   decoded: call fw89_video_get_info again for them. */
	char video_profile[24];       /* the picture's: "High", "Advanced Simple", "Main 10", ... */
	char video_level[12];         /* "4.1" (H.264, H.265), "5" (MPEG-4 Part 2), "Main" (MPEG-2) */
	char pixel_format[16];       /* the decoded pictures' format, FFmpeg's name: "yuv420p", ... */
	char audio_profile[12]; /* "LC", "HE-AAC", "HE-AACv2", ... (AAC) */
};

#define FW89_STRUCT_V_VIDEO_STATISTICS 1
struct fw89_video_statistics {
	uint32_t frames_shown;
	uint32_t frames_dropped;
	uint32_t frames_decoded;
	int32_t picture_delay_ms; /* behind the sound; negative: ahead of it */
};

/* The file starts like a video (MP4/3GP/MOV, AVI, FLV, Matroska; since 0.27 an MPEG transport or
   program stream, Ogg with Theora); MP4 music (M4A) and Ogg sound do not. */
int fw89_video_probe(const char *path);

/* Opens a file, paused at its start. -ENOPKG (since 0.47): the phone plays videos only with the
   "ffmpeg" library package installed (the S66), and it isn't. -ENOEXEC: that package isn't for
   this firmware. -EAGAIN: a package is being installed or removed. -EBUSY: another video is open.
   Since 0.100 for a picture that needs the "ffmpeg-extra" library package: -ELIBACC, it isn't
   installed; -ELIBBAD, it is, but not for the installed "ffmpeg". */

/* 0.55. Flags for one open. SMOOTH permits half/quarter decoding down to a
   160-pixel long side when supported. DIRECT opts an S75 into experimental
   direct display. The app still calls fw89_video_frame_direct for each frame. */
enum fw89_video_flags {
	FW89_VIDEO_REDUCE_SIZE = 1,
	FW89_VIDEO_DIRECT_DISPLAY = 2,
	/* Silent preview on a worker. Use only view, play, frame, state and close there.
	   A preview never takes the audio device or evicts packages. */
	FW89_VIDEO_SILENT_PREVIEW = 4
};
int fw89_video_open(const char *path, uint32_t flags, fw89_video **out);
/* Whether changing FW89_VIDEO_REDUCE_SIZE would change the current decode size. */
bool fw89_video_can_reduce_size(fw89_video *v);
void fw89_video_close(fw89_video *v);
void fw89_video_get_info(fw89_video *v, struct fw89_video_info *out);
/* Since 0.100. Why the video plays without its sound when that needs the "ffmpeg-extra" package:
   -ELIBACC or -ELIBBAD, as fw89_video_open. 0: it plays, or there is another reason. */
int fw89_video_sound_error(fw89_video *v);

int fw89_video_play(fw89_video *v);
int fw89_video_pause(fw89_video *v);
/* To the key frame at or before ms. */
int fw89_video_seek(fw89_video *v, uint32_t ms);
enum fw89_video_state fw89_video_get_state(fw89_video *v);
uint32_t fw89_video_position_ms(fw89_video *v);

/*
 * Since 0.80. Text over the pictures of fw89_video_frame_direct: a mask of w x h pixels at x, y of
 * the picture, each a gray in RGB565, or 0 for the picture darkened. It stays the app's, unchanged
 * until the next call; NULL ends it. When it can't be drawn, fw89_video_frame_direct returns -1.
 * Negative when this phone's video engine has no such masks. UI thread.
 */
int fw89_video_set_text_overlay(fw89_video *v, const uint16_t *mask, int x, int y, int w, int h);
void fw89_video_get_statistics(fw89_video *v, struct fw89_video_statistics *out);

void fw89_video_set_view(fw89_video *video, int box_width, int box_height,
        enum fw89_video_rotation rotation, int *width, int *height);
int fw89_video_copy_frame(fw89_video *video, uint32_t *frame_number, uint16_t *pixels,
        size_t stride_pixels, size_t capacity_pixels);
enum fw89_video_frame_result fw89_video_show_frame(fw89_video *video, fw89_screen *screen,
        fw89_element element, int x, int y, uint32_t *frame_number);

#ifdef __cplusplus
}
#endif
