/* SPDX-License-Identifier: MIT */
/* video_open()'s errors when the engine is a library package (services/video/src/shim.c). */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stddef.h>

#include <video/video.h>

static int error, closed;

static int open_library(const char *name, const char *const *names, unsigned n, void **addrs,
        const void **handle) {
	(void)name;
	(void)names;
	(void)n;
	(void)addrs;
	(void)handle;
	return error;
}

static void close_library(const void *handle) {
	(void)handle;
	closed++;
}

static int open_with(int e) {
	struct video *v;
	struct video_config cfg = {0};
	error = e;
	return video_open("/card/a.mp4", &cfg, &v);
}

int main(void) {
	static const struct video_library_ops ops = {open_library, close_library};
	assert(open_with(0) == -ENOPKG); /* no store */
	video_set_library_ops(&ops);
	assert(open_with(-ENOPKG) == -ENOPKG);
	assert(open_with(-ENOMEM) == -ENOMEM);
	assert(open_with(-ENOEXEC) == -ENOEXEC);
	assert(open_with(-EBUSY) == -EAGAIN);
	assert(!closed);
	return 0;
}
