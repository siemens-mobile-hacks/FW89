/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <audiod/aacenc.h>
#include <audiod/capture.h>
#include <encode/encode.h>
#include <fw89/audio.h>
#include <fw89/system/screenrec.h>
#include "recording.h"

#define FRAGMENT (128u * 1024u)
#define RATE     16000u
#define BLOCK    320u

static atomic_bool busy;
bool recording_claim(void) {
	return !atomic_exchange(&busy, true);
}
void recording_release(void) {
	atomic_store(&busy, false);
}

static struct {
	struct fw89_screenrec_config cfg;
	struct enc_picture image;
	struct enc_rec *encoder;
	void *work;
	uint16_t *pixels;
	pthread_t thread;
	fw89_microphone *mic;
	struct aacenc *aac;
	int fd;
	bool monitor, started;
	uint32_t last, submitted, frame_ms;
	atomic_uint ms, bytes, pictures, origin, resumed;
	atomic_bool pending, stop, paused;
	atomic_int error;
} session;

static uint32_t now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec * 1000 + (uint32_t)t.tv_nsec / 1000000;
}

static int write_at(const void *data, size_t len, uint64_t offset, bool seek) {
	const char *p = data;
	while (len) {
		ssize_t n = seek ? pwrite(session.fd, p, len, (off_t)offset) : write(session.fd, p, len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return n < 0 ? -errno : -EIO;
		p += n;
		len -= (size_t)n;
		offset += (size_t)n;
	}
	return 0;
}
static int append(void *ctx, const void *data, size_t len) {
	(void)ctx;
	return write_at(data, len, 0, false);
}
static int rewrite(void *ctx, const void *data, size_t len, uint64_t offset) {
	(void)ctx;
	return write_at(data, len, offset, true);
}
static long sound(void *ctx, const int16_t *pcm, uint8_t *out, size_t cap) {
	return aacenc_frame(ctx, pcm, out, cap);
}

/* Centre the unscaled picture in the codec's 16-pixel grid. RGB565 to
 * studio-range YCbCr, with one chroma sample per block of four pixels. */
static void pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	(void)ctx;
	unsigned step = session.cfg.half ? 2 : 1, w = session.cfg.width, h = session.cfg.height;
	unsigned left = (session.image.width - w / step) / 2,
	         top = (session.image.height - h / step) / 2;
	for (unsigned x = 0; x < session.image.width; x += 2) {
		int u = 0, v = 0;
		for (unsigned j = 0; j < 2; j++) {
			unsigned row = (2 * p + j - top) * step;
			for (unsigned i = 0; i < 2; i++) {
				unsigned col = (x + i - left) * step;
				unsigned c = row < h && col < w ? session.pixels[row * w + col] : 0;
				int r = (int)((c >> 11) * 255 / 31), g = (int)(((c >> 5) & 63) * 255 / 63),
				    b = (int)((c & 31) * 255 / 31);
				(j ? y1 : y0)[x + i] = (uint8_t)(16 + ((66 * r + 129 * g + 25 * b + 128) >> 8));
				u += -38 * r - 74 * g + 112 * b;
				v += 112 * r - 94 * g - 18 * b;
			}
		}
		cb[x / 2] = (uint8_t)(128 + ((u + 512) >> 10));
		cr[x / 2] = (uint8_t)(128 + ((v + 512) >> 10));
	}
}
static void progress(void) {
	struct enc_rec_stats st;
	enc_rec_get_stats(session.encoder, &st);
	session.pictures = st.pictures;
	session.bytes = (unsigned)st.bytes;
}
static int audio_blocks(uint32_t *at) {
	int16_t pcm[BLOCK];
	bool paused = session.paused;
	unsigned ms = session.ms;
	if (session.mic) {
		for (unsigned i = 0; i < 150; i++) {
			uint64_t t;
			long n = fw89_microphone_read(session.mic, 0, &t, pcm, BLOCK);
			if (n < 0)
				return (int)n;
			if (!n)
				break;
			if (paused || !session.pictures)
				continue;
			/* The UI clock advances only on a tick. A microphone block has
			 * its own capture timestamp, including when several arrive at once. */
			unsigned stamp = (unsigned)(t / 1000);
			if ((int32_t)(stamp - session.resumed) < 20)
				continue;
			unsigned end = stamp - session.origin;
			if (end <= *at || end > ms + 500)
				continue;
			int err = enc_rec_sound(session.encoder, pcm, (size_t)n, (uint64_t)end * 1000);
			if (err)
				return err;
			*at = end;
		}
	} else if (session.monitor) {
		if (paused || !session.pictures) {
			while (audiod_monitor_get(pcm, BLOCK)) {
			}
			*at = ms;
		} else
			while (ms - *at >= 20) {
				size_t got = audiod_monitor_get(pcm, BLOCK);
				memset(pcm + got, 0, (BLOCK - got) * sizeof(*pcm));
				*at += 20;
				int err = enc_rec_sound(session.encoder, pcm, BLOCK, (uint64_t)*at * 1000);
				if (err)
					return err;
			}
	}
	return 0;
}
static void *worker(void *arg) {
	(void)arg;
	uint32_t audio_ms = 0, fragments = 0;
	int err = 0;
	while (!err) {
		bool stop = session.stop;
		if (session.pending) {
			err = enc_rec_picture(
			        session.encoder, &session.image, (uint64_t)session.frame_ms * 1000);
			session.pending = false;
			progress();
			struct enc_rec_stats st;
			enc_rec_get_stats(session.encoder, &st);
			if (!err && st.fragments != fragments) {
				fragments = st.fragments;
				if (fsync(session.fd))
					err = -errno;
			}
		}
		if (!err)
			err = audio_blocks(&audio_ms);
		if (stop)
			break;
		struct timespec wait = {0, 10000000};
		nanosleep(&wait, NULL);
	}
	int end = enc_rec_end(session.encoder, (uint64_t)session.ms * 1000);
	progress();
	if (session.mic) {
		fw89_microphone_stop(session.mic);
		session.mic = NULL;
	}
	session.error = err ? err : end;
	return NULL;
}
static void release(void) {
	if (session.monitor)
		audiod_monitor_stop();
	if (session.mic)
		fw89_microphone_stop(session.mic);
	aacenc_close(session.aac);
	free(session.pixels);
	free(session.work);
	memset(&session, 0, sizeof(session));
	recording_release();
}
int fw89_screenrec_start(const struct fw89_screenrec_config *cfg, int fd) {
	if (!cfg || fd < 0 || cfg->quality > 2 || cfg->audio > 3 || !cfg->width || !cfg->height ||
	        cfg->width > 320 || cfg->height > 320)
		return -EINVAL;
	if (!recording_claim())
		return -EALREADY;
	session.cfg = *cfg;
	session.fd = fd;
	unsigned step = cfg->half ? 2 : 1;
	struct enc_rec_config c = {.format = cfg->avi ? ENC_REC_AVI : ENC_REC_MP4,
	        .width = (cfg->width / step + 15) & ~15u,
	        .height = (cfg->height / step + 15) & ~15u,
	        .fps = 15,
	        .qp = 10 - 4 * cfg->quality,
	        .quality = 60 + 15 * cfg->quality,
	        .key_ms = 2000,
	        .write = append,
	        .pwrite = rewrite};
	session.image = (struct enc_picture){c.width, c.height, pair, NULL};
	size_t size = enc_rec_work(&c, FRAGMENT);
	session.work = malloc(size);
	session.pixels = malloc(cfg->width * cfg->height * 2);
	int err = -ENOMEM;
	if (!session.work || !session.pixels)
		goto fail;
	uint8_t asc[2];
	if (cfg->audio) {
		c.rate = RATE;
		c.channels = 1;
		if (!cfg->avi) {
			session.aac = aacenc_open(RATE, 1, 64000);
			if (!session.aac) {
				err = -ENODEV;
				goto fail;
			}
			c.audio_bitrate = 64000;
			c.audio_config = asc;
			c.audio_config_len = aacenc_config(session.aac, asc);
			c.delay = AACENC_DELAY;
			c.aac = sound;
			c.aac_ctx = session.aac;
		}
		if (cfg->audio & 2) {
			err = audiod_monitor_start(cfg->audio == 3);
			if (err)
				goto fail;
			session.monitor = true;
		}
		if (cfg->audio & 1) {
			err = fw89_microphone_start(RATE, 3000, &session.mic);
			if (err)
				goto fail;
		}
	}
	err = enc_rec_begin(&session.encoder, &c, session.work, size, FRAGMENT);
	if (err)
		goto fail;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
#ifdef __NuttX__
	pthread_attr_setstacksize(&attr, 32768);
	struct sched_param sp = {.sched_priority = 95};
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
#endif
	err = -pthread_create(&session.thread, &attr, worker, NULL);
	pthread_attr_destroy(&attr);
	if (!err)
		return 0;
fail:
	release();
	return err;
}
static void stats_get(struct fw89_screenrec_stats *s) {
	s->ms = session.ms;
	s->pictures = session.pictures;
	s->bytes = session.bytes;
}

/* Five by five key symbols in the saved picture only. */
static void mark_key(const struct fw89_key *k) {
	static const unsigned symbols[] = {0x1f8c63f, 0x046108e, 0x1f0fe1f, 0x1f0fc3f, 0x118fc21,
	        0x1f87c3f, 0x1f87e3f, 0x1f08888, 0x1f8fe3f, 0x1f8fc3f, 0x0a23e8a, 0x0afabea};
	static const unsigned roles[] = {0, 0x108421f, 0x1e8fa51, 0x0115440, 0x0475444, 0x04255c4,
	        0x0447c44, 0x0417d04, 0x1151151, 0, 0x0f4a718, 0x10c7310, 0x0427c84, 0x0007c00,
	        0x0e88231, 0x1f8d63f};
	unsigned bits = k->code >= FW89_KEY_CODE_0 && k->code <= FW89_KEY_CODE_HASH
	                        ? symbols[k->code - FW89_KEY_CODE_0]
	                : k->role < FW89_KEY_ROLE_COUNT ? roles[k->role]
	                                            : 0;
	if (!bits || session.cfg.width < 24 || session.cfg.height < 24)
		return;
	for (unsigned y = 0; y < 20; y++)
		for (unsigned x = 0; x < 20; x++) {
			bool ink = x >= 2 && x < 17 && y >= 2 && y < 17 &&
			           (bits & (1u << (24 - 5 * ((y - 2) / 3) - (x - 2) / 3)));
			if (k->type == FW89_KEY_LONG_PRESS && y == 18)
				ink = true;
			session.pixels[(session.cfg.height - 24 + y) * session.cfg.width + session.cfg.width -
			               24 + x] = ink ? 0xffff : 0;
		}
}
int fw89_screenrec_update(const uint16_t *pixels, bool paused, struct fw89_screenrec_stats *stats,
        const struct fw89_key *key) {
	if (!session.work)
		return -EINVAL;
	uint32_t now = now_ms();
	if (session.started && !session.paused)
		session.ms += now - session.last;
	if (!paused && (!session.started || session.paused)) {
		session.origin = now - session.ms;
		session.resumed = now;
	}
	session.last = now;
	session.paused = paused;
	stats_get(stats);
	if (session.error)
		return session.error;
	if (!paused && pixels && !session.pending) {
		size_t n = session.cfg.width * session.cfg.height * 2;
		if (key || !session.started || session.ms - session.submitted >= 1000 ||
		        memcmp(pixels, session.pixels, n)) {
			memcpy(session.pixels, pixels, n);
			if (key)
				mark_key(key);
			session.started = true;
			session.submitted = session.frame_ms = session.ms;
			session.pending = true;
		}
	}
	return 0;
}

int fw89_screenrec_stop(struct fw89_screenrec_stats *stats) {
	if (!session.work)
		return -EINVAL;
	session.stop = true;
	pthread_join(session.thread, NULL);
	stats_get(stats);
	int err = session.error;
	release();
	return err;
}
