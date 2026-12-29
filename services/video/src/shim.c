/* SPDX-License-Identifier: MIT */
/*
 * video/video.h for an image whose engine is in the video package (D131): the "videoengine"
 * library of the video bundle, opened from the apps store with the first open video and closed
 * with the last, so that the store can write while no video plays. Each call goes to the
 * library's function of the same name. Without the package, video_open says -ENOPKG.
 */
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <string.h>

#include <video/video.h>

#define ENGINE "videoengine"

enum {
	F_SET_OPS,
	F_FFMPEG_USE,
	F_OPEN,
	F_CLOSE,
	F_INFO,
	F_SET_VIEW,
	F_PLAY,
	F_PAUSE,
	F_SEEK,
	F_STATE,
	F_POSITION,
	F_FRAME,
	F_STATS,
	F_SET_VUY,
	F_VIEW_SIZE,
	F_FRAME_DIRECT,
#ifdef FW89_DIAGNOSTICS
	F_BENCH_READ, /* application images only */
#endif
	/* A package made before one of these has all that come before it. */
	F_OVER,
	F_SOUND_ERROR,
	F_COUNT
};

static const char *const names[F_COUNT] = {"video_set_library_ops", "video_ffmpeg_use",
        "video_open", "video_close", "video_get_info", "video_set_view", "video_play",
        "video_pause", "video_seek", "video_state", "video_position", "video_frame",
        "video_get_stats", "video_set_vuy", "video_view_size", "video_frame_direct",
#ifdef FW89_DIAGNOSTICS
        "video_bench_read",
#endif
        "video_over", "video_sound_error",
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static const struct video_library_ops *ops;
static void *fn[F_COUNT];
static const void *handle;
static unsigned users;
static char ffmpeg[32];
static bool ffmpeg_set;

void video_set_library_ops(const struct video_library_ops *o) {
	ops = o;
}

int video_ffmpeg_use(const char *package) {
	pthread_mutex_lock(&lock);
	int ret = users ? -EBUSY : 0;
	if (!ret) {
		ffmpeg_set = package != NULL;
		strncpy(ffmpeg, package ? package : "", sizeof(ffmpeg) - 1);
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

#ifdef FW89_DIAGNOSTICS
/* The engine's last record, its seq counted on across loads: a new load starts the library's at 0. */
static struct video_bench bench_last;
static unsigned bench_base;

static void bench_update(void) {
	struct video_bench b;
	((void (*)(struct video_bench *))fn[F_BENCH_READ])(&b);
	b.seq += bench_base;
	bench_last = b;
}

void video_bench_read(struct video_bench *out) {
	pthread_mutex_lock(&lock);
	if (users)
		bench_update();
	*out = bench_last;
	pthread_mutex_unlock(&lock);
}
#endif

/* The library for one more video: 0 or video_library_ops.open's error, with -EAGAIN for a store
   that is busy: video_open's -EBUSY is another video. */
static int hold(void) {
	pthread_mutex_lock(&lock);
	int ret = 0;
	if (!users) {
		ret = -ENOPKG;
		for (unsigned n = F_COUNT; ret && ops && n >= F_OVER; n--) {
			ret = ops->open(ENGINE, names, n, fn, &handle);
			for (unsigned i = n; i < F_COUNT; i++)
				fn[i] = NULL;
		}
		if (ret)
			ret = ret == -EBUSY ? -EAGAIN : ret;
		else {
			((void (*)(const struct video_library_ops *))fn[F_SET_OPS])(ops);
			((int (*)(const char *))fn[F_FFMPEG_USE])(ffmpeg_set ? ffmpeg : NULL);
		}
	}
	if (!ret)
		users++;
	pthread_mutex_unlock(&lock);
	return ret;
}

static void release(void) {
	pthread_mutex_lock(&lock);
	if (users && !--users) {
#ifdef FW89_DIAGNOSTICS
		bench_update();
		bench_base = bench_last.seq;
#endif
		ops->close(handle);
	}
	pthread_mutex_unlock(&lock);
}

int video_open(const char *path, const struct video_config *cfg, struct video **out) {
	*out = NULL;
	int ret = hold();
	if (ret)
		return ret;
	ret = ((int (*)(const char *, const struct video_config *, struct video **))fn[F_OPEN])(
	        path, cfg, out);
	if (ret)
		release();
	return ret;
}

void video_close(struct video *v) {
	if (!v)
		return;
	((void (*)(struct video *))fn[F_CLOSE])(v);
	release();
}

void video_get_info(struct video *v, struct video_info *out) {
	((void (*)(struct video *, struct video_info *))fn[F_INFO])(v, out);
}

void video_set_view(struct video *v, int box_w, int box_h, int turns, int *w, int *h) {
	((void (*)(struct video *, int, int, int, int *, int *))fn[F_SET_VIEW])(v, box_w, box_h, turns,
	        w, h);
}

int video_play(struct video *v) {
	return ((int (*)(struct video *))fn[F_PLAY])(v);
}

int video_pause(struct video *v) {
	return ((int (*)(struct video *))fn[F_PAUSE])(v);
}

int video_seek(struct video *v, uint32_t ms) {
	return ((int (*)(struct video *, uint32_t))fn[F_SEEK])(v, ms);
}

enum video_state video_state(struct video *v) {
	return ((enum video_state (*)(struct video *))fn[F_STATE])(v);
}

uint32_t video_position(struct video *v) {
	return ((uint32_t (*)(struct video *))fn[F_POSITION])(v);
}

int video_frame(struct video *v, uint16_t *dst, int stride, uint32_t *seq) {
	return ((int (*)(struct video *, uint16_t *, int, uint32_t *))fn[F_FRAME])(v, dst, stride, seq);
}

void video_get_stats(struct video *v, struct video_stats *out) {
	((void (*)(struct video *, struct video_stats *))fn[F_STATS])(v, out);
}

void video_set_vuy(struct video *v, bool on) {
	((void (*)(struct video *, bool))fn[F_SET_VUY])(v, on);
}

void video_view_size(struct video *v, int *w, int *h) {
	((void (*)(struct video *, int *, int *))fn[F_VIEW_SIZE])(v, w, h);
}

int video_over(struct video *v, const uint16_t *mask, int x, int y, int w, int h) {
	if (!fn[F_OVER])
		return -ENOSYS;
	return ((int (*)(struct video *, const uint16_t *, int, int, int, int))fn[F_OVER])(
	        v, mask, x, y, w, h);
}

int video_sound_error(struct video *v) {
	return fn[F_SOUND_ERROR] ? ((int (*)(struct video *))fn[F_SOUND_ERROR])(v) : 0;
}

int video_frame_direct(struct video *v, uint32_t *seq,
        int (*send)(void *ctx, const void *px, int w, int h, bool vuy), void *ctx) {
	return ((int (*)(struct video *, uint32_t *, int (*)(void *, const void *, int, int, bool),
	        void *))fn[F_FRAME_DIRECT])(v, seq, send, ctx);
}
