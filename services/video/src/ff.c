/* SPDX-License-Identifier: MIT */
/* Which FFmpeg the engine calls (ff.h): the image's own, or a library package's. */
#define FF_TABLE
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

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

void ff_release(void) {
	pthread_mutex_lock(&lock);
	if (!--users && for_videos) {
		use(NULL);
		for_videos = false;
	}
	pthread_mutex_unlock(&lock);
}
