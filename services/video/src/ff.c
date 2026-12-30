/* SPDX-License-Identifier: MIT */
/* Which FFmpeg the engine calls (ff.h): the image's own, or a library package's; and the
   "ffmpeg-extra" package, which adds decoders to the "ffmpeg" one. */
#define FF_TABLE
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "audiod/vorbis_packets.h"
#include "video/video.h"

#include "ff.h"

#ifndef FW89_VIDEO_FFMPEG_BUILTIN
#define FW89_VIDEO_FFMPEG_BUILTIN 1
#endif

#if FW89_VIDEO_FFMPEG_BUILTIN
static const struct ff_api builtin = {
#define FF_INIT(name) .name = name,
	FF_FUNCS(FF_INIT)
#undef FF_INIT
};
#define DEFAULT (&builtin)
#else
#define DEFAULT NULL
#endif

static const char *const names[] = {
#define FF_NAME(name) #name,
	FF_FUNCS(FF_NAME)
#undef FF_NAME
};
#define COUNT (sizeof(names) / sizeof(names[0]))

const struct ff_api *g_ff = DEFAULT;
static struct ff_api from_package;
static const struct video_library_ops *ops;
static const void *handle;
static char current[24];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned users;
static bool for_videos; /* opened by ff_hold, closed with the last video */
static const char *(*extra_use)(bool on);
static const void *extra_handle;

void video_set_library_ops(const struct video_library_ops *o) {
	ops = o;
}

static int use(const char *package);

int video_ffmpeg_use(const char *package) {
	pthread_mutex_lock(&lock);
	int ret = users ? -EBUSY : use(package);
	for_videos = false;
	pthread_mutex_unlock(&lock);
	return ret;
}

static int use(const char *package) {
	int ret = 0;
	if (!package || strcmp(package, current)) {
		if (handle) {
			ops->close(handle);
			handle = NULL;
			current[0] = 0;
			g_ff = DEFAULT;
		}
		if (package) {
			_Static_assert(sizeof(from_package) == COUNT * sizeof(void *), "one pointer each");
			if (!ops)
				ret = -ENOSYS;
			else if (strlen(package) >= sizeof(current))
				ret = -EINVAL;
			else {
				ret = ops->open(package, names, COUNT, (void **)&from_package, &handle);
				if (ret) {
					ret = ops->open(package, names, COUNT - 1, (void **)&from_package, &handle);
					from_package.avcodec_lend_private = NULL;
				}
			}
			if (!ret) {
				strcpy(current, package);
				g_ff = &from_package;
			}
		}
	}
	return ret;
}

int ff_hold(void) {
	pthread_mutex_lock(&lock);
	int ret = 0;
	/* Without FFmpeg built in, the package is opened for the first video and closed after the
	   last: the store can't write while it is open. */
	if (!g_ff && !users) {
		ret = ops ? use("ffmpeg") : -ENOPKG;
		for_videos = !ret;
	}
	if (!ret)
		users++;
	pthread_mutex_unlock(&lock);
	return ret;
}

static void drop_extra(void) {
	if (!extra_handle)
		return;
	extra_use(false);
	ops->close(extra_handle);
	extra_handle = NULL;
}

int ff_hold_extra(void) {
	static const char *const name = "ffmpeg_extra_use";
	int ret = 0;
	pthread_mutex_lock(&lock);
	if (!extra_handle) {
		ret = ops ? ops->open("ffmpeg-extra", &name, 1, (void **)&extra_use, &extra_handle)
		          : -ENOPKG;
		if (ret) {
			extra_handle = NULL;
			ret = ret == -ENOPKG ? -ELIBACC : ret == -ENOEXEC ? -ELIBBAD : ret == -EBUSY ? -EAGAIN : ret;
		} else {
			extra_use(true);
			/* Its decoders went to the FFmpeg it is linked to, which isn't the one in use when
			   that runs from memory or is the benchmark's. */
			if (!g_ff->avcodec_find_decoder(AV_CODEC_ID_HEVC)) {
				drop_extra();
				ret = -ELIBBAD;
			}
		}
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

#ifdef FW89_VIDEO_VORBIS_PACKAGE
static const void *vorbis_handle;
static const struct dec_vorbis_packets *vorbis;

const struct dec_vorbis_packets *ff_hold_vorbis(void) {
	static const char *const name = "dec_vorbis_packets_v1";
	pthread_mutex_lock(&lock);
	if (!vorbis && ops) {
		void *table;
		if (!ops->open("vorbisdec", &name, 1, &table, &vorbis_handle))
			vorbis = table;
	}
	const struct dec_vorbis_packets *api = vorbis;
	pthread_mutex_unlock(&lock);
	return api;
}
#else
const struct dec_vorbis_packets *ff_hold_vorbis(void) {
	return &dec_vorbis_packets_v1;
}
#endif

void ff_release(void) {
	pthread_mutex_lock(&lock);
	if (!--users) {
#ifdef FW89_VIDEO_VORBIS_PACKAGE
		if (vorbis) {
			ops->close(vorbis_handle);
			vorbis = NULL;
			vorbis_handle = NULL;
		}
#endif
		drop_extra();
		if (for_videos)
			use(NULL);
		for_videos = false;
	}
	pthread_mutex_unlock(&lock);
}
