/* SPDX-License-Identifier: MIT */
/*
 * aacenc.h in flash images: the encoder is the library "aacenc" of the "codecs" package (D131),
 * opened from the apps store for the first encoder and closed with the last, so that the store can
 * write when nothing encodes.
 */
#include <errno.h>
#include <pthread.h>

#include "audiod/aacenc.h"
#include "audiod/decoder.h"

enum { OPEN, CLOSE, CONFIG, FRAME, NAMES };
static const char *const names[NAMES] = {
        "aacenc_open", "aacenc_close", "aacenc_config", "aacenc_frame"};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static const struct dec_library_ops *ops;
static const void *handle;
static unsigned users;
static struct aacenc *(*lib_open)(unsigned, unsigned, unsigned);
static void (*lib_close)(struct aacenc *);
static size_t (*lib_config)(const struct aacenc *, uint8_t[2]);
static long (*lib_frame)(struct aacenc *, const int16_t *, uint8_t *, size_t);
static bool (*lib_limit)(struct aacenc *, unsigned, unsigned);

void aacenc_set_library_ops(const struct dec_library_ops *o) {
	ops = o;
}

static int hold(void) {
	void *a[NAMES];
	int ret = 0;

	pthread_mutex_lock(&lock);
	if (!users) {
		ret = ops ? ops->open("aacenc", names, NAMES, a, &handle) : -ENOPKG;
		if (!ret) {
			lib_open = (struct aacenc * (*)(unsigned, unsigned, unsigned))(uintptr_t)a[OPEN];
			lib_close = (void (*)(struct aacenc *))(uintptr_t)a[CLOSE];
			lib_config = (size_t (*)(const struct aacenc *, uint8_t[2]))(uintptr_t)a[CONFIG];
			lib_frame = (long (*)(struct aacenc *, const int16_t *, uint8_t *, size_t))(
			        uintptr_t)a[FRAME];
			void *fn = ops->lookup ? ops->lookup(handle, "aacenc_limit") : NULL;
			lib_limit = (bool (*)(struct aacenc *, unsigned, unsigned))(uintptr_t)fn;
		}
	}
	users += !ret;
	pthread_mutex_unlock(&lock);
	return ret;
}

static void release(void) {
	pthread_mutex_lock(&lock);
	if (!--users)
		ops->close(handle);
	pthread_mutex_unlock(&lock);
}

struct aacenc *aacenc_open(unsigned rate, unsigned channels, unsigned bitrate) {
	int ret = hold();
	if (ret) {
		errno = -ret;
		return NULL;
	}
	struct aacenc *e = lib_open(rate, channels, bitrate);
	if (!e) {
		release();
		errno = ENOMEM;
	}
	return e;
}

bool aacenc_limit(struct aacenc *e, unsigned peak, unsigned fixed_bps) {
	return lib_limit && lib_limit(e, peak, fixed_bps);
}

void aacenc_close(struct aacenc *e) {
	if (!e)
		return;
	lib_close(e);
	release();
}

size_t aacenc_config(const struct aacenc *e, uint8_t out[2]) {
	return lib_config(e, out);
}

long aacenc_frame(struct aacenc *e, const int16_t *pcm, uint8_t *out, size_t cap) {
	return lib_frame(e, pcm, out, cap);
}
