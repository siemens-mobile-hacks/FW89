/* SPDX-License-Identifier: MIT */
/* fw89/video.h on services/video's engine (video/video.h); its sound goes through the UI's bus
   endpoint (sdk_port_bus()). */
#include <fw89/system/video.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/device.h>
#include <fw89/ui.h>
#include <fw89/video.h>
#include <video/video.h>

#include "sdk_port.h"

#ifdef __NuttX__
#include <platform/cpu.h>
#endif

_Static_assert((int)FW89_VIDEO_PAUSED == (int)VIDEO_PAUSED &&
                       (int)FW89_VIDEO_PLAYING == (int)VIDEO_PLAYING &&
                       (int)FW89_VIDEO_ENDED == (int)VIDEO_ENDED &&
                       (int)FW89_VIDEO_FAILED == (int)VIDEO_FAILED,
        "fw89/video.h follows video/video.h");

struct fw89_video {
	struct video *v;
	bool asked; /* fw89_video_frame_direct was the last call before fw89_video_frame */
	bool force_copy;
	bool stale; /* the last picture went to the panel only, not into the app's pixels */
	bool direct;
};

enum { NOTHING, A_VIDEO, A_PREVIEW };
static atomic_uint open_one;
#define PREVIEW_WAIT_MS 2000 /* longer than an app shows one */

/* NOTHING: the caller has the player now. Else what is open. */
static unsigned take(unsigned what) {
	unsigned was = NOTHING;
	atomic_compare_exchange_strong(&open_one, &was, what);
	return was;
}

bool fw89_video_name(const char *name) {
	return video_name(name);
}

int fw89_video_probe(const char *path) {
	uint8_t head[256];
	if (!path)
		return -EINVAL;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	ssize_t n = read(fd, head, sizeof(head));
	int result = n < 0 ? -errno : n && video_magic(head, (size_t)n) ? 0 : -ENOEXEC;
	close(fd);
	return result;
}

struct again {
	const char *path;
	const struct video_config *cfg;
	struct video **v;
	int err;
};

static bool opens(void *ctx) {
	struct again *a = ctx;
	a->err = video_open(a->path, a->cfg, a->v);
	return a->err != -EFBIG && a->err != -ENOMEM;
}

int fw89_video_open(const char *path, uint32_t flags, fw89_video **out) {
	struct video_config cfg = {0};
	int err;

	if (!out)
		return -EINVAL;
	*out = NULL;
	if (!path || !*path || (flags & ~(FW89_VIDEO_REDUCE_SIZE | FW89_VIDEO_DIRECT_DISPLAY | FW89_VIDEO_SILENT_PREVIEW)))
		return -EINVAL;
	bool preview = flags & FW89_VIDEO_SILENT_PREVIEW;
	if (preview && flags != FW89_VIDEO_SILENT_PREVIEW)
		return -EINVAL;
	/* A preview is over soon, at once if its app was just left. */
	unsigned was;
	for (int ms = 0; (was = take(preview ? A_PREVIEW : A_VIDEO)) != NOTHING; ms += 10) {
		if (preview || was != A_PREVIEW || ms >= PREVIEW_WAIT_MS)
			return -EBUSY;
		usleep(10000);
	}
	fw89_video *w = calloc(1, sizeof(*w));
	if (!w) {
		open_one = NOTHING;
		return -ENOMEM;
	}
	if (!preview)
		cfg.bus = sdk_port_bus();
	cfg.smooth = (flags & FW89_VIDEO_REDUCE_SIZE) != 0;
	if (flags & FW89_VIDEO_DIRECT_DISPLAY) {
		const char *model = fw89_device_model();
		w->direct = cfg.direct = !strcmp(model, "S75") || !strcmp(model, "C81");
	}
	cfg.screen_w = preview ? 96 : fw89_theme_size(FW89_SIZE_SCREEN_W);
	cfg.screen_h = preview ? 96 : fw89_theme_size(FW89_SIZE_SCREEN_H);
	err = video_open(path, &cfg, &w->v);
	if (!preview && (err == -EFBIG || err == -ENOMEM)) {
		struct again a = {path, &cfg, &w->v, err};
		sdk_store_make_room("ffmpeg", opens, &a);
		err = a.err;
	}
	if (err) {
		free(w);
		open_one = NOTHING;
		return err;
	}
	*out = w;
	return 0;
}

bool fw89_video_can_reduce_size(fw89_video *w) {
	struct video_info info = {0};
	video_get_info(w->v, &info);
	return info.can_smooth;
}

void fw89_video_close(fw89_video *w) {
	if (!w)
		return;
	video_close(w->v);
	free(w);
	open_one = NOTHING;
}

int fw89_video_sound_error(fw89_video *w) {
	return video_sound_error(w->v);
}

void fw89_video_get_info(fw89_video *w, struct fw89_video_info *out) {
	struct video_info in;

	video_get_info(w->v, &in);
	memset(out, 0, sizeof(*out));
	memcpy(out->container, in.container, sizeof(out->container));
	memcpy(out->video_codec, in.video, sizeof(out->video_codec));
	memcpy(out->audio_codec, in.audio, sizeof(out->audio_codec));
	out->width = in.w;
	out->height = in.h;
	out->frames_per_second_x100 = in.fps_x100;
	out->video_bits_per_second = in.video_bps;
	out->audio_bits_per_second = in.audio_bps;
	out->duration_ms = in.duration_ms;
	out->audio_sample_rate_hz = in.audio_rate;
	out->audio_channels = in.audio_channels;
	out->has_sound = in.sound;
	out->reduced_size = in.lowres > 0;
	_Static_assert(sizeof(out->video_profile) == sizeof(in.profile) &&
	                       sizeof(out->video_level) == sizeof(in.level) &&
	                       sizeof(out->pixel_format) == sizeof(in.pix_fmt) &&
	                       sizeof(out->audio_profile) == sizeof(in.audio_profile),
	        "fw89/video.h's names are video/video.h's");
	memcpy(out->video_profile, in.profile, sizeof(out->video_profile));
	memcpy(out->video_level, in.level, sizeof(out->video_level));
	memcpy(out->pixel_format, in.pix_fmt, sizeof(out->pixel_format));
	memcpy(out->audio_profile, in.audio_profile, sizeof(out->audio_profile));
}

void fw89_video_view(fw89_video *w, int box_w, int box_h, int turns, int *pw, int *ph) {
	video_set_view(w->v, box_w, box_h, turns, pw, ph);
}

int fw89_video_play(fw89_video *w) {
	return video_play(w->v);
}

int fw89_video_pause(fw89_video *w) {
	return video_pause(w->v);
}

int fw89_video_seek(fw89_video *w, uint32_t ms) {
	return video_seek(w->v, ms);
}

enum fw89_video_state fw89_video_get_state(fw89_video *w) {
	return (enum fw89_video_state)video_state(w->v);
}

uint32_t fw89_video_position_ms(fw89_video *w) {
	return video_position(w->v);
}

bool fw89_video_frame(fw89_video *w, uint16_t *px, int stride, uint32_t *seq) {
	/* Called alone the app draws over the picture: the engine goes back to RGB565. */
	if (!w->asked)
		video_set_vuy(w->v, false);
	w->asked = false;
	w->stale = false;
	return video_frame(w->v, px, stride, seq) > 0;
}

struct direct_to {
	fw89_screen *s;
	fw89_element el;
	int x, y;
	enum sdk_video_path path;
};

static int send_direct(void *ctx, const void *px, int w, int h, bool vuy) {
	struct direct_to *d = ctx;
	return sdk_ui_direct_video(d->s, d->el, d->x, d->y, w, h, px, vuy, d->path);
}

static int frame_direct(fw89_video *w, fw89_screen *s, fw89_element el, int x, int y, uint32_t *seq,
        enum sdk_video_path path) {
	struct direct_to d = {s, el, x, y, path};
	int vw, vh, r = -EPERM;

	w->asked = true;
	video_view_size(w->v, &vw, &vh);
	bool yuv = path != SDK_VIDEO_RGB;
	bool ok = vw > 0 && sdk_ui_direct_video(s, el, x, y, vw, vh, NULL, yuv, path) == 0;
	video_set_vuy(w->v, ok && yuv);
	if (ok)
		r = video_frame_direct(w->v, seq, send_direct, &d);
	if (r >= 0) {
		w->stale = w->stale || r == 1;
		return r;
	}
	/* The app's pixels must get the picture the panel shows: the next fw89_video_frame copies
	   it even when nothing new came. */
	if (w->stale)
		*seq = ~*seq;
	return -1;
}

int fw89_video_frame_direct(
        fw89_video *w, fw89_screen *s, fw89_element el, int x, int y, uint32_t *seq) {
	return frame_direct(w, s, el, x, y, seq, w->direct ? SDK_VIDEO_YUV : SDK_VIDEO_DEFAULT);
}

int fw89_video_frame_rgb_direct(
        fw89_video *w, fw89_screen *s, fw89_element el, int x, int y, uint32_t *seq) {
	return frame_direct(w, s, el, x, y, seq, SDK_VIDEO_RGB);
}

int fw89_video_set_text_overlay(fw89_video *w, const uint16_t *mask, int x, int y, int width, int h) {
	return video_over(w->v, mask, x, y, width, h);
}

void fw89_video_get_statistics(fw89_video *w, struct fw89_video_statistics *out) {
	struct video_stats st;

	video_get_stats(w->v, &st);
	out->frames_shown = st.shown;
	out->frames_dropped = st.dropped + st.skipped;
	out->picture_delay_ms = st.av_ms;
	out->frames_decoded = st.decoded;
}

int fw89_video_use_ffmpeg(const char *package) {
	if (take(A_VIDEO) != NOTHING)
		return -EBUSY;
	int err = video_ffmpeg_use(package);
	open_one = NOTHING;
	return err;
}

static void count_frame(void *ctx, const uint16_t *px, int w, int h, uint32_t ms) {
	(void)px, (void)w, (void)h, (void)ms;
	(*(uint32_t *)ctx)++;
}

static uint64_t now_us(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* The CPU's time not waiting, from the governor's counts; the host has none: all of it. */
static uint64_t busy_us(void) {
#ifdef __NuttX__
	struct cpu_snapshot s;
	cpu_stats_snapshot(&s);
	uint64_t idle = 0;
	for (unsigned i = 0; i < CPU_LEVELS; i++)
		idle += s.wait_us[i];
	return s.now_us - idle;
#else
	return now_us();
#endif
}

int fw89_video_decode_all(
        const char *path, uint32_t *frames, uint32_t *busy_ms, uint32_t *wall_ms) {
	struct video_config cfg = {
	        .every_frame = true, .on_frame = count_frame, .on_frame_ctx = frames};
	struct video *v;
	int w, h;

	*frames = *busy_ms = *wall_ms = 0;
	if (take(A_VIDEO) != NOTHING)
		return -EBUSY;
	cfg.screen_w = fw89_theme_size(FW89_SIZE_SCREEN_W);
	cfg.screen_h = fw89_theme_size(FW89_SIZE_SCREEN_H);
	int err = video_open(path, &cfg, &v);
	if (err) {
		open_one = NOTHING;
		return err;
	}
	video_set_view(v, cfg.screen_w, cfg.screen_h, 0, &w, &h);
	uint64_t b0 = busy_us(), t0 = now_us();
	video_play(v);
	enum video_state s;
	while ((s = video_state(v)) == VIDEO_PLAYING)
		usleep(20000);
	*busy_ms = (uint32_t)((busy_us() - b0) / 1000);
	*wall_ms = (uint32_t)((now_us() - t0) / 1000);
	video_close(v);
	open_one = NOTHING;
	return s == VIDEO_ENDED ? 0 : -EIO;
}

void fw89_video_set_view(fw89_video *video, int box_width, int box_height,
        enum fw89_video_rotation rotation, int *width, int *height) {
	video_set_view(video->v, box_width, box_height, rotation, width, height);
}

int fw89_video_copy_frame(fw89_video *video, uint32_t *seq, uint16_t *pixels, size_t stride,
        size_t capacity) {
	if (!video || !seq || !pixels || stride > INT32_MAX)
		return -EINVAL;
	int w, h;
	video_view_size(video->v, &w, &h);
	if (w <= 0 || h <= 0 || stride < (unsigned)w)
		return -EINVAL;
	if (capacity < (unsigned)w || (size_t)(h - 1) > (capacity - (unsigned)w) / stride)
		return -ENOSPC;
	uint32_t current = video->force_copy ? ~*seq : *seq;
	if (!fw89_video_frame(video, pixels, (int)stride, &current))
		return 0;
	*seq = current;
	video->force_copy = false;
	return 1;
}

enum fw89_video_frame_result fw89_video_show_frame(fw89_video *video, fw89_screen *screen,
        fw89_element element, int x, int y, uint32_t *seq) {
	if (!video || !screen || !seq)
		return FW89_VIDEO_FRAME_MUST_COPY;
	uint32_t current = *seq;
	int result = fw89_video_frame_direct(video, screen, element, x, y, &current);
	if (result < 0) {
		video->force_copy = current != *seq;
		return FW89_VIDEO_FRAME_MUST_COPY;
	}
	video->force_copy = false;
	*seq = current;
	return result ? FW89_VIDEO_FRAME_SHOWN : FW89_VIDEO_FRAME_NOT_NEW;
}
