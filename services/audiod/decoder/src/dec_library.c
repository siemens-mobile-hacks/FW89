/* SPDX-License-Identifier: MIT */
/*
 * The decoders in the "codecs" package (D131): Ogg Vorbis and AMR-WB (DEC_LIBRARY), dr_flac and
 * PacketVideo's in a library each (DEC_CODEC_LIBRARIES). The image registers stand-ins for the
 * first three under the real backends' names; each stream opens the library from the apps store and
 * forwards to its backend. PacketVideo's decoders are only called through arm_codecs.h. The last stream's close closes the library, so that its code
 * leaves the RAM and the store can write. Without the package (or while the store writes) a stream
 * is declined: DEC_ERR_UNSUPPORTED.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>

#include "arm_codecs.h"
#include "internal.h"

enum { LIB_AMR_WB, LIB_VORBIS, LIB_OLD_VORBIS, LIB_FLAC, LIB_AAC, LIB_MP3, LIBRARIES };
enum { DRFLAC = 0, DRFLAC_FRAMES = 1 }; /* indices of names */
#define NAMES 2

static struct library {
	const char *name, *names[NAMES];
	unsigned n, users;
	void *addrs[NAMES];
	const void *handle;
} libraries[LIBRARIES] = {
        [LIB_AMR_WB] = {.name = "codecs", .names = {"dec_backend_amr_wb"}, .n = 1},
        [LIB_VORBIS] = {.name = "vorbisdec", .names = {"dec_backend_vorbis"}, .n = 1},
        [LIB_OLD_VORBIS] = {.name = "codecs", .names = {"dec_backend_vorbis"}, .n = 1},
#ifdef DEC_CODEC_LIBRARIES
        [LIB_FLAC] = {.name = "flacdec", .names = {"dec_backend_flac", "dec_drflac_frames"}, .n = 2},
        [LIB_AAC] = {.name = "aacdec", .names = {"dec_pvaac"}, .n = 1},
        [LIB_MP3] = {.name = "mp3dec", .names = {"dec_pvmp3"}, .n = 1},
#endif
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static const struct dec_library_ops *ops;

struct proxy {
	const struct dec_backend *b;
	void *state;
	unsigned library;
};

void dec_set_library_ops(const struct dec_library_ops *o) {
	ops = o;
}

/* Export WHICH of the library, held until release(). */
static int hold(unsigned library, unsigned which, void **addr) {
	struct library *l = &libraries[library];
	int ret = -ENOPKG;

	pthread_mutex_lock(&lock);
	if (l->users)
		ret = 0;
	else if (ops)
		ret = ops->open(l->name, l->names, l->n, l->addrs, &l->handle);
	if (!ret) {
		l->users++;
		*addr = l->addrs[which];
	}
	pthread_mutex_unlock(&lock);
	return !ret ? DEC_OK : ret == -ENOMEM ? DEC_ERR_NOMEM : DEC_ERR_UNSUPPORTED;
}

static void release(unsigned library) {
	struct library *l = &libraries[library];

	pthread_mutex_lock(&lock);
	if (l->users && !--l->users)
		ops->close(l->handle);
	pthread_mutex_unlock(&lock);
}

#ifdef DEC_CODEC_LIBRARIES
int dec_pvaac_open(const struct dec_pvaac **d) {
	void *addr;
	int ret = hold(LIB_AAC, 0, &addr);
	if (ret == DEC_OK)
		*d = addr;
	return ret;
}

void dec_pvaac_close(void) {
	release(LIB_AAC);
}

int dec_pvmp3_open(const struct dec_pvmp3 **d) {
	void *addr;
	int ret = hold(LIB_MP3, 0, &addr);
	if (ret == DEC_OK)
		*d = addr;
	return ret;
}

void dec_pvmp3_close(void) {
	release(LIB_MP3);
}

int dec_drflac_open(dec_drflac **d) {
	void *addr;
	int ret = hold(LIB_FLAC, DRFLAC_FRAMES, &addr);
	if (ret == DEC_OK)
		*d = (dec_drflac *)(uintptr_t)addr;
	return ret;
}

void dec_drflac_close(void) {
	release(LIB_FLAC);
}
#endif

static int proxy_open(unsigned library, unsigned which, void *state, const struct dec_reader *rd,
        const struct dec_probe *p) {
	struct proxy *x = state;
	void *addr = NULL;

	int held = hold(library, which, &addr);
	/* Through codecs 1.3 the two file decoders shared a module. Only fall back on a
	   lookup failure, never after the backend has started reading the stream. */
	if (library == LIB_VORBIS && held == DEC_ERR_UNSUPPORTED) {
		library = LIB_OLD_VORBIS;
		held = hold(library, which, &addr);
	}
	if (held)
		return held;
	x->library = library;
	x->b = addr;
	x->state = calloc(1, x->b->state_size);
	int r = x->state ? x->b->open(x->state, rd, p) : DEC_ERR_NOMEM;
	if (r != DEC_OK) {
		free(x->state);
		release(library);
	}
	return r;
}

static int vorbis_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	return proxy_open(LIB_VORBIS, 0, state, rd, p);
}

static int amr_wb_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	return proxy_open(LIB_AMR_WB, 0, state, rd, p);
}

#ifdef DEC_CODEC_LIBRARIES
static int flac_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	return proxy_open(LIB_FLAC, DRFLAC, state, rd, p);
}
#endif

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
	release(x->library);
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

#ifdef DEC_CODEC_LIBRARIES
const struct dec_backend dec_backend_flac = {
        .name = "dr_flac",
        .format = TAGS_FMT_FLAC,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct proxy),
        .open = flac_open,
        .info = proxy_info,
        .decode = proxy_decode,
        .seek = proxy_seek,
        .close = proxy_close,
};
#endif
