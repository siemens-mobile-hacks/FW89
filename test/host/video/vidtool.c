/* SPDX-License-Identifier: MIT */
/*
 * The video engine (services/video) on the host, for test_video.py.
 *
 *   vidtool info FILE
 *   vidtool frames FILE OUT.raw [W H [TURNS]]
 *       every frame in turn, no clock and no drops, as RGB565 at the view W x H (default: the
 *       decoded size) into OUT.raw
 *   vidtool play FILE OUT.wav LOG [--box W H] [--delay MS] [--seek MS] [--pause AT_MS FOR_MS]
 *                [--limit MS] [--steal AT_MS FILE]
 *       plays in real time with audiod's service (a real-time fake output, test/host/audio)
 *       as the sound and the clock; OUT.wav gets what the output played, LOG one line per shown
 *       frame: "<host ms> <frame ms> <output frames played> <mean luma>"; --steal opens FILE
 *       in audiod at AT_MS, as another app would
 *
 * Every mode prints "key=value" lines: the info, then the stats. Exit status: 0, or the
 * engine's error as a positive errno.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "audiod/audiod.h"
#include "audiod/service.h"
#include "bus/bus.h"
#include "fakeout.h"
#include "video/video.h"

static FILE *out_raw, *out_log;
static unsigned long frames;
static struct fakeout fo;
static int64_t t0;

static int64_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(unsigned int ms) {
	struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};

	nanosleep(&ts, NULL);
}

static void print_info(struct video *v) {
	struct video_info in;

	video_get_info(v, &in);
	printf("container=%s\nvideo=%s\naudio=%s\nw=%d\nh=%d\nsar=%d:%d\nfps_x100=%u\n"
	       "video_bps=%u\naudio_bps=%u\nduration_ms=%u\naudio_rate=%u\naudio_channels=%u\n"
	       "sound=%d\nlowres=%d\n",
	        in.container, in.video, in.audio, in.w, in.h, in.sar_num, in.sar_den, in.fps_x100,
	        in.video_bps, in.audio_bps, in.duration_ms, in.audio_rate, in.audio_channels, in.sound,
	        in.lowres);
}

static void print_stats(struct video *v) {
	struct video_stats st;

	video_get_stats(v, &st);
	printf("decoded=%u\nshown=%u\ndropped=%u\nskipped=%u\nstate=%d\nposition_ms=%u\n", st.decoded,
	        st.shown, st.dropped, st.skipped, (int)video_state(v), video_position(v));
}

static void raw_frame(void *ctx, const uint16_t *px, int w, int h, uint32_t ms) {
	(void)ctx;
	(void)ms;
	fwrite(px, 2, (size_t)w * h, out_raw);
	frames++;
}

static void log_frame(void *ctx, const uint16_t *px, int w, int h, uint32_t ms) {
	uint64_t sum = 0;
	size_t played;

	(void)ctx;
	for (int i = 0; i < w * h; i++) {
		unsigned int p = px[i];
		/* Luma from RGB565, scaled to 0-255. */
		sum += ((p >> 11) * 8 * 77 + ((p >> 5) & 63) * 4 * 150 + (p & 31) * 8 * 29) >> 8;
	}
	pthread_mutex_lock(&fo.mu);
	played = fo.n / 2;
	pthread_mutex_unlock(&fo.mu);
	fprintf(out_log, "%lld %u %zu %u\n", (long long)(now_ms() - t0), ms, played,
	        (unsigned int)(sum / ((uint64_t)w * h)));
	frames++;
}

static int open_video(const char *path, struct video_config *cfg, struct video **v) {
	int err = video_open(path, cfg, v);

	if (err) {
		printf("error=%d\n", err);
		return -err;
	}
	print_info(*v);
	return 0;
}

static int wait_end(struct video *v, unsigned int limit_ms) {
	int64_t until = now_ms() + limit_ms;

	while (now_ms() < until) {
		enum video_state s = video_state(v);
		if (s == VIDEO_ENDED || s == VIDEO_FAILED)
			return 0;
		sleep_ms(10);
	}
	return -ETIMEDOUT;
}

static int cmd_frames(int argc, char **argv) {
	struct video_config cfg = {0};
	struct video *v;
	struct video_info in;
	int w, h, turns = 0, err;

	cfg.every_frame = true;
	cfg.on_frame = raw_frame;
	if ((err = open_video(argv[2], &cfg, &v)))
		return err;
	video_get_info(v, &in);
	w = (in.w + (1 << in.lowres) - 1) >> in.lowres;
	h = (in.h + (1 << in.lowres) - 1) >> in.lowres;
	if (argc >= 6) {
		w = atoi(argv[4]);
		h = atoi(argv[5]);
	}
	if (argc >= 7)
		turns = atoi(argv[6]);
	out_raw = fopen(argv[3], "wb");
	if (!out_raw) {
		video_close(v);
		return 1;
	}
	video_set_view(v, w, h, turns, &w, &h);
	video_play(v);
	err = wait_end(v, 600000);
	video_close(v);
	fclose(out_raw);
	printf("view=%dx%d\nframes=%lu\n", w, h, frames);
	return err ? 1 : 0;
}

static int16_t step_db10(unsigned int s) {
	return (int16_t)(s <= 1 ? -1000 : -30 * (int)(AUDIOD_STEPS - s));
}

static int cmd_play(int argc, char **argv) {
	struct video_config cfg = {0};
	struct audiod_config ac = {0};
	struct video *v;
	struct bus *ui;
	int w = 240, h = 320, err;
	unsigned int seek = 0, pause_at = 0, pause_for = 0, limit = 120000, steal_at = 0;
	const char *steal = NULL;
	char prefix[32], dir[600];

	for (int i = 5; i < argc; i++) {
		if (!strcmp(argv[i], "--box") && i + 2 < argc) {
			w = atoi(argv[++i]);
			h = atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--delay") && i + 1 < argc)
			cfg.decode_delay_ms = (unsigned int)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--seek") && i + 1 < argc)
			seek = (unsigned int)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--pause") && i + 2 < argc) {
			pause_at = (unsigned int)atoi(argv[++i]);
			pause_for = (unsigned int)atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--limit") && i + 1 < argc)
			limit = (unsigned int)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--steal") && i + 2 < argc) {
			steal_at = (unsigned int)atoi(argv[++i]);
			steal = argv[++i];
		} else {
			fprintf(stderr, "unknown option %s\n", argv[i]);
			return 2;
		}
	}
	snprintf(prefix, sizeof(prefix), "/fw89vt%d.", (int)getpid());
	bus_set_prefix(prefix);
	snprintf(dir, sizeof(dir), "%s.settings", argv[3]);
	mkdir(dir, 0755);
	fakeout_init(&fo, 640, true);
	ac.settings_dir = dir;
	ac.out = &fakeout_ops;
	ac.out_ctx = &fo;
	for (unsigned int s = 0; s <= AUDIOD_STEPS; s++)
		ac.step_db10[0][s] = ac.step_db10[1][s] = step_db10(s);
	if ((err = audiod_start(&ac))) {
		fprintf(stderr, "audiod: %d\n", err);
		return 1;
	}
	ui = bus_open(BUS_EP_UI, 0);
	if (!ui) {
		audiod_stop();
		return 1;
	}
	struct audiod_msg m = {0};
	m.u.volume.level = AUDIOD_VOLUME_MAX;
	audiod_client_call(ui, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL, 5000);

	out_log = fopen(argv[4], "w");
	cfg.bus = ui;
	cfg.screen_w = w;
	cfg.screen_h = h;
	cfg.on_frame = log_frame;
	if ((err = open_video(argv[2], &cfg, &v))) {
		bus_close(ui);
		audiod_stop();
		return err;
	}
	video_set_view(v, w, h, 0, &w, &h);
	t0 = now_ms();
	if (seek)
		video_seek(v, seek);
	video_play(v);
	if (pause_for) {
		while (video_position(v) < pause_at && video_state(v) == VIDEO_PLAYING)
			sleep_ms(5);
		video_pause(v);
		fprintf(out_log, "P %lld\n", (long long)(now_ms() - t0));
		sleep_ms(pause_for);
		fprintf(out_log, "R %lld\n", (long long)(now_ms() - t0));
		video_play(v);
	}
	if (steal) {
		while (video_position(v) < steal_at && video_state(v) == VIDEO_PLAYING)
			sleep_ms(5);
		fprintf(out_log, "S %lld %d\n", (long long)(now_ms() - t0),
		        audiod_client_open(ui, steal, 0, 0, 1, 5000));
	}
	err = wait_end(v, limit);
	struct video_info end_info;
	video_get_info(v, &end_info);
	printf("sound_at_end=%d\n", end_info.sound);
	/* The sound's last block. */
	sleep_ms(300);
	print_stats(v);
	struct audiod_debug dbg;
	audiod_debug_stats(&dbg, false);
	printf("underruns=%u\nunderrun_ms=%u\n", dbg.underruns, dbg.underrun_ms);
	video_close(v);
	fclose(out_log);
	bus_close(ui);
	audiod_stop();
	int16_t *pcm;
	size_t n = fakeout_take(&fo, &pcm);
	printf("out_rate=%u\nout_frames=%zu\n", fo.rate, n / 2);
	wav_write(argv[3], pcm, n / 2, 2, fo.rate ? fo.rate : 48000);
	free(pcm);
	fakeout_free(&fo);
	return err ? 1 : 0;
}

int main(int argc, char **argv) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc >= 3 && !strcmp(argv[1], "info")) {
		struct video_config cfg = {.screen_w = 240, .screen_h = 320};
		struct video *v;
		int err = open_video(argv[2], &cfg, &v);
		if (!err)
			video_close(v);
		return err;
	}
	if (argc >= 4 && !strcmp(argv[1], "frames"))
		return cmd_frames(argc, argv);
	if (argc >= 5 && !strcmp(argv[1], "play"))
		return cmd_play(argc, argv);
	fprintf(stderr, "usage: %s info|frames|play FILE ...\n", argv[0]);
	return 2;
}
