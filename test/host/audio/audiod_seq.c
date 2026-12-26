/* SPDX-License-Identifier: MIT */
/*
 * Drives audiod's player through a sequence of requests on an output with direct output
 * (fakedirect.c) and the C models of the DSP's MP3, AAC and FLAC decoders (test_audiod_seq.py):
 *
 *   audiod_seq OUT.wav COMMAND...
 *
 *   open=FILE     the current track, paused         next=FILE   the preloaded next track
 *   play, pause, cancel (the next track), beep      seek=MS
 *   decoded=N     waits until N source frames are decoded
 *   limit=N       the output takes N more frames and then waits for release or idle
 *   played=N      waits until the output has N frames
 *   release       lets the output run
 *   stopped       waits until the output is stopped, as a pause does
 *   idle          releases it and waits until nothing plays
 *   wireless=HZ   a wireless output that takes only this rate (0: the loudspeaker again)
 *                 while something plays on it: it has gone, and the output fails with -ENOTCONN
 *   returns=1|0   a wireless output that has gone comes back: the music waits for it
 *   fail=N:ERRNO  the DSP fails from N frames on, inside a FLAC frame too
 *   passthrough=N the output takes a file's own AAC frames up to N bit/s (0: none)
 *   wait=MS       lets the decoder run
 *   ring=MS       first of all: the PCM ring's size, 2000
 *   queue=N       before play: the output queues N blocks and gives back what isn't heard yet; no
 *                 direct output
 *   heard=N       lets that output take N frames, waits until its queue is full again behind them
 *                 (or the track has ended), and prints how many it has
 *   volume=N      eq=N (dB in every band)
 *   output=0|1    the loudspeaker or the wired headset
 *   call=1|0      a call begins or ends
 *   clear         forgets what the output has collected so far
 *
 * Prints each command's result with the player's state, each event, and what the output collected.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "flacmodel.h"
#include "fakeout.h"

void mp3model_init(unsigned refuse_every);
void aacmodel_init(unsigned refuse_every, const char *dump_path);
void fakedirect_ops(struct player_out_ops *ops);
void fakedirect_fail(size_t frames, int err);
void fakedirect_unready(size_t from, size_t to);
void fakedirect_passthrough(unsigned int limit);

#define WAIT_MS 60000

static unsigned int wireless;
static unsigned int sink; /* the wireless output that plays: only the output thread's */
static struct player_out_ops direct;

static unsigned int preferred_rate(void) {
	return __atomic_load_n(&wireless, __ATOMIC_SEQ_CST);
}

/* The rate check of out_dsp.c's o_start(). */
static int start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
	unsigned int need = preferred_rate();

	sink = need;
	return need && rate != need ? -EINVAL : fakeout_ops.start(ctx, rate, output, step);
}

static bool returning;

static bool sink_returns(bool started) {
	return !started && __atomic_load_n(&returning, __ATOMIC_SEQ_CST);
}

static bool sink_gone(void) {
	return sink && preferred_rate() != sink;
}

static int sink_write(void *ctx, const int16_t *samples, size_t n) {
	return sink_gone() ? -ENOTCONN : fakeout_ops.write(ctx, samples, n);
}

static int sink_granule(void *ctx, const struct dec_direct_granule *g, unsigned int *cookie,
        unsigned int *sent) {
	return sink_gone() ? -ENOTCONN : direct.direct_granule(ctx, g, cookie, sent);
}

/* With samples left in the DSP's FIFO, as after every second MP3 granule. */
static int sink_end(void *ctx) {
	return sink_gone() ? -ENOTCONN : direct.direct_end(ctx);
}

static int voice(void *ctx, const struct player_voice *v) {
	(void)ctx;
	printf("voice=%d\n", v->level != 0);
	return 0;
}

static void sleep_ms(long ms) {
	nanosleep(&(struct timespec){ms / 1000, ms % 1000 * 1000000L}, NULL);
}

static void on_event(void *arg, uint16_t type, const struct audiod_msg *m, size_t len) {
	(void)arg;
	(void)len;
	if (type == AUDIOD_EVT_TRACK)
		printf("event=track track=%u rate=%u gapless=%u\n", (unsigned)m->u.track.track,
		        (unsigned)m->u.track.out_rate, m->u.track.gapless);
	else if (type == AUDIOD_EVT_END)
		printf("event=end track=%u\n", (unsigned)m->u.end.track);
	else if (type == AUDIOD_EVT_ERROR)
		printf("event=error track=%u error=%d\n", (unsigned)m->u.error.track, (int)m->u.error.error);
}

static size_t collected(struct fakeout *f) {
	pthread_mutex_lock(&f->mu);
	size_t n = f->n / 2;
	pthread_mutex_unlock(&f->mu);
	return n;
}

static bool stopped(struct fakeout *f) {
	pthread_mutex_lock(&f->mu);
	bool off = f->starts == f->stops;
	pthread_mutex_unlock(&f->mu);
	return off;
}

int main(int argc, char **argv) {
	static struct flacmodel flac;
	const struct dec_flac_dsp_ops flac_ops = {.frame = flacmodel_frame, .ctx = &flac};
	struct player_config pc = {0};
	struct player_out_ops ops;
	struct fakeout fo;
	struct player *p;

	if (argc < 3)
		return 2;
	setvbuf(stdout, NULL, _IOLBF, 0);
	dec_register_arm();
	mp3model_init(0);
	aacmodel_init(0, NULL);
	dec_flac_dsp_init(&flac_ops);
	dec_register(&dec_backend_flac_dsp);
	fakedirect_ops(&direct);
	ops = direct;
	ops.preferred_rate = preferred_rate;
	ops.start = start;
	ops.write = sink_write;
	ops.direct_granule = sink_granule;
	ops.direct_end = sink_end;
	ops.voice = voice;
	fakeout_queue_ops(&ops);
	fakeout_init(&fo, 640, false);
	for (unsigned int s = 0; s <= AUDIOD_STEPS; s++)
		pc.step_db10[0][s] = pc.step_db10[1][s] =
		        (int16_t)(s <= 1 ? -1000 : -30 * (int)(AUDIOD_STEPS - s));
	pc.out = &ops;
	pc.out_ctx = &fo;
	pc.offline = true;
	pc.sink_returns = sink_returns;
	pc.event = on_event;
	bool ring = !strncmp(argv[2], "ring=", 5);
	if (ring)
		pc.ring_ms = (unsigned int)strtoul(argv[2] + 5, NULL, 0);
	if (player_create(&pc, &p) != 0)
		return 1;
	player_set_volume(p, AUDIOD_VOLUME_MAX);
	for (int i = 2 + ring; i < argc; i++) {
		char *arg = strchr(argv[i], '=');
		size_t len = arg ? (size_t)(arg - argv[i]) : strlen(argv[i]);
		unsigned long n = arg ? strtoul(++arg, NULL, 0) : 0;
		struct audiod_status st;
		struct player_stats ps;
		int err = 0;

		player_status(p, &st);
#define IS(name) (len == strlen(name) && !strncmp(argv[i], name, len))
		if (IS("open")) {
			err = player_open(p, 0, arg, 0, false);
		} else if (IS("next")) {
			err = player_open(p, 1, arg, st.track, false);
		} else if (IS("play")) {
			err = player_play(p);
		} else if (IS("pause")) {
			err = player_pause(p);
		} else if (IS("cancel")) {
			err = player_cancel_next(p, st.track);
		} else if (IS("beep")) {
			err = player_beep(p, AUDIOD_BEEP_CONFIRM);
		} else if (IS("seek")) {
			err = player_seek(p, (uint32_t)n);
		} else if (IS("wireless")) {
			__atomic_store_n(&wireless, (unsigned int)n, __ATOMIC_SEQ_CST);
		} else if (IS("returns")) {
			__atomic_store_n(&returning, n != 0, __ATOMIC_SEQ_CST);
		} else if (IS("fail")) {
			char *e = arg ? strchr(arg, ':') : NULL;
			fakedirect_fail(n, e ? -atoi(e + 1) : 0);
		} else if (IS("passthrough")) {
			fakedirect_passthrough((unsigned int)n);
		} else if (IS("wait")) {
			sleep_ms((unsigned int)n);
		} else if (IS("queue")) {
			fakedirect_unready(0, SIZE_MAX);
			fo.depth = n * fo.block / 2;
		} else if (IS("heard")) {
			fakeout_hear(&fo, n);
			err = -1;
			for (int w = 0; err && w < WAIT_MS; w += 5)
				if (collected(&fo) + fo.block / 2 > n + fo.depth || (fo.starts && stopped(&fo)))
					err = 0;
				else
					sleep_ms(5);
			printf("queued=%zu\n", collected(&fo) - n);
		} else if (IS("volume")) {
			err = player_set_volume(p, (unsigned int)n);
		} else if (IS("eq")) {
			int8_t gains[AUDIOD_EQ_BANDS];

			memset(gains, arg ? atoi(arg) : 0, sizeof(gains));
			err = player_set_eq(p, AUDIOD_EQ_CUSTOM, gains);
		} else if (IS("output")) {
			err = player_set_output(p, (unsigned int)n);
		} else if (IS("call")) {
			player_voice(p, n != 0, AUDIOD_OUT_EARPIECE, false);
		} else if (IS("decoded")) {
			err = -1;
			for (int w = 0; err && w < WAIT_MS; w += 5) {
				player_get_stats(p, &ps);
				if (ps.decoded_frames >= n)
					err = 0;
				else
					sleep_ms(5);
			}
		} else if (IS("limit")) {
			fakeout_limit(&fo, n);
		} else if (IS("played")) {
			err = -1;
			for (int w = 0; err && w < WAIT_MS; w += 5)
				if (collected(&fo) >= n)
					err = 0;
				else
					sleep_ms(5);
		} else if (IS("stopped")) {
			err = -1;
			for (int w = 0; err && w < WAIT_MS; w += 5)
				if (stopped(&fo))
					err = 0;
				else
					sleep_ms(5);
		} else if (IS("release")) {
			fakeout_unlimit(&fo);
		} else if (IS("idle")) {
			fakeout_unlimit(&fo);
			fakeout_hear(&fo, SIZE_MAX);
			err = player_wait_idle(p, 20000);
		} else if (IS("clear")) {
			pthread_mutex_lock(&fo.mu);
			fo.n = 0;
			pthread_mutex_unlock(&fo.mu);
		} else {
			fprintf(stderr, "unknown command %s\n", argv[i]);
			return 2;
		}
		if (!IS("heard") && !IS("play") && !IS("stopped"))
			fakeout_step(&fo);
		player_status(p, &st);
		printf("%.*s=%d state=%u track=%u rate=%u position=%u duration=%u next=%u\n", (int)len, argv[i],
		        err, st.state, (unsigned)st.track, (unsigned)st.out_rate, (unsigned)st.position_ms,
		        (unsigned)st.duration_ms, st.has_next);
	}
	struct player_stats ps;
	int16_t *pcm;

	player_get_stats(p, &ps);
	player_destroy(p);
	size_t n = fakeout_take(&fo, &pcm);
	int err = wav_write(argv[1], pcm, n / 2, 2, fo.rate ? fo.rate : 44100);
	printf("frames=%zu direct_frames=%llu starts=%u output=%u\n", n / 2,
	        (unsigned long long)ps.direct_frames, fo.starts, fo.output);
	free(pcm);
	fakeout_free(&fo);
	return err ? 1 : 0;
}
