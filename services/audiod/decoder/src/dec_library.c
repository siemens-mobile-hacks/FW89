/* SPDX-License-Identifier: MIT */
/*
 * Ogg Vorbis and AMR-WB in the "codecs" library package (DEC_LIBRARY, D131). The image registers
 * these stand-ins under the real backends' names; each stream opens the library from the apps
 * store and forwards to its backend, and the last stream's close closes it, so that the store
 * can write while neither plays. Without the package (or while the store writes) they decline
 * the stream: DEC_ERR_UNSUPPORTED.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>

#include "internal.h"

#define LIBRARY "codecs"

enum { VORBIS, AMR_WB, COUNT };

static const char *const names[COUNT] = {"dec_backend_vorbis", "dec_backend_amr_wb"};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static const struct dec_library_ops *ops;
static const struct dec_backend *real[COUNT];
static const void *handle;
static unsigned users;

struct proxy {
	const struct dec_backend *b;
	void *state;
};

void dec_set_library_ops(const struct dec_library_ops *o) {
	ops = o;
}

static int hold(unsigned which, const struct dec_backend **b) {
	int ret = 0;

	pthread_mutex_lock(&lock);
	if (!users && ops) {
		void *addrs[COUNT];
		ret = ops->open(LIBRARY, names, COUNT, addrs, &handle);
		if (ret == 0) {
			for (unsigned i = 0; i < COUNT; i++)
				real[i] = addrs[i];
			users = 1;
		}
	} else if (users)
		users++;
	if (users)
		*b = real[which];
	else if (ret != -ENOMEM)
		ret = DEC_ERR_UNSUPPORTED;
	else
		ret = DEC_ERR_NOMEM;
	pthread_mutex_unlock(&lock);
	return ret;
}

static void release(void) {
	pthread_mutex_lock(&lock);
	if (users && !--users)
		ops->close(handle);
	pthread_mutex_unlock(&lock);
}

static int proxy_open(unsigned which, void *state, const struct dec_reader *rd,
        const struct dec_probe *p) {
	struct proxy *x = state;

	int held = hold(which, &x->b);
	if (held)
		return held;
	x->state = calloc(1, x->b->state_size);
	int r = x->state ? x->b->open(x->state, rd, p) : DEC_ERR_NOMEM;
	if (r != DEC_OK) {
		free(x->state);
		release();
	}
	return r;
}

static int vorbis_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	return proxy_open(VORBIS, state, rd, p);
}

static int amr_wb_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	return proxy_open(AMR_WB, state, rd, p);
}

static void proxy_info(void *state, struct dec_info *out) {
	struct proxy *x = state;
	x->b->info(x->state, out);
}

static long proxy_decode(void *state, int16_t *pcm, size_t max) {
	struct proxy *x = state;
	return x->b->decode(x->state, pcm, max);
}

static long proxy_seek(void *state, uint32_t ms) {
	struct proxy *x = state;
	return x->b->seek(x->state, ms);
}

static void proxy_close(void *state) {
	struct proxy *x = state;
	x->b->close(x->state);
	free(x->state);
	release();
}

const struct dec_backend dec_backend_vorbis = {
        .name = "tremor",
        .format = TAGS_FMT_VORBIS,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct proxy),
        .open = vorbis_open,
        .info = proxy_info,
        .decode = proxy_decode,
        .seek = proxy_seek,
        .close = proxy_close,
};

const struct dec_backend dec_backend_amr_wb = {
        .name = "opencore-amrwb",
        .format = TAGS_FMT_AMR_WB,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct proxy),
        .open = amr_wb_open,
        .info = proxy_info,
        .decode = proxy_decode,
        .seek = proxy_seek,
        .close = proxy_close,
};
