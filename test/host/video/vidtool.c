/* SPDX-License-Identifier: MIT */
/*
 * The video engine (services/video) on the host, for test_video.py.
 *
 *   vidtool info FILE [SCREEN_W SCREEN_H]
 *   vidtool frames FILE OUT.raw [W H [TURNS]] [--smooth]
 *       every frame in turn, no clock and no drops, as RGB565 at the view W x H (default: the
 *       decoded size) into OUT.raw
 *   vidtool play FILE OUT.wav LOG [--box W H] [--delay MS] [--stall AT_MS FOR_MS] [--capture FILE]
 *                [--seek MS] [--pause AT_MS FOR_MS] [--limit MS] [--steal AT_MS FILE]
 *                [--away AT_MS FILE] [--ring AT_MS FOR_MS] [--pseek MS] [--flac-model] [--force-dsp]
 *       plays in real time with audiod's service (a real-time fake output, test/host/audio)
 *       as the sound and the clock; OUT.wav gets what the output played, LOG one line per shown
 *       frame: "<host ms> <frame ms> <output frames played> <mean luma>"; --steal opens FILE
 *       in audiod at AT_MS, as another app would; --away pauses at AT_MS, stops audiod's track as a
 *       call does, then plays FILE in it ("-": nothing) and plays on: away_sound, away_kept (FILE
 *       still plays) and, FILE stopped and Play pressed again, back_sound and back_frames (what the
 *       output played after that); --ring has audiod ring at AT_MS: ring_paused (the picture waited),
 *       ring_on (it went on after it), then once more, the video paused meanwhile: ring_kept (it
 *       stayed so), and plays on; --pseek seeks without playing and waits up to 15 s for the picture
 *   vidtool tail FILE
 *       requests pause during an unsupported audio tail, then resumes and replays the clip
 *   vidtool mem FILE [SCREEN_W SCREEN_H] [--smooth]
 *       every frame in turn as in frames, on a screen of SCREEN_W x SCREEN_H (default 240 x
 *       320), with the heap counted by ASan's allocator hooks: dec_peak, the most the
 *       decoder's own blocks held at once after the open (those allocated inside avcodec_*,
 *       wrapped at link time), dec_peak_heap the same with HEAP_CHUNK bytes of heap overhead
 *       per block, and play_peak, the most the engine held while playing beyond what it held
 *       before the decoder's open
 *   vidtool sps FILE
 *       FILE's H.264 SPSs (avcC or Annex B) as the estimate reads them, and the pictures it
 *       counts
 *   vidtool asc HEX
 *       the AAC profile an AudioSpecificConfig (in hex) declares, as the info names it
 *
 * With FW89_FFMPEG_LIB=FILE the engine calls that FFmpeg instead of its own, and takes the
 * "ffmpeg-extra" package from FW89_FFMPEG_EXTRA_LIB=FILE; without the second it isn't installed.
 *
 * Every mode prints "key=value" lines: the info, then the stats (frames: profile, level, pix_fmt
 * and audio_profile again at the end, as the decoder found them). Exit status: 0, or the
 * engine's error as a positive errno.
 */
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <libavformat/avformat.h>

#include "audiod/audiod.h"
#include "audiod/service.h"
#include "audiod/vorbis_packets.h"
#include "flacmodel.h"
#include "bus/bus.h"
#include "fakeout.h"
#include "memest.h"
#include "profile.h"
#include "video/video.h"

/* Only bounds a failing run: on a loaded host audiod's settings saves take seconds. */
#define CALL_MS 60000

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

static void print_names(struct video *v) {
	struct video_info in;

	video_get_info(v, &in);
	printf("profile=%s\nlevel=%s\npix_fmt=%s\naudio_profile=%s\n", in.profile, in.level,
	        in.pix_fmt, in.audio_profile);
}

static void print_info(struct video *v) {
	struct video_info in;

	video_get_info(v, &in);
	printf("container=%s\nvideo=%s\naudio=%s\nw=%d\nh=%d\nsar=%d:%d\nfps_x100=%u\n"
	       "video_bps=%u\naudio_bps=%u\nduration_ms=%u\naudio_rate=%u\naudio_channels=%u\n"
	       "sound=%d\nsound_error=%d\nlowres=%d\nest_pictures=%u\nest_decoder=%u\nest_buffers=%u\n",
	        in.container, in.video, in.audio, in.w, in.h, in.sar_num, in.sar_den, in.fps_x100,
	        in.video_bps, in.audio_bps, in.duration_ms, in.audio_rate, in.audio_channels, in.sound,
	        video_sound_error(v),
	        in.lowres, in.est_pictures, in.est_decoder, in.est_buffers);
	printf("can_smooth=%d\n", in.can_smooth);
	print_names(v);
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

/* Stall presentation once, outside the decoder timing sample. */
struct frame_stall {
	unsigned int at, duration;
	unsigned int every; /* what showing each picture takes besides */
};

static void log_frame(void *ctx, const uint16_t *px, int w, int h, uint32_t ms) {
	uint64_t sum = 0;
	size_t played;

	struct frame_stall *s = ctx;
	if (s && s->duration && ms >= s->at) {
		sleep_ms(s->duration);
		s->duration = 0;
	}
	if (s && s->every)
		sleep_ms(s->every);
	for (int i = 0; i < w * h; i++) {
		unsigned int p = px[i];
		/* Luma from RGB565, scaled to 0-255. */
		sum += ((p >> 11) * 8 * 77 + ((p >> 5) & 63) * 4 * 150 + (p & 31) * 8 * 29) >> 8;
	}
	pthread_mutex_lock(&fo.mu);
	played = fo.n / 2;
	pthread_mutex_unlock(&fo.mu);
	if (out_raw)
		fwrite(px, 2, (size_t)w * h, out_raw);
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

	if (argc > 4 && !strcmp(argv[argc - 1], "--smooth")) {
		cfg.smooth = true;
		cfg.screen_w = 240;
		cfg.screen_h = 320;
		argc--;
	}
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
	bool failed = video_state(v) == VIDEO_FAILED;
	print_names(v);
	video_close(v);
	fclose(out_raw);
	printf("view=%dx%d\nframes=%lu\nfailed=%d\n", w, h, frames, failed);
	return err ? 1 : 0;
}

static int16_t step_db10(unsigned int s) {
	return (int16_t)(s <= 1 ? -1000 : -30 * (int)(AUDIOD_STEPS - s));
}

static size_t out_frames(void) {
	pthread_mutex_lock(&fo.mu);
	size_t n = fo.n / 2;
	pthread_mutex_unlock(&fo.mu);
	return n;
}

static bool has_sound(struct video *v) {
	struct video_info in;

	video_get_info(v, &in);
	return in.sound;
}

static void go_away(struct video *v, struct bus *ui, unsigned int at, const char *file) {
	bool music = strcmp(file, "-") != 0;
	struct audiod_status theirs = {0}, st = {0};

	while (video_position(v) < at && video_state(v) == VIDEO_PLAYING)
		sleep_ms(5);
	video_pause(v);
	sleep_ms(400);
	audiod_client_call(ui, AUDIOD_REQ_STOP, NULL, 0, NULL, CALL_MS);
	if (music) {
		audiod_client_open(ui, file, 0, 0, 1, CALL_MS);
		audiod_client_call(ui, AUDIOD_REQ_STATUS, NULL, 0, &theirs, CALL_MS);
	}
	size_t played = out_frames();
	video_play(v);
	sleep_ms(1000);
	audiod_client_call(ui, AUDIOD_REQ_STATUS, NULL, 0, &st, CALL_MS);
	printf("away_sound=%d\naway_kept=%d\n", has_sound(v),
	        music && st.track == theirs.track && st.state == AUDIOD_PLAYING);
	if (music) {
		video_pause(v);
		sleep_ms(400);
		audiod_client_call(ui, AUDIOD_REQ_STOP, NULL, 0, NULL, CALL_MS);
		played = out_frames();
		video_play(v);
		sleep_ms(1000);
	}
	printf("back_sound=%d\nback_frames=%zu\n", has_sound(v), out_frames() - played);
}

static void ring(struct bus *ui, bool on) {
	struct audiod_msg m = {.u.ring.flags = AUDIOD_RING_RESUME};

	if (on)
		audiod_client_ring(ui, NULL, 0, 10, -1, AUDIOD_RING_SPEAKER, CALL_MS);
	else
		audiod_client_call(ui, AUDIOD_REQ_RING, &m, sizeof(m.u.ring), NULL, CALL_MS);
}

static bool becomes(struct video *v, enum video_state want) {
	for (int i = 0; i < 400 && video_state(v) != want; i++)
		sleep_ms(5);
	return video_state(v) == want;
}

static struct video *tail_video;
static unsigned int tail_reads;

int __real_av_read_frame(AVFormatContext *ic, AVPacket *pkt);
int __wrap_av_read_frame(AVFormatContext *ic, AVPacket *pkt) {
	int r = __real_av_read_frame(ic, pkt);
	/* Queue the command inside the read so its packet position is independent of scheduling. */
	if (tail_video && r == 0 &&
	        ic->streams[pkt->stream_index]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO &&
	        ++tail_reads == 16)
		video_pause(tail_video);
	return r;
}

static int cmd_tail(const char *path) {
	struct video_config cfg = {.every_frame = true};
	struct video *v;
	int err = open_video(path, &cfg, &v), w, h;
	if (err)
		return err;
	tail_video = v;
	video_set_view(v, 176, 144, 0, &w, &h);
	video_play(v);
	if (!becomes(v, VIDEO_PAUSED)) {
		video_close(v);
		printf("paused=0\npause_reads=%u\n", tail_reads);
		return 1;
	}
	printf("paused=1\npause_reads=%u\n", tail_reads);
	tail_video = NULL;

	video_play(v);
	if (wait_end(v, 5000) || video_state(v) != VIDEO_ENDED) {
		video_close(v);
		return 1;
	}
	struct video_stats first, replay;
	video_get_stats(v, &first);
	video_play(v);
	/* After Play on an ended clip, wait for the replay to reach a new picture. */
	int64_t until = now_ms() + 5000;
	do {
		video_get_stats(v, &replay);
		if (replay.shown > first.shown)
			break;
		sleep_ms(5);
	} while (now_ms() < until);
	bool ended = !wait_end(v, 5000) && video_state(v) == VIDEO_ENDED;
	video_get_stats(v, &replay);
	printf("first_shown=%u\nreplay_shown=%u\n", first.shown, replay.shown - first.shown);
	video_close(v);
	return ended ? 0 : 1;
}

static void ring_over(struct video *v, struct bus *ui, unsigned int at, unsigned int ms) {
	struct audiod_status st = {0};

	while (video_position(v) < at && video_state(v) == VIDEO_PLAYING)
		sleep_ms(5);
	ring(ui, true);
	printf("ring_paused=%d\n", becomes(v, VIDEO_PAUSED));
	sleep_ms(ms);
	ring(ui, false);
	printf("ring_on=%d\n", becomes(v, VIDEO_PLAYING));
	sleep_ms(300);
	ring(ui, true);
	becomes(v, VIDEO_PAUSED);
	video_pause(v);
	sleep_ms(400);
	ring(ui, false);
	sleep_ms(600);
	audiod_client_call(ui, AUDIOD_REQ_STATUS, NULL, 0, &st, CALL_MS);
	printf("ring_kept=%d\n", video_state(v) == VIDEO_PAUSED && st.state == AUDIOD_PAUSED);
	video_play(v);
}

static int cmd_play(int argc, char **argv) {
	struct video_config cfg = {0};
	struct audiod_config ac = {0};
	struct flacmodel flac = {0};
	struct frame_stall stall = {0};
	struct video *v;
	struct bus *ui;
	int w = 240, h = 320, err;
	unsigned int seek = 0, pause_at = 0, pause_for = 0, limit = 120000, steal_at = 0, away_at = 0;
	unsigned int pseek = 0, ring_at = 0, ring_for = 0;
	const char *steal = NULL, *capture = NULL, *away = NULL;
	char prefix[32], dir[600];

	for (int i = 5; i < argc; i++) {
		if (!strcmp(argv[i], "--box") && i + 2 < argc) {
			w = atoi(argv[++i]);
			h = atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--capture") && i + 1 < argc) {
			capture = argv[++i];
		} else if (!strcmp(argv[i], "--stall") && i + 2 < argc) {
			stall.at = (unsigned int)atoi(argv[++i]);
			stall.duration = (unsigned int)atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--show") && i + 1 < argc)
			stall.every = (unsigned int)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--delay") && i + 1 < argc)
			cfg.decode_delay_ms = (unsigned int)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--seek") && i + 1 < argc)
			seek = (unsigned int)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--pause") && i + 2 < argc) {
			pause_at = (unsigned int)atoi(argv[++i]);
			pause_for = (unsigned int)atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--flac-model")) {
			const struct dec_flac_dsp_ops ops = {flacmodel_frame, &flac};
			dec_flac_dsp_init(&ops);
			if (dec_register(&dec_backend_flac_dsp) != DEC_OK)
				return 1;
		} else if (!strcmp(argv[i], "--force-dsp"))
			dec_set_force_dsp_codecs(true);
		else if (!strcmp(argv[i], "--limit") && i + 1 < argc)
			limit = (unsigned int)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--steal") && i + 2 < argc) {
			steal_at = (unsigned int)atoi(argv[++i]);
			steal = argv[++i];
		} else if (!strcmp(argv[i], "--ring") && i + 2 < argc) {
			ring_at = (unsigned int)atoi(argv[++i]);
			ring_for = (unsigned int)atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--pseek") && i + 1 < argc)
			pseek = (unsigned int)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--away") && i + 2 < argc) {
			away_at = (unsigned int)atoi(argv[++i]);
			away = argv[++i];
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
	audiod_client_call(ui, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL, CALL_MS);

	if (capture && !(out_raw = fopen(capture, "wb"))) {
		bus_close(ui);
		audiod_stop();
		return 1;
	}
	out_log = fopen(argv[4], "w");
	cfg.bus = ui;
	cfg.screen_w = w;
	cfg.screen_h = h;
	cfg.on_frame = log_frame;
	cfg.on_frame_ctx = &stall;
	if ((err = open_video(argv[2], &cfg, &v))) {
		bus_close(ui);
		audiod_stop();
		return err;
	}
	video_set_view(v, w, h, 0, &w, &h);
	t0 = now_ms();
	if (seek)
		video_seek(v, seek);
	if (pseek) {
		struct video_stats before, st;
		while (video_position(v) == 0 && now_ms() - t0 < 1000)
			sleep_ms(5); /* the opening picture */
		video_get_stats(v, &before);
		video_seek(v, pseek);
		int64_t until = now_ms() + 15000;
		do {
			sleep_ms(5);
			video_get_stats(v, &st);
		} while (st.shown == before.shown && now_ms() < until);
		printf("pseek_shown=%u\npseek_ms=%u\n", st.shown - before.shown, video_position(v));
		video_close(v);
		fclose(out_log);
		bus_close(ui);
		audiod_stop();
		return 0;
	}
	video_play(v);
	if (away)
		go_away(v, ui, away_at, away);
	if (ring_for)
		ring_over(v, ui, ring_at, ring_for);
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
		        audiod_client_open(ui, steal, 0, 0, 1, CALL_MS));
	}
	err = wait_end(v, limit);
	printf("end_host_ms=%lld\n", (long long)(now_ms() - t0));
	struct video_info end_info;
	video_get_info(v, &end_info);
	printf("sound_at_end=%d\n", end_info.sound);
	/* The sound's last block. */
	sleep_ms(300);
	print_stats(v);
	struct audiod_status ast = {0};
	audiod_client_call(ui, AUDIOD_REQ_STATUS, NULL, 0, &ast, CALL_MS);
	printf("audiod_state=%d\n", ast.state);
	struct audiod_debug dbg;
	audiod_debug_stats(&dbg, false);
	printf("underruns=%u\nunderrun_ms=%u\n", dbg.underruns, dbg.underrun_ms);
	video_close(v);
	fclose(out_log);
	if (out_raw)
		fclose(out_raw);
	bus_close(ui);
	audiod_stop();
	printf("flac_frames=%u\n", flac.frames);
	int16_t *pcm;
	size_t n = fakeout_take(&fo, &pcm);
	printf("out_rate=%u\nout_frames=%zu\n", fo.rate, n / 2);
	wav_write(argv[3], pcm, n / 2, 2, fo.rate ? fo.rate : 48000);
	free(pcm);
	fakeout_free(&fo);
	return err ? 1 : 0;
}

/* --- The heap, counted ------------------------------------------------------------------------ */

#define HEAP_CHUNK 32 /* NuttX's chunk header and posix_memalign's rounding, per block */

/* ASan's runtime (sanitizer/allocator_interface.h, not installed with every compiler). */
size_t __sanitizer_get_allocated_size(const volatile void *p);
int __sanitizer_install_malloc_and_free_hooks(
        void (*m)(const volatile void *, size_t), void (*f)(const volatile void *));
#define DEC_SLOTS (1u << 21)

static pthread_mutex_t mem_mu = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local int in_dec;
static size_t mem_cur, mem_peak, dec_cur, dec_n, dec_peak, dec_peak_heap;
static uintptr_t dec_slot[DEC_SLOTS]; /* the decoder's live blocks; 1: deleted */

static size_t slot_of(uintptr_t p) {
	return (size_t)(((p >> 4) * 0x9E3779B97F4A7C15ull) >> 43) & (DEC_SLOTS - 1);
}

static void dec_add(uintptr_t p) {
	for (size_t i = slot_of(p);; i = (i + 1) & (DEC_SLOTS - 1))
		if (dec_slot[i] <= 1) {
			dec_slot[i] = p;
			return;
		}
}

static bool dec_remove(uintptr_t p) {
	for (size_t i = slot_of(p); dec_slot[i]; i = (i + 1) & (DEC_SLOTS - 1))
		if (dec_slot[i] == p) {
			dec_slot[i] = 1;
			return true;
		}
	return false;
}

static void on_malloc(const volatile void *ptr, size_t size) {
	pthread_mutex_lock(&mem_mu);
	mem_cur += size;
	if (mem_cur > mem_peak)
		mem_peak = mem_cur;
	if (in_dec) {
		dec_add((uintptr_t)ptr);
		dec_cur += size;
		dec_n++;
		if (dec_cur > dec_peak)
			dec_peak = dec_cur;
		if (dec_cur + dec_n * HEAP_CHUNK > dec_peak_heap)
			dec_peak_heap = dec_cur + dec_n * HEAP_CHUNK;
	}
	pthread_mutex_unlock(&mem_mu);
}

static void on_free(const volatile void *ptr) {
	if (!ptr)
		return;
	size_t size = __sanitizer_get_allocated_size((const void *)ptr);
	pthread_mutex_lock(&mem_mu);
	mem_cur -= size;
	if (dec_remove((uintptr_t)ptr)) {
		dec_cur -= size;
		dec_n--;
	}
	pthread_mutex_unlock(&mem_mu);
}

/* The decoder's calls (linked with --wrap): what they allocate is the decoder's. */
int __real_avcodec_send_packet(void *c, const void *p);
int __real_avcodec_receive_frame(void *c, void *f);
int __real_avcodec_open2(void *c, const void *codec, void **opts);
void *__real_avcodec_alloc_context3(const void *codec);
int __real_avcodec_parameters_to_context(void *c, const void *par);
void __real_avcodec_flush_buffers(void *c);
int __wrap_avcodec_send_packet(void *c, const void *p);
int __wrap_avcodec_receive_frame(void *c, void *f);
int __wrap_avcodec_open2(void *c, const void *codec, void **opts);
void *__wrap_avcodec_alloc_context3(const void *codec);
int __wrap_avcodec_parameters_to_context(void *c, const void *par);
void __wrap_avcodec_flush_buffers(void *c);

int __wrap_avcodec_send_packet(void *c, const void *p) {
	in_dec++;
	int r = __real_avcodec_send_packet(c, p);
	in_dec--;
	return r;
}

int __wrap_avcodec_receive_frame(void *c, void *f) {
	in_dec++;
	int r = __real_avcodec_receive_frame(c, f);
	in_dec--;
	return r;
}

int __wrap_avcodec_open2(void *c, const void *codec, void **opts) {
	in_dec++;
	int r = __real_avcodec_open2(c, codec, opts);
	in_dec--;
	return r;
}

void *__wrap_avcodec_alloc_context3(const void *codec) {
	in_dec++;
	void *r = __real_avcodec_alloc_context3(codec);
	in_dec--;
	return r;
}

int __wrap_avcodec_parameters_to_context(void *c, const void *par) {
	in_dec++;
	int r = __real_avcodec_parameters_to_context(c, par);
	in_dec--;
	return r;
}

void __wrap_avcodec_flush_buffers(void *c) {
	in_dec++;
	__real_avcodec_flush_buffers(c);
	in_dec--;
}

static void count_frame(void *ctx, const uint16_t *px, int w, int h, uint32_t ms) {
	(void)ctx;
	(void)px;
	(void)w;
	(void)h;
	(void)ms;
	frames++;
}

static int cmd_mem(int argc, char **argv) {
	struct video_config cfg = {.screen_w = 240, .screen_h = 320, .every_frame = true};
	struct video *v;
	int w, h, err;

	if (argc > 3 && !strcmp(argv[argc - 1], "--smooth")) {
		cfg.smooth = true;
		argc--;
	}
	if (argc >= 5) {
		cfg.screen_w = atoi(argv[3]);
		cfg.screen_h = atoi(argv[4]);
	}
	cfg.on_frame = count_frame;
	__sanitizer_install_malloc_and_free_hooks(on_malloc, on_free);
	if ((err = open_video(argv[2], &cfg, &v)))
		return err;
	/* From here: what the decoder holds after its open, and what playing adds. */
	pthread_mutex_lock(&mem_mu);
	size_t base = mem_cur - dec_cur, dec_open = dec_cur;
	mem_peak = mem_cur;
	dec_peak = dec_cur;
	dec_peak_heap = dec_cur + dec_n * HEAP_CHUNK;
	pthread_mutex_unlock(&mem_mu);
	video_set_view(v, cfg.screen_w, cfg.screen_h, 0, &w, &h);
	video_play(v);
	err = wait_end(v, 600000);
	print_stats(v);
	pthread_mutex_lock(&mem_mu);
	size_t play_peak = mem_peak - base;
	pthread_mutex_unlock(&mem_mu);
	video_close(v);
	printf("frames=%lu\ndec_open=%zu\ndec_peak=%zu\ndec_peak_heap=%zu\nplay_peak=%zu\n", frames,
	        dec_open, dec_peak, dec_peak_heap, play_peak);
	return err ? 1 : 0;
}

static int cmd_sps(const char *path) {
	static uint8_t buf[65536];
	FILE *f = fopen(path, "rb");
	struct vmem_sps s;

	if (!f)
		return 1;
	size_t n = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	int r = vmem_sps_find(buf, n, &s);
	printf("found=%d\n", r);
	if (r > 0)
		printf("profile=%u\nlevel=%u\nchroma=%u\nmb_w=%u\nmb_h=%u\nref_frames=%u\npoc_type=%u\n"
		       "restriction=%d\nreorder=%u\nmax_dec_buf=%u\n",
		        s.profile, s.level, s.chroma, s.mb_w, s.mb_h, s.ref_frames, s.poc_type,
		        s.restriction, s.reorder, s.max_dec_buf);
	printf("pictures=%u\n", vmem_h264_pictures(r > 0 ? &s : NULL, 0));
	return 0;
}

static int cmd_asc(const char *hex) {
	uint8_t asc[64];
	int n = 0;
	char name[16];

	for (; n < (int)sizeof(asc) && hex[2 * n] && hex[2 * n + 1]; n++)
		asc[n] = (uint8_t)strtoul((char[]){hex[2 * n], hex[2 * n + 1], 0}, NULL, 16);
	vprof_audio(AV_CODEC_ID_AAC, vprof_aac_config(asc, n), name, sizeof(name));
	printf("audio_profile=%s\n", name);
	return 0;
}

static int keep_px(void *ctx, const void *px, int w, int h, bool vuy) {
	memcpy(ctx, px, (size_t)w * h * 4);
	return vuy ? 0 : -1;
}

/* The opening picture sent three times: as it is, with video_over's mask, and as it is again. */
static int cmd_over(const char *path) {
	enum { W = 176, H = 144, X = 9, Y = 5, MW = 30, MH = 12 };
	static uint32_t sent[3][W * H];
	static uint16_t mask[MW * MH];
	struct video_config cfg = {.screen_w = W, .screen_h = H};
	struct video *v;
	int err = open_video(path, &cfg, &v), w = 0, h = 0, r = 0;
	if (err)
		return err;
	video_set_vuy(v, true);
	video_set_view(v, W, H, 0, &w, &h);
	uint32_t seq = 0;
	for (int64_t end = now_ms() + 30000; r != 1 && now_ms() < end; sleep_ms(5))
		r = video_frame_direct(v, &seq, keep_px, sent[0]);
	for (int i = 0; i < MW * MH; i += 3)
		mask[i] = 0xffff;
	video_over(v, mask, X, Y, MW, MH);
	seq = ~seq;
	int over = video_frame_direct(v, &seq, keep_px, sent[1]);
	video_over(v, mask, W - MW + 1, Y, MW, MH);
	seq = ~seq;
	int beside = video_frame_direct(v, &seq, keep_px, sent[2]);
	video_over(v, NULL, 0, 0, 0, 0);
	int again = video_frame_direct(v, &seq, keep_px, sent[2]);
	int wrong = 0;
	for (int i = 0; i < W * H; i++) {
		int x = i % W - X, y = i / W - Y;
		uint32_t want = sent[0][i];
		if (x >= 0 && x < MW && y >= 0 && y < MH)
			want = mask[y * MW + x] ? 0xeb8080 : (want >> 2 & 0x3f3f3f) + 0x0c6060;
		wrong += sent[1][i] != want;
	}
	printf("sent=%d %d %d\nbeside_refused=%d\nwrong=%d\nrestored=%d\n", r, over, again, beside < 0,
	        wrong, !memcmp(sent[0], sent[2], sizeof(sent[0])));
	video_close(v);
	return 0;
}

/* As core_library_open(): -ENOEXEC for a library that lacks a name or doesn't link. */
static int lib_open(const char *name, const char *const *names, unsigned n, void **addrs,
        const void **handle) {
	if (!strcmp(name, "vorbisdec")) {
		const char *provider = getenv("FW89_VORBIS");
		if (provider && !strcmp(provider, "missing"))
			return -ENOPKG;
		if ((provider && !strcmp(provider, "old")) || n != 1 ||
		        strcmp(*names, "dec_vorbis_packets_v1"))
			return -ENOEXEC;
		*addrs = (void *)&dec_vorbis_packets_v1;
		*handle = &dec_vorbis_packets_v1;
		puts("vorbis_open=1");
		return 0;
	}
	const char *path = getenv(strcmp(name, "ffmpeg") ? "FW89_FFMPEG_EXTRA_LIB" : "FW89_FFMPEG_LIB");
	if (!path || !*path)
		return -ENOPKG;
	/* The first one's names are for the second one. */
	void *lib = dlopen(path, RTLD_NOW | (strcmp(name, "ffmpeg") ? RTLD_LOCAL : RTLD_GLOBAL));
	bool ok = lib;
	for (unsigned i = 0; ok && i < n; i++)
		ok = (addrs[i] = dlsym(lib, names[i]));
	if (!ok) {
		fprintf(stderr, "%s: %s\n", name, dlerror());
		if (lib)
			dlclose(lib);
		return -ENOEXEC;
	}
	printf("opened=%s\n", name);
	*handle = lib;
	return 0;
}

static void lib_close(const void *handle) {
	if (handle == &dec_vorbis_packets_v1)
		puts("vorbis_close=1");
	else
		dlclose((void *)handle);
}

int main(int argc, char **argv) {
	static const struct video_library_ops libs = {lib_open, lib_close};
	setvbuf(stdout, NULL, _IOLBF, 0);
	video_set_library_ops(&libs);
	if (getenv("FW89_FFMPEG_LIB")) {
		int err = video_ffmpeg_use("ffmpeg");
		if (err)
			return -err;
	}
	if (argc >= 3 && !strcmp(argv[1], "info")) {
		struct video_config cfg = {.screen_w = 240, .screen_h = 320};
		struct video *v;
		if (argc >= 5) {
			cfg.screen_w = atoi(argv[3]);
			cfg.screen_h = atoi(argv[4]);
		}
		int err = open_video(argv[2], &cfg, &v);
		if (!err)
			video_close(v);
		return err;
	}
	if (argc >= 4 && !strcmp(argv[1], "frames"))
		return cmd_frames(argc, argv);
	if (argc >= 5 && !strcmp(argv[1], "play"))
		return cmd_play(argc, argv);
	if (argc >= 3 && !strcmp(argv[1], "tail"))
		return cmd_tail(argv[2]);
	if (argc >= 3 && !strcmp(argv[1], "mem"))
		return cmd_mem(argc, argv);
	if (argc >= 3 && !strcmp(argv[1], "over"))
		return cmd_over(argv[2]);
	if (argc >= 3 && !strcmp(argv[1], "sps"))
		return cmd_sps(argv[2]);
	if (argc >= 4 && !strcmp(argv[1], "fits"))
		return printf("fits=%d\n", vmem_ever_fits(strtoul(argv[2], NULL, 0), strtoul(argv[3], NULL, 0))) < 0;
	if (argc >= 3 && !strcmp(argv[1], "asc"))
		return cmd_asc(argv[2]);
	fprintf(stderr, "usage: %s info|frames|play|tail|mem|over|sps|asc FILE ...\n", argv[0]);
	return 2;
}
