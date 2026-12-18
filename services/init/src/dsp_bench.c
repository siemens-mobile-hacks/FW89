/* SPDX-License-Identifier: MIT */
/* Debug-only, manually started on an idle phone. Write results between plays.
 * See doc/dsp-phone-bench.md for experiment order and interpretation. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <audiod/decoder.h>
#include <audiod/aac_dsp.h>
#include <audiod/aac_synth.h>
#include <audiod/helix.h>
#include <audiod/mp3_dsp.h>
#include <audiod/mp3_synth.h>
#include <audiod/service.h>
#include <fw89/device.h>
#include <fw89/picture.h>
#include <platform/board.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <ui/ui.h>
#include <video/video.h>

#include "debug_cmd.h"

enum mode {
	ARM,
	AUTO,
	DSP,
	HELIX
};
enum load {
	NORMAL,
	TRACE,
	PICTURES
};
static const char *const modes[] = {"arm", "auto", "dsp", "helix"};
static const char *const loads[] = {"normal", "trace", "pictures"};
static const char *const names[] = {"a16", "m16", "a44", "m44"};

struct job {
	atomic_bool stop;
	unsigned count;
	int error;
	size_t size;
	unsigned char jpeg[32768];
};

static bool progress(void *ctx, unsigned permille) {
	(void)permille;
	struct job *job = ctx;
	return !atomic_load(&job->stop);
}

/* Use the Pictures decoder on resident data. Count only completed copies. */
static void *pictures(void *arg) {
	struct job *job = arg;
	struct fw89_picture_opts opts = {.max_w = 160, .max_h = 120, .progress = progress, .ctx = job};
	while (!atomic_load(&job->stop)) {
		struct fw89_picture *pic;
		int rc = fw89_picture_open_mem(job->jpeg, job->size, &opts, &pic);
		if (rc) {
			if (!atomic_load(&job->stop))
				job->error = rc;
			break;
		}
		fw89_picture_close(pic);
		job->count++;
	}
	return NULL;
}

static int launch(struct job *job, pthread_t *thread) {
	pthread_attr_t attr;
	struct sched_param low = {.sched_priority = 1};
	atomic_init(&job->stop, false);
	job->count = 0;
	job->error = 0;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 32768);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &low);
	int err = pthread_create(thread, &attr, pictures, job);
	pthread_attr_destroy(&attr);
	return -err;
}

static int status(struct audiod_status *st) {
	return audiod_client_call(debug_audio_client(), AUDIOD_REQ_STATUS, NULL, 0, st, 3000);
}

static int play_file(const char *path, struct audiod_status *st) {
	int rc = audiod_client_open(debug_audio_client(), path, 0, 0, true, 5000);
	if (rc)
		return rc;
	for (int i = 0; i < 300; i++) {
		usleep(50000);
		struct audiod_status now;
		if ((rc = status(&now)) != 0)
			return rc;
		if (now.state == AUDIOD_STOPPED)
			return st->position_ms >= 2500 ? 0 : -EIO;
		*st = now;
	}
	return -ETIMEDOUT;
}

static int play_video(char *path, struct video_bench *v) {
	video_bench_read(v);
	unsigned seq = v->seq;
	char *args[] = {"video", "open", path, NULL};
	int rc = ui_command(3, args);
	if (rc)
		return rc;
	for (int i = 0; i < 600; i++) {
		usleep(50000);
		video_bench_read(v);
		if (v->seq != seq)
			return v->ended && v->sound && v->ms >= 11000 ? 0 : -EIO;
	}
	memset(v, 0, sizeof(*v));
	return -ETIMEDOUT;
}

struct counters {
	struct helix_stats helix;
	struct dsp_info dsp;
	struct dsp_fir_stats fir;
	struct dsp_synth_stats mp3, aac;
	struct cpu_snapshot cpu;
};

static void sample(struct counters *s) {
	s->helix = helix_stats_read();
	dsp_get_info(&s->dsp);
	dsp_fir_get_stats(&s->fir);
	dsp_mp3_get_stats(&s->mp3, false);
	dsp_aac_get_stats(&s->aac, false);
	cpu_stats_snapshot(&s->cpu);
}

static struct mp3_synth *model;
static struct aac_synth *aac_model;
static unsigned model_serial;

/* The DSP's synthesis on the ARM: mp3_synth_run() with its own state, taking every job. */
static int arm_model(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned *cookie) {
	(void)samples;
	if (!job)
		return 0;
	if (!*cookie || *cookie != model_serial) {
		job[MP3_JOB_FLAGS] |= MP3_JOB_RESET;
		*cookie = ++model_serial;
	}
	return mp3_synth_run(model, job, words, pcm) < 0 ? -1 : 0;
}

/* The same for aac-dsp: aac_synth_run(). */
static int arm_aac_model(uint16_t *job, size_t words, int16_t *pcm, size_t samples,
        unsigned *cookie) {
	(void)samples;
	if (!job)
		return 0;
	if (!*cookie || *cookie != model_serial) {
		job[AAC_JOB_FLAGS] |= AAC_JOB_RESET;
		*cookie = ++model_serial;
	}
	return aac_synth_run(aac_model, job, words, pcm) < 0 ? -1 : 0;
}

/* Run after the timed trace so hashing never affects the throughput numbers. The reference is the
 * DSP's synthesis on the ARM (arm_model(), arm_aac_model()), which the DSP matches exactly. */
static void check_pcm(FILE *out, char *path, bool mp3) {
	char arm[65] = "-", dsp[65] = "-";
	char *backend = mp3 ? "mp3-dsp" : "aac-dsp";
	struct dsp_synth_stats m;

	if (mp3 ? !(model = calloc(1, sizeof(*model))) : !(aac_model = calloc(1, sizeof(*aac_model))))
		return;
	if (mp3)
		dec_mp3_dsp_init(arm_model);
	else
		dec_aac_dsp_init(arm_aac_model);
	int a = debug_decode_hash(path, backend, arm);
	if (mp3)
		dec_mp3_dsp_init(dsp_mp3_granule);
	else
		dec_aac_dsp_init(dsp_aac_frame);
	free(model);
	free(aac_model);
	model = NULL;
	aac_model = NULL;
	int b = debug_decode_hash(path, backend, dsp);
	if (mp3)
		dsp_mp3_get_stats(&m, false);
	else
		dsp_aac_get_stats(&m, false);
	fprintf(out, "hash arm=%s dsp=%s equal=%d work=%u fallback=%u\n", arm, dsp,
	        !a && !b && !strcmp(arm, dsp), (unsigned)m.granules, (unsigned)m.fallback);
}

static int run(FILE *out, struct job *job, int clip, bool video, enum mode mode, enum load load) {
	bool baseline = clip < 0;
	char path[64] = "";
	if (!baseline) {
		const char *ext = video ? "mp4" : clip % 2 ? "mp3" : "aac";
		snprintf(path, sizeof(path), "/card/%s/dsp/%s.%s", video ? "Videos" : "Audio", names[clip],
		        ext);
		if (access(path, R_OK)) {
			printf("dsp-bench: missing %s\n", path);
			return -ENOENT;
		}
	}
	fprintf(out, "case kind=%s clip=%s mode=%s load=%s\n",
	        baseline ? "idle"
	        : video  ? "video"
	                 : "audio",
	        baseline ? "none" : names[clip], modes[mode], loads[load]);
	if (fflush(out) || ferror(out))
		return -EIO;
	usleep(300000);
	struct counters a, b;
	struct audiod_debug stats = {0};
	struct audiod_status st = {0};
	struct video_bench v = {0};
	pthread_t thread;
	audiod_bench_mode(mode == ARM, mode == DSP);
	/* Keep the historical arm/auto controls on PacketVideo. */
	const struct dec_backend *backend = NULL;
	if (mode == HELIX)
		backend = clip % 2 ? &dec_helix_mp3 : &dec_helix_aac;
	else if (mode != DSP && !baseline)
		backend = dec_backend_named(clip % 2 ? "pvmp3" : "pvaac");
	dec_prefer(backend);
	audiod_debug_stats(&stats, true);
	if (load == TRACE)
		dsp_profile_start();
	if (load == PICTURES) {
		int rc = launch(job, &thread);
		if (rc)
			return rc;
	}
	sample(&a);
	int rc = 0;
	if (baseline)
		sleep(3);
	else
		rc = video ? play_video(path, &v) : play_file(path, &st);
	sample(&b);
	if (load == PICTURES) {
		atomic_store(&job->stop, true);
		pthread_join(thread, NULL);
		if (!rc)
			rc = job->error;
	}
	if (load == TRACE)
		dsp_profile_stop();
	audiod_debug_stats(&stats, false);
	uint64_t elapsed = b.cpu.now_us - a.cpu.now_us, idle = 0;
	for (unsigned i = 0; i < CPU_LEVELS; i++)
		idle += b.cpu.wait_us[i] - a.cpu.wait_us[i];
	if (a.cpu.since_us != b.cpu.since_us || idle > elapsed)
		rc = -ERANGE;
	fprintf(out, "cpu wall_us=%llu idle_us=%llu busy_us=%llu start_mhz=%u end_mhz=%u pictures=%u\n",
	        (unsigned long long)elapsed, (unsigned long long)idle,
	        (unsigned long long)(elapsed >= idle ? elapsed - idle : 0),
	        (unsigned)(cpu_level_hz(a.cpu.max) / 1000000),
	        (unsigned)(cpu_level_hz(b.cpu.max) / 1000000), load == PICTURES ? job->count : 0);
#define DELTA(field) ((unsigned)(b.field - a.field))
	fprintf(out,
	        "codec fir=%u fir_fallback=%u mp3=%u mp3_fallback=%u aac=%u aac_fallback=%u "
	        "errors=%u helix=%u helix_errors=%u\n",
	        DELTA(fir.samples), DELTA(fir.fallback), DELTA(mp3.granules), DELTA(mp3.fallback),
	        DELTA(aac.granules), DELTA(aac.fallback),
	        DELTA(fir.errors) + DELTA(mp3.errors) + DELTA(aac.errors), DELTA(helix.frames),
	        DELTA(helix.errors));
	fprintf(out,
	        "pcm blocks=%u direct=%u underruns=%u silence=%u starved=%u starved_ms=%u "
	        "ring_min_ms=%u decode_us=%u output_us=%u frames=%llu cache_ms=%u\n",
	        DELTA(dsp.pcm.blocks), DELTA(dsp.pcm.direct), DELTA(dsp.pcm.underruns),
	        DELTA(dsp.pcm.silence),
	        (unsigned)stats.underruns, (unsigned)stats.underrun_ms, (unsigned)stats.ring_min_ms,
	        (unsigned)stats.decode_us, (unsigned)stats.output_us,
	        (unsigned long long)stats.output_frames, (unsigned)stats.cache_max_wait_ms);
#undef DELTA
	if (video)
		fprintf(out,
		        "video ms=%u decoded=%u shown=%u ui=%u dropped=%u skipped=%u late=%u "
		        "max_late_ms=%u ended=%d sound=%d\n",
		        v.ms, v.decoded, v.shown, v.ui, v.dropped, v.skipped, v.late, v.max_late_ms,
		        v.ended, v.sound);
	else if (!baseline)
		fprintf(out,
		        "audio last_ms=%u duration_ms=%u hz=%u channels=%u out_hz=%u route=%u volume=%u\n",
		        (unsigned)st.position_ms, (unsigned)st.duration_ms, (unsigned)st.sample_rate,
		        st.channels, (unsigned)st.out_rate, st.output, st.volume);
	if (load == TRACE)
		dsp_profile_print(out);
	if (load == TRACE && !video && !rc)
		check_pcm(out, path, clip % 2);
	fprintf(out, "result rc=%d\n", rc);
	if (fflush(out) || ferror(out))
		return -EIO;
	return rc;
}

static int suite(FILE *out, struct job *job, const char *which) {
	bool quick = !strcmp(which, "quick");
	bool helix = !strncmp(which, "helix", 5);
	if (helix)
		which = which[5] ? which + 6 : "all";
	int rc = run(out, job, -1, false, AUTO, NORMAL);
	if (!rc)
		rc = run(out, job, -1, false, AUTO, PICTURES);
	for (int video = 0; !rc && video <= 1; video++) {
		if (!strcmp(which, video ? "audio" : "video"))
			continue;
		for (int i = 0; !rc && i < (quick ? 1 : 4); i++) {
			/* Native-rate playback has no resampling step. */
			enum mode control = !helix && i < 2 && video ? ARM : AUTO;
			enum mode candidate = helix ? HELIX : i < 2 && video ? AUTO : DSP;
			enum mode order[] = {control, candidate, candidate, control};
			unsigned plays = quick || (helix && video) ? 2 : 4;
			for (unsigned k = 0; !rc && k < plays; k++)
				rc = run(out, job, i, video, order[k], NORMAL);
			for (unsigned k = 0; !rc && k < plays; k++)
				rc = run(out, job, i, video, order[k], PICTURES);
			if (!rc && !helix)
				rc = run(out, job, i, video, candidate, TRACE);
		}
	}
	return rc;
}

int dsp_bench_cmd(int argc, char *argv[]) {
	const char *which = argc == 2 ? argv[1] : "quick";
	if (argc > 2 || (strcmp(which, "quick") && strcmp(which, "all") && strcmp(which, "audio") &&
	                        strcmp(which, "video") && strcmp(which, "helix") &&
	                        strcmp(which, "helix-audio") && strcmp(which, "helix-video"))) {
		printf("dsp-bench: usage dsp-bench "
		       "[quick|audio|video|all|helix|helix-audio|helix-video]\n");
		return -1;
	}
	struct audiod_status st;
	if (!debug_audio_client()) {
		printf("dsp-bench: audio bus open failed (%d)\n", -errno);
		return -1;
	}
	int err = status(&st);
	if (err) {
		printf("dsp-bench: audio status failed (%d)\n", err);
		return -1;
	}
	if (st.state != AUDIOD_STOPPED) {
		printf("dsp-bench: audio %s, run audio stop first\n",
		        st.state == AUDIOD_PAUSED ? "paused" : "playing");
		return -1;
	}
	if (!dec_backend_named("mp3-dsp") || !dec_backend_named("aac-dsp")) {
		printf("dsp-bench: mp3-dsp or aac-dsp not registered, check dsp-info\n");
		return -1;
	}
	struct job *job = calloc(1, sizeof(*job));
	if (!job)
		return -ENOMEM;
	FILE *in = fopen("/card/Videos/dsp/work.jpg", "rb");
	if (in) {
		job->size = fread(job->jpeg, 1, sizeof(job->jpeg), in);
		fclose(in);
	}
	if (!job->size || job->size == sizeof(job->jpeg)) {
		printf("dsp-bench: check /card/Videos/dsp/work.jpg\n");
		free(job);
		return -1;
	}
	char path[32];
	int fd = -1;
	for (int i = 1; i <= 999; i++) {
		snprintf(path, sizeof(path), "/card/dsp%03d.txt", i);
		fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
		if (fd >= 0 || errno != EEXIST)
			break;
	}
	FILE *out = fd < 0 ? NULL : fdopen(fd, "w");
	if (!out) {
		printf("dsp-bench: cannot create report %d\n", errno);
		if (fd >= 0)
			close(fd);
		free(job);
		return -1;
	}
	struct fw89_device dev;
	fw89_device_info(&dev);
	printf("dsp-bench: start %s %s\n", which, path);
	fprintf(out, "dsp-bench board=%s commit=%s suite=%s governor=%d volume=%u\n",
	        platform_board_name(), dev.commit, which, cpu_governor_on(), st.volume);
	bool force = dec_force_dsp_codecs();
	const struct dec_backend *old = dec_prefer(NULL);
	int rc = suite(out, job, which);
	if (rc)
		audiod_client_call(debug_audio_client(), AUDIOD_REQ_STOP, NULL, 0, NULL, 3000);
	audiod_bench_mode(false, force);
	dec_prefer(old);
	fprintf(out, "done rc=%d\n", rc);
	if (ferror(out))
		rc = -EIO;
	if (fclose(out))
		rc = -EIO;
	free(job);
	printf("dsp-bench: done %s rc=%d\n", path, rc);
	return rc;
}
