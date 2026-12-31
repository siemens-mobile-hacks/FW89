/* SPDX-License-Identifier: MIT */
/*
 * services/video: the video player's engine (doc/video.md, D77). FFmpeg's demuxers and video
 * decoders on a thread of its own; the sound goes to audiod as a feed (audiod/feed.h) and is
 * the clock; frames late for it are dropped. Frames come out as RGB565 at the size of a view
 * (a box the picture fits into with its aspect kept, optionally turned a quarter).
 *
 * One player at a time (FFmpeg is configured without threads). Calls come from one thread (the
 * UI's); the engine's thread runs between them.
 */
#ifndef FW89_VIDEO_VIDEO_H
#define FW89_VIDEO_VIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct bus;
struct video;

enum video_state {
	VIDEO_PAUSED = 0,
	VIDEO_PLAYING = 1,
	VIDEO_ENDED = 2,
	VIDEO_FAILED = 3, /* a read or decode error, or pictures of a format not shown, stopped it */
};

#ifdef FW89_DIAGNOSTICS
/* The latest completed UI playback, collected after the last picture. */
struct video_bench {
	unsigned seq, ms, decoded, shown, ui, dropped, skipped, late, max_late_ms;
	bool ended, sound;
};
void video_bench_read(struct video_bench *out);
#endif

struct video_info {
	char container[8];    /* "3GP", "MP4", "MOV", "AVI", "FLV", "MKV", "WebM", "TS", "MPEG",
	                         "VOB", "Ogg" */
	char video[12];       /* "H.264", "MPEG-4", "H.263", "Sorenson", "DivX 3", "MJPEG", "VP8"... */
	char audio[12];       /* "AAC", "MP3", "AMR-NB", "AMR-WB", "PCM", "ADPCM", ...; "" for none */
	int w, h;             /* coded size */
	int sar_num, sar_den; /* pixel aspect, 0 when square */
	uint32_t fps_x100;    /* 0 when unknown */
	uint32_t video_bps, audio_bps, duration_ms;
	uint32_t audio_rate;
	uint8_t audio_channels;
	bool sound; /* the sound plays (false: none, a codec FW89 doesn't decode, or audiod is taken) */
	bool can_smooth; /* the two playback modes select different decoder sizes */
	int lowres; /* the decoder's size reduction: 0 full, 1 half, 2 quarter */
	/* The memory estimate the open checked (doc/video.md, "Memory"): the pictures the decoder
	   and the engine hold at most, the decoder's bytes, and the read-ahead, sound feed, views
	   and the rest; the safety margin comes on top. */
	unsigned int est_pictures;
	uint32_t est_decoder, est_buffers;
	/* "" when unknown. The picture's are known for sure only once its decoder has started or
	   shown its first frame: read the info again then. */
	char profile[24];       /* "High", "Advanced Simple", "Main 10", ... */
	char level[12];         /* "4.1" (H.264, H.265), "5" (MPEG-4 Part 2), "Main" (MPEG-2) */
	char pix_fmt[16];       /* FFmpeg's name of the decoded pictures' format: "yuv420p" */
	char audio_profile[12]; /* "LC", "HE-AAC", "HE-AACv2", ... (AAC) */
};

struct video_stats {
	uint32_t decoded, shown, dropped; /* frames */
	uint32_t skipped;                 /* frames the decoder was told to skip (late) */
	int32_t av_ms;                    /* the last shown frame against the clock: + late */
};

struct video_config {
	struct bus *bus;        /* for audiod; NULL: no sound (the system clock) */
	int screen_w, screen_h; /* the largest view, for the decoder's lowres choice */
	int prio;               /* the engine thread's priority; 0: the default */
	/* Tests and tools (test/host/video): every frame shown in turn, without the clock and
	   without drops; a pause after each decoded frame, to fall behind; each shown frame. */
	bool every_frame;
	bool smooth;     /* allow a smaller reconstruction than the display */
	bool direct;     /* reserve room for opt-in VUY display too */
	unsigned int decode_delay_ms;
	void (*on_frame)(void *ctx, const uint16_t *px, int w, int h, uint32_t ms);
	void *on_frame_ctx;
};

/*
 * Opens a file: reads its headers and checks it fits in memory. 0, -ENOENT, -EFBIG (too large
 * for the decoder or the phone's memory, whatever is closed: "Video too large"), -ENOTSUP (no
 * video stream FW89 decodes), -EINVAL (damaged or not a video), -ENOMEM (no room now); when FFmpeg isn't in the image: -ENOPKG (its library
 * package isn't installed), -ENOEXEC (it is, but not for this image) or -EAGAIN (the store is
 * writing); when the picture needs the "ffmpeg-extra" package: -ELIBACC (it isn't installed) or
 * -ELIBBAD (it is, but for another FFmpeg). Paused at the start until video_play().
 */
/* FFmpeg as a library package (D111): the apps store's lookup, which sdk/src/store.c registers.
   open maps library NAME's variables and hot code (counted) and resolves N names into ADDRS: 0,
   -ENOPKG (not installed), -EBUSY (the store is writing), -ENOMEM or -ENOEXEC (not for this
   image). */
struct video_library_ops {
	int (*open)(const char *name, const char *const *names, unsigned n, void **addrs,
	        const void **handle);
	void (*close)(const void *handle);
};
void video_set_library_ops(const struct video_library_ops *ops);
/* Which FFmpeg the next opens call: NULL the image's own, or a library package's name (the
   benchmark, fw89 ffbench). 0, -EBUSY while a video is open, or the lookup's error. */
int video_ffmpeg_use(const char *package);

int video_open(const char *path, const struct video_config *cfg, struct video **out);
void video_close(struct video *v);
void video_get_info(struct video *v, struct video_info *out);
/* Why the sound doesn't play when it needs the "ffmpeg-extra" package: -ELIBACC or -ELIBBAD as from
   video_open(). 0: it plays, or there is another reason. */
int video_sound_error(struct video *v);
/* The box the picture fits into, and turns (0, or 1: a quarter clockwise). *w and *h get the
   picture's size, which frames come in from then on. */
void video_set_view(struct video *v, int box_w, int box_h, int turns, int *w, int *h);
int video_play(struct video *v);
int video_pause(struct video *v);
/* Moves to the key frame at or before ms (the start when there is none). */
int video_seek(struct video *v, uint32_t ms);
enum video_state video_state(struct video *v);
uint32_t video_position(struct video *v);
/* Copies the newest frame into dst (the view's size; stride in pixels) if its number differs
   from *seq, and updates *seq: 1 copied, 0 nothing new. */
int video_frame(struct video *v, uint16_t *dst, int stride, uint32_t *seq);
void video_get_stats(struct video *v, struct video_stats *out);

/*
 * The DIF's colour conversion (prototype "yuv", doc/display-path.md): while on, frames
 * of video-level sources are made as words 0x00YYUUVV instead of RGB565 (video_frame still gives
 * RGB565, converting them on the CPU).
 */
void video_set_vuy(struct video *v, bool on);
/* The picture's size in the current view (0 before video_set_view). */
void video_view_size(struct video *v, int *w, int *h);
/*
 * A mask over the pictures of video_frame_direct, w x h at x, y of the view: a gray in RGB565, or
 * 0 for the darkened picture. NULL ends it. It stays the caller's, unchanged until the next call.
 * -ENOSYS: the engine's package is older. Pictures that aren't VUY, or that the mask doesn't lie
 * in, give -EAGAIN then. From video_frame_direct's thread.
 */
int video_over(struct video *v, const uint16_t *mask, int x, int y, int w, int h);
/*
 * If a new VUY or eligible RGB565 frame is available, call send(ctx, px, w, h, vuy), during
 * which the engine leaves them alone; 1 and *seq updated when send returned 0, send's negative
 * errno otherwise. 0: nothing new. -EAGAIN: use video_frame to composite the picture.
 */
int video_frame_direct(struct video *v, uint32_t *seq,
        int (*send)(void *ctx, const void *px, int w, int h, bool vuy), void *ctx);

/* By the name's extension: .3gp, .3g2, .3gpp, .mp4, .m4v, .mov, .avi, .flv, .f4v, .mkv,
   .webm, .ts, .mts, .m2ts, .mpg, .mpeg, .vob, .ogv. */
bool video_name(const char *name);
/* By the first bytes of a file (head: at least 12 bytes, len of them; a transport stream
   needs 197, Ogg 35). */
bool video_magic(const uint8_t *head, size_t len);

#ifdef __cplusplus
}
#endif

#endif
