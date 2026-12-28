/* SPDX-License-Identifier: MIT */
/* video_open()'s errors when the engine is a library package (services/video/src/shim.c). */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <string.h>

#include <video/video.h>

static int error, closed;
static unsigned exported; /* the functions a package of an older engine has, 0: all */
static bool opened;

static int engine_open(const char *path, const struct video_config *cfg, struct video **out) {
	(void)path;
	(void)cfg;
	*out = (struct video *)&opened;
	opened = true;
	return 0;
}

static int sound_error(struct video *v) {
	(void)v;
	return -ELIBACC;
}

static int nothing(void) {
	return 0;
}

static void *function(const char *name) {
	return !strcmp(name, "video_open")          ? (void *)engine_open
	       : !strcmp(name, "video_sound_error") ? (void *)sound_error
	                                            : (void *)nothing;
}

/* The shim with an engine of N functions, 0: this one: video_sound_error()'s answer. */
static int engine_of(unsigned n) {
	struct video *v;
	struct video_config cfg = {0};
	error = 0;
	exported = n;
	opened = false;
	assert(video_open("/card/a.mp4", &cfg, &v) == 0 && opened);
	int err = video_sound_error(v), over = video_over(v, NULL, 0, 0, 0, 0);
	assert(over == (n == 16 ? -ENOSYS : 0));
	video_close(v);
	return err;
}

static int open_library(const char *name, const char *const *names, unsigned n, void **addrs,
        const void **handle) {
	(void)name;
	if (exported && n > exported)
		return -ENOEXEC;
	for (unsigned i = 0; !error && i < n; i++)
		addrs[i] = function(names[i]);
	*handle = &error;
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
	assert(engine_of(0) == -ELIBACC);
	assert(engine_of(17) == 0); /* before video_sound_error */
	assert(engine_of(16) == 0); /* before video_over */
	assert(closed == 3);
	return 0;
}
