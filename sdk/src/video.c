/* SPDX-License-Identifier: MIT */
/* fw89/video.h on services/video's engine (video/video.h); its sound goes through the UI's bus
   endpoint (sdk_port_bus()). */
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
	bool stale; /* the last picture went to the panel only, not into the app's pixels */
	bool direct;
};

static atomic_uint open_one;

bool fw89_video_name(const char *name) {
	return video_name(name);
}

bool fw89_video_probe(const char *path) {
	uint8_t head[256]; /* a transport stream's second sync byte, Ogg's codec */
	int fd = open(path, O_RDONLY);

	if (fd < 0)
		return false;
	ssize_t n = read(fd, head, sizeof(head));
	close(fd);
	return n > 0 && video_magic(head, (size_t)n);
}

int fw89_video_open(const char *path, fw89_video **out) {
	return fw89_video_open_ex(path, 0, out);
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

int fw89_video_open_ex(const char *path, unsigned flags, fw89_video **out) {
	struct video_config cfg = {0};
	int err;

	*out = NULL;
	if (!path || !*path || (flags & ~(FW89_VIDEO_SMOOTH | FW89_VIDEO_DIRECT | FW89_VIDEO_PREVIEW)))
		return -EINVAL;
	bool preview = flags & FW89_VIDEO_PREVIEW;
	if (preview && flags != FW89_VIDEO_PREVIEW)
		return -EINVAL;
	if (atomic_exchange(&open_one, true))
		return -EBUSY;
	fw89_video *w = calloc(1, sizeof(*w));
	if (!w) {
		open_one = false;
		return -ENOMEM;
	}
	if (!preview)
		cfg.bus = sdk_port_bus();
	cfg.smooth = (flags & FW89_VIDEO_SMOOTH) != 0;
	if (flags & FW89_VIDEO_DIRECT) {
		struct fw89_device dev;
		fw89_device_info(&dev);
		w->direct = cfg.direct = !strcmp(dev.model, "S75") || !strcmp(dev.model, "C81");
	}
	cfg.screen_w = preview ? 96 : fw89_ui_size(FW89_SIZE_SCREEN_W);
	cfg.screen_h = preview ? 96 : fw89_ui_size(FW89_SIZE_SCREEN_H);
	err = video_open(path, &cfg, &w->v);
	if (!preview && (err == -EFBIG || err == -ENOMEM)) {
		struct again a = {path, &cfg, &w->v, err};
		sdk_store_make_room("ffmpeg", opens, &a);
		err = a.err;
	}
	if (err) {
		free(w);
		open_one = false;
		return err;
	}
	*out = w;
	return 0;
}

bool fw89_video_can_smooth(fw89_video *w) {
	struct video_info info = {0};
	video_get_info(w->v, &info);
	return info.can_smooth;
}

void fw89_video_close(fw89_video *w) {
	if (!w)
		return;
	video_close(w->v);
	free(w);
	open_one = false;
}

int fw89_video_sound_error(fw89_video *w) {
	return video_sound_error(w->v);
}

void fw89_video_info(fw89_video *w, struct fw89_video_info *out) {
	struct video_info in;

	video_get_info(w->v, &in);
	memset(out, 0, sizeof(*out));
	memcpy(out->container, in.container, sizeof(out->container));
	memcpy(out->video, in.video, sizeof(out->video));
	memcpy(out->audio, in.audio, sizeof(out->audio));
	out->w = in.w;
	out->h = in.h;
	out->fps_x100 = in.fps_x100;
	out->video_bps = in.video_bps;
	out->audio_bps = in.audio_bps;
	out->duration_ms = in.duration_ms;
	out->audio_rate = in.audio_rate;
	out->audio_channels = in.audio_channels;
	out->sound = in.sound;
	out->reduced = in.lowres > 0;
	_Static_assert(sizeof(out->profile) == sizeof(in.profile) &&
	                       sizeof(out->level) == sizeof(in.level) &&
	                       sizeof(out->pix_fmt) == sizeof(in.pix_fmt) &&
	                       sizeof(out->audio_profile) == sizeof(in.audio_profile),
	        "fw89/video.h's names are video/video.h's");
	memcpy(out->profile, in.profile, sizeof(out->profile));
	memcpy(out->level, in.level, sizeof(out->level));
	memcpy(out->pix_fmt, in.pix_fmt, sizeof(out->pix_fmt));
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

enum fw89_video_state fw89_video_state(fw89_video *w) {
	return (enum fw89_video_state)video_state(w->v);
}

uint32_t fw89_video_position(fw89_video *w) {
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
	fw89_el el;
	int x, y;
	enum sdk_video_path path;
};

static int send_direct(void *ctx, const void *px, int w, int h, bool vuy) {
	struct direct_to *d = ctx;
	return sdk_ui_direct_video(d->s, d->el, d->x, d->y, w, h, px, vuy, d->path);
}

static int frame_direct(fw89_video *w, fw89_screen *s, fw89_el el, int x, int y, uint32_t *seq,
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
        fw89_video *w, fw89_screen *s, fw89_el el, int x, int y, uint32_t *seq) {
	return frame_direct(w, s, el, x, y, seq, w->direct ? SDK_VIDEO_YUV : SDK_VIDEO_DEFAULT);
}

int fw89_video_frame_rgb_direct(
        fw89_video *w, fw89_screen *s, fw89_el el, int x, int y, uint32_t *seq) {
	return frame_direct(w, s, el, x, y, seq, SDK_VIDEO_RGB);
}

int fw89_video_over(fw89_video *w, const uint16_t *mask, int x, int y, int width, int h) {
	return video_over(w->v, mask, x, y, width, h);
}

void fw89_video_stats(fw89_video *w, struct fw89_video_stats *out) {
	struct video_stats st;

	video_get_stats(w->v, &st);
	out->shown = st.shown;
	out->dropped = st.dropped + st.skipped;
	out->av_ms = st.av_ms;
	out->decoded = st.decoded;
}

int fw89_video_use_ffmpeg(const char *package) {
	if (atomic_exchange(&open_one, true))
		return -EBUSY;
	int err = video_ffmpeg_use(package);
	open_one = false;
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
	if (atomic_exchange(&open_one, true))
		return -EBUSY;
	cfg.screen_w = fw89_ui_size(FW89_SIZE_SCREEN_W);
	cfg.screen_h = fw89_ui_size(FW89_SIZE_SCREEN_H);
	int err = video_open(path, &cfg, &v);
	if (err) {
		open_one = false;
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
	open_one = false;
	return s == VIDEO_ENDED ? 0 : -EIO;
}
