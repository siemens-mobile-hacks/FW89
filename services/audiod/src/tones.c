/* SPDX-License-Identifier: MIT */
/* The stock's tones (doc/hw/srt.md) and a call's own, on the DSP's generator or the PMIC's ringer. */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <time.h>

#include <platform/audio_route.h>
#include <srt/srt.h>

#include "audiod/service.h"
#include "tones.h"

/* The player runs in a thread of its own, its clock driven to the next deadline. The output thread
 * opens and closes the DSP's route; a request that comes while a tone plays ends that one. */
static struct {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	bool pending; /* a tone waits for the thread */
	bool stop;    /* the one that plays is to end */
	bool active;  /* one waits or plays */
	const uint8_t *words;
	size_t n;
	struct srt_route route;
	struct srt_player player;
} srt;

static uint32_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static void srt_ended(void *ctx, enum srt_end end, uint32_t elapsed) {
	(void)ctx;
	if (end != SRT_END_STOPPED)
		printf("audiod: srt tone %s after %lu ms\n",
		       end == SRT_END_DONE ? "ended" : "failed", (unsigned long)elapsed);
}

static int o_gain_get(void *ctx, uint8_t *v) {
	(void)ctx;
	return audio_route_srt_gain_get(v);
}

static int o_mono_get(void *ctx, uint8_t *v) {
	(void)ctx;
	return audio_route_srt_mono_get(v);
}

static int o_gain_set(void *ctx, uint8_t v) {
	(void)ctx;
	return audio_route_srt_gain_set(v);
}

static int o_mono_set(void *ctx, uint8_t v) {
	(void)ctx;
	return audio_route_srt_mono_set(v);
}

static int o_ringer(void *ctx, unsigned int note) {
	(void)ctx;
	return audio_route_srt_ringer(note);
}

static int o_vibra(void *ctx, uint32_t ms) {
	(void)ctx;
	return audiod_vibrate(ms);
}

static int o_dsp_block(void *ctx, const int16_t block[9]) {
	(void)ctx;
	return audio_route_tone(block);
}

static const struct srt_out srt_out = {
        .gain_get = o_gain_get,
        .mono_get = o_mono_get,
        .gain_set = o_gain_set,
        .mono_set = o_mono_set,
        .ringer = o_ringer,
        .vibra = o_vibra,
        .dsp = o_dsp_block,
        .ended = srt_ended,
};

/* The nth record of the stock's table. */
static int tone_at(const uint8_t *table, size_t size, unsigned int index, const uint8_t **words,
        size_t *n) {
	for (size_t at = 0; at < size; index--) {
		int err = srt_record_at(table, size, at, words, n);

		if (err)
			return err;
		if (!index)
			return 0;
		at += 8 + *n * 2;
	}
	return -ENOENT;
}

static bool sounds(const uint8_t *words, size_t n) {
	struct srt_reader r;
	struct srt_event ev;

	srt_reader_init(&r, words, n);
	for (size_t i = 0; i < n && srt_next(&r, &ev) == 1; i++)
		if (ev.type == SRT_EV_NOTE && ev.kind == SRT_NOTE_TONE && ev.freq[0] < SRT_FREQ_LIMIT)
			return true;
	return false;
}

int tones_stock(unsigned int number, const uint8_t **data, size_t *size) {
	const uint8_t *table, *words;
	size_t len, n;
	int err = audio_route_srt_table(&table, &len);

	for (unsigned int i = 0; !err; i++) {
		err = tone_at(table, len, i, &words, &n);
		if (!err && sounds(words, n) && --number == 0) {
			*data = words - 8; /* the record's head */
			*size = 8 + n * 2;
			return 0;
		}
	}
	return -ENOENT;
}

static void play(void) {
	if (srt_player_start(&srt.player, srt.words, srt.n, &srt.route, &srt_out, NULL))
		return;
	uint32_t base = now_ms();

	while (srt.player.active) {
		pthread_mutex_lock(&srt.mu);
		bool interrupted = srt.stop;
		pthread_mutex_unlock(&srt.mu);
		if (interrupted)
			break;
		uint32_t now = now_ms() - base, next = srt_player_next_deadline(&srt.player);

		if (!next || now >= next) {
			srt_player_clock(&srt.player, now, 64);
			continue;
		}
		struct timespec until;

		clock_gettime(CLOCK_MONOTONIC, &until);
		until.tv_sec += (next - now) / 1000;
		until.tv_nsec += (long)((next - now) % 1000) * 1000000L;
		if (until.tv_nsec >= 1000000000L) {
			until.tv_sec++;
			until.tv_nsec -= 1000000000L;
		}
		pthread_mutex_lock(&srt.mu);
		if (!srt.stop)
			pthread_cond_timedwait(&srt.cv, &srt.mu, &until);
		pthread_mutex_unlock(&srt.mu);
	}
	srt_player_stop(&srt.player);
}

static void *srt_thread(void *arg) {
	(void)arg;
	pthread_mutex_lock(&srt.mu);
	for (;;) {
		while (!srt.pending)
			pthread_cond_wait(&srt.cv, &srt.mu);
		srt.pending = false;
		pthread_mutex_unlock(&srt.mu);
		play();
		pthread_mutex_lock(&srt.mu);
		srt.active = false;
		pthread_cond_broadcast(&srt.cv);
	}
	return NULL;
}

static int srt_start(void) {
	static bool ready, started;

	if (started)
		return 0;
	if (!ready) {
		pthread_mutex_init(&srt.mu, NULL);
		pthread_condattr_t attr;
		pthread_condattr_init(&attr);
		pthread_condattr_setclock(&attr, CLOCK_MONOTONIC); /* play()'s deadlines */
		pthread_cond_init(&srt.cv, &attr);
		pthread_condattr_destroy(&attr);
		ready = true;
	}
	pthread_t thread;
	int err = pthread_create(&thread, NULL, srt_thread, NULL);
	started = !err;
	return -err;
}

static int tone_stop(void) {
	pthread_mutex_lock(&srt.mu);
	srt.stop = true;
	pthread_cond_broadcast(&srt.cv);
	while (srt.active)
		pthread_cond_wait(&srt.cv, &srt.mu);
	srt.stop = false;
	pthread_mutex_unlock(&srt.mu);
	return audio_route_tone_close();
}

int tones_play(void *ctx, const struct player_tone *t) {
	static const enum audio_output outputs[] = {[AUDIOD_OUT_SPEAKER] = AUDIO_SPEAKER,
	        [AUDIOD_OUT_HEADSET] = AUDIO_HEADSET,
	        [AUDIOD_OUT_EARPIECE] = AUDIO_EARPIECE};

	(void)ctx;
	const int started = srt_start();
	int err = tone_stop();

	if (!t)
		return err;
	if (started)
		return started;
	srt.route = (struct srt_route){.target = (enum srt_target)t->target, .rise = true};
	srt.words = (const uint8_t *)t->words;
	srt.n = t->n;
	if (!t->words) {
		const uint8_t *table;
		size_t size;

		if (audio_route_srt_table(&table, &size)) {
			printf("audiod: srt: the image carries no stock tones\n");
			return -ENOENT;
		}
		if (!t->number || tone_at(table, size, t->number - 1u, &srt.words, &srt.n)) {
			printf("audiod: srt: no tone %u\n", t->number);
			return -ENOENT;
		}
	}
	const unsigned int step = t->call ? audio_call_step(t->step) : t->step;

	if (t->target != SRT_TARGET_DSP) {
		err = audio_route_srt_level(step, &srt.route.gain);
		if (err)
			return err;
	}
	if (t->target != SRT_TARGET_RINGER) {
		struct audio_tone gen;

		err = audio_route_tone_open(outputs[t->output], step, &gen);
		if (err)
			return err;
		srt.route.dsp_param[0] = gen.param[0];
		srt.route.dsp_param[1] = gen.param[1];
		srt.route.dsp_rate = gen.rate;
		srt.route.dsp_volume = gen.volume;
	}
	pthread_mutex_lock(&srt.mu);
	srt.pending = srt.active = true;
	pthread_cond_broadcast(&srt.cv);
	pthread_mutex_unlock(&srt.mu);
	return 0;
}

bool tones_active(void *ctx) {
	(void)ctx;
	pthread_mutex_lock(&srt.mu);
	bool active = srt.active;
	pthread_mutex_unlock(&srt.mu);
	return active;
}
