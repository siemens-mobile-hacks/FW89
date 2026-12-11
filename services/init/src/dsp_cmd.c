/* SPDX-License-Identifier: MIT */
/*
 * fw89 tone FREQ SECONDS [VOLUME [speaker|headset]]: a sine computed on the ARM, played at
 * 44.1 kHz mono through platform/dsp.
 * fw89 dsp-info [flac-reset]: mask ID, stream hash, pipe, PCM and DSP FLAC decoder statistics.
 * fw89 dsp-power down|wake: PW_DOWN and the wake-up.
 * fw89 dsp-mem fill|check|nonzero|read|pread ADDR COUNT (hex) | flac-code: probes of the DSP's
 * memories (doc/hw/dsp-memory-map.md facts 24, 25): fill writes a pattern of the address, check
 * and nonzero print the runs that differ from it or from 0 ("dsp-mem: changed D:a-b"), read and
 * pread dump D- or P-space, flac-code reads FW89's DSP code back. fill overwrites whatever is there.
 * fw89 w2182-audio: S75 bring-up (doc/hw/w2182.md, "Audio"): a 2 s 880 Hz tone on the speaker at
 * step 12 as the chip is, then after each step of audio_route_chip_step(); the owner reports
 * after which step he heard it. The display isn't drawn meanwhile; restart afterwards.
 *
 * With the headset plugged in the console is gone (the headset uses USART0's lines), so debug
 * builds also play the tone on the headset when PLAY_PAUSE is held (tone_keys_start()).
 *
 * Serial lines, matched by test/emu/dsp_test.py:
 *   tone: start freq=<hz> seconds=<s> volume=<step> output=<speaker|headset>
 *   tone: done blocks=<n> underruns=<n> silence=<n>
 *   tone: FAIL <step> <errno>
 *   dsp-info: state=<0|-errno> mask=0x<id> personality=<name> volume=<start step>
 *   dsp-info: stream bytes=<n> records=<n> words=<n> from=0x<addr> sha256=<hex> accepted=<0|1>
 *   dsp-info: pipe<p> sent=<n> rejected=<n> timeouts=<n> max_us=<n>
 *   dsp-info: pcm blocks=<n> requests=<n> underruns=<n> silence=<n> step=<n>
 *   dsp-info: flac available=<0|1> frames=<n> refused=<n> slices=<n> samples=<n> busy_us=<n>
 *             run_us=<n> max_slice_us=<n>   (one line; the DSP FLAC decoder's counters since the
 *                                            last `fw89 decode` or `dsp-info flac-reset`)
 *   dsp-power: <down|wake> <0|-errno>
 *   w2182-audio: step <n> <description>: <0|-errno>, flash held off <0|1>
 *   w2182-dump: stock <0|-errno> id=0x<id> now <0|-errno> regs=<n>
 *   w2182-dump: 0x<reg> stock=0x<value> now=0x<value>[ differs]
 *   w2182-dump: pmic <0|-errno> 0x40: <30 bytes, PMIC 0x40-0x5D>
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <platform/audio_route.h>
#include <platform/dsp.h>
#include <platform/input.h>
#include <ui/ui.h>

#include "debug_cmd.h"

#define RATE       44100u
#define TABLE_BITS 10
#define TABLE_SIZE (1u << TABLE_BITS)
#define AMPLITUDE  16384.0 /* half of full scale */
#define CHUNK      320u
/* The PCM producer runs at audiod's output priority (services/audiod), above the UI. */
#define TONE_PRIORITY 180

static int16_t sine[TABLE_SIZE + 1];
static pthread_mutex_t tone_lock = PTHREAD_MUTEX_INITIALIZER;

/* sin(x) for |x| <= pi/2 by its Taylor series to x^13 (error below 1e-9). */
static double taylor_sin(double x) {
	double term = x, sum = x, x2 = x * x;

	for (int n = 1; n <= 6; n++) {
		term = -term * x2 / ((2 * n) * (2 * n + 1));
		sum += term;
	}
	return sum;
}

static void sine_init(void) {
	const double pi = 3.14159265358979323846;

	if (sine[TABLE_SIZE / 4] != 0)
		return;
	for (unsigned int i = 0; i <= TABLE_SIZE; i++) {
		double x = 2 * pi * i / TABLE_SIZE;
		double s;

		if (x <= pi / 2)
			s = taylor_sin(x);
		else if (x <= 3 * pi / 2)
			s = taylor_sin(pi - x);
		else
			s = taylor_sin(x - 2 * pi);
		sine[i] = (int16_t)(s * AMPLITUDE + (s < 0 ? -0.5 : 0.5));
	}
}

/* One sample from the phase (a full turn is 2^32), interpolated between table entries. */
static int16_t sample(uint32_t phase) {
	uint32_t i = phase >> (32 - TABLE_BITS);
	int32_t frac = (int32_t)((phase >> (16 - TABLE_BITS)) & 0xFFFFu);
	int32_t a = sine[i], b = sine[i + 1];

	return (int16_t)(a + (((b - a) * frac) >> 16));
}

static int play_tone(
        unsigned int freq, double seconds, unsigned int volume, enum audio_output output) {
	struct dsp_pcm_config config = {
	        .rate = RATE, .channels = 1, .output = output, .volume = volume};
	uint32_t step = (uint32_t)(((uint64_t)freq << 32) / RATE), phase = 0;
	uint64_t left = (uint64_t)(seconds * RATE + 0.5);
	struct dsp_info before, after;
	int16_t buf[CHUNK];
	int ret;

	sine_init();
	dsp_get_info(&before);
	unsigned long ms = (unsigned long)(seconds * 1000 + 0.5);

	printf("tone: start freq=%u seconds=%lu.%03lu volume=%u output=%s\n", freq, ms / 1000,
	        ms % 1000, volume, output == AUDIO_HEADSET ? "headset" : "speaker");
	fflush(stdout);
	struct sched_param caller, high = {.sched_priority = TONE_PRIORITY};
	int policy;
	bool raised = pthread_getschedparam(pthread_self(), &policy, &caller) == 0 &&
	              pthread_setschedparam(pthread_self(), policy, &high) == 0;

	if ((ret = dsp_pcm_start(&config)) < 0) {
		if (raised)
			pthread_setschedparam(pthread_self(), policy, &caller);
		printf("tone: FAIL start %d\n", -ret);
		return -1;
	}
	while (left) {
		size_t n = left < CHUNK ? (size_t)left : CHUNK;

		for (size_t i = 0; i < n; i++, phase += step)
			buf[i] = sample(phase);
		if ((ret = dsp_pcm_write(buf, n)) < 0) {
			printf("tone: FAIL write %d\n", -ret);
			break;
		}
		left -= n;
	}
	int stop = dsp_pcm_stop();

	if (raised)
		pthread_setschedparam(pthread_self(), policy, &caller);
	if (ret >= 0 && stop < 0) {
		printf("tone: FAIL stop %d\n", -stop);
		ret = stop;
	}
	dsp_get_info(&after);
	if (ret >= 0)
		printf("tone: done blocks=%lu underruns=%lu silence=%lu\n",
		        (unsigned long)(after.pcm.blocks - before.pcm.blocks),
		        (unsigned long)(after.pcm.underruns - before.pcm.underruns),
		        (unsigned long)(after.pcm.silence - before.pcm.silence));
	fflush(stdout);
	return ret < 0 ? -1 : 0;
}

static int tone_locked(
        unsigned int freq, double seconds, unsigned int volume, enum audio_output output) {
	pthread_mutex_lock(&tone_lock);
	int ret = play_tone(freq, seconds, volume, output);
	pthread_mutex_unlock(&tone_lock);
	return ret;
}

int tone(int argc, char *argv[]) {
	struct dsp_info info;
	enum audio_output output = AUDIO_SPEAKER;
	char *end;

	dsp_get_info(&info);
	if (argc < 3 || argc > 5)
		goto usage;
	long freq = strtol(argv[1], &end, 10);
	if (*end || freq < 20 || freq > (long)RATE / 2)
		goto usage;
	double seconds = strtod(argv[2], &end);
	if (*end || seconds <= 0 || seconds > 600)
		goto usage;
	unsigned long volume = info.volume;
	if (argc > 3) {
		volume = strtoul(argv[3], &end, 10);
		if (*end || volume < AUDIO_VOLUME_MUTE || volume > AUDIO_VOLUME_STEPS)
			goto usage;
	}
	if (argc > 4) {
		if (strcmp(argv[4], "headset") == 0)
			output = AUDIO_HEADSET;
		else if (strcmp(argv[4], "speaker") != 0)
			goto usage;
	}
	return tone_locked((unsigned int)freq, seconds, (unsigned int)volume, output);
usage:
	printf("tone: usage: fw89 tone FREQ SECONDS [VOLUME 1-%u [speaker|headset]]\n",
	        AUDIO_VOLUME_STEPS);
	return -1;
}

static void *tone_keys_thread(void *arg) {
	int fd = (int)(intptr_t)arg;
	struct input_event ev[4];

	for (;;) {
		ssize_t n = read(fd, ev, sizeof(ev));

		for (ssize_t i = 0; i < n / (ssize_t)sizeof(ev[0]); i++) {
			if (ev[i].type == INPUT_LONG && ev[i].role == INPUT_ROLE_PLAY_PAUSE) {
				struct dsp_info info;

				dsp_get_info(&info);
				tone_locked(440, 3, info.volume, AUDIO_HEADSET);
			}
		}
	}
	return NULL;
}

int tone_keys_start(void) {
	pthread_t thread;
	int fd = open("/dev/keys", O_RDONLY);

	if (fd < 0)
		return -errno;
	int ret = pthread_create(&thread, NULL, tone_keys_thread, (void *)(intptr_t)fd);
	if (ret != 0) {
		close(fd);
		return -ret;
	}
	pthread_detach(thread);
	return 0;
}

static void print_hex(const uint8_t *p, size_t n) {
	for (size_t i = 0; i < n; i++)
		printf("%02x", p[i]);
}

int dsp_info_cmd(int argc, char *argv[]) {
	struct dsp_info info;

	dsp_get_info(&info);
	printf("dsp-info: state=%d mask=0x%04x personality=%s volume=%u power=%s\n", info.state,
	        info.mask, info.personality, info.volume,
	        !info.powered_down ? "on"
	        : info.gated       ? "gated"
	                           : "pw_down");
	printf("dsp-info: stream bytes=%lu records=%u words=%lu from=0x%08lx boot_us=%lu sha256=",
	        (unsigned long)info.stream_bytes, info.records, (unsigned long)info.words,
	        (unsigned long)info.stream_from, (unsigned long)info.boot_us);
	print_hex(info.sha256, sizeof(info.sha256));
	printf(" accepted=%d\n", info.sha256_accepted);
	for (unsigned int p = 0; p < DSP_PIPES; p++)
		printf("dsp-info: pipe%u sent=%lu rejected=%lu timeouts=%lu max_us=%lu\n", p,
		        (unsigned long)info.pipes[p].sent, (unsigned long)info.pipes[p].rejected,
		        (unsigned long)info.pipes[p].timeouts, (unsigned long)info.pipes[p].max_us);
	printf("dsp-info: pcm blocks=%lu requests=%lu underruns=%lu silence=%lu step=%u\n",
	        (unsigned long)info.pcm.blocks, (unsigned long)info.pcm.requests,
	        (unsigned long)info.pcm.underruns, (unsigned long)info.pcm.silence, dsp_pcm_step());
	struct dsp_flac_stats fs;
	dsp_flac_get_stats(&fs, argc > 1 && !strcmp(argv[1], "flac-reset"));
	printf("dsp-info: flac available=%d frames=%lu refused=%lu slices=%lu samples=%llu "
	       "busy_us=%llu run_us=%llu max_slice_us=%lu\n",
	        dsp_flac_available(), (unsigned long)fs.frames, (unsigned long)fs.refused,
	        (unsigned long)fs.slices, (unsigned long long)fs.samples,
	        (unsigned long long)fs.busy_us, (unsigned long long)fs.wait_us,
	        (unsigned long)fs.max_slice_us);
	return 0;
}

int dsp_power(int argc, char *argv[]) {
	int ret;

	if (argc == 2 && strcmp(argv[1], "down") == 0)
		ret = dsp_power_down();
	else if (argc == 2 && strcmp(argv[1], "wake") == 0)
		ret = dsp_wake();
	else {
		printf("dsp-power: usage: fw89 dsp-power down|wake\n");
		return -1;
	}
	printf("dsp-power: %s %d\n", argv[1], ret);
	return ret < 0 ? -1 : 0;
}

static uint16_t mem_pattern(unsigned int address) {
	return (uint16_t)(address * 0x9E37u ^ 0x5AA5u);
}

static int dsp_mem_usage(void) {
	printf("dsp-mem: usage: fw89 dsp-mem fill|check|nonzero|read|pread ADDR COUNT | flac-code\n");
	return -1;
}

int dsp_mem_cmd(int argc, char *argv[]) {
	static uint16_t buf[0x400];

	if (argc == 2 && strcmp(argv[1], "flac-code") == 0) {
		long bad = dsp_flac_check_code();
		printf("dsp-mem: flac-code differ=%ld\n", bad);
		return bad == 0 ? 0 : -1;
	}
	if (argc != 4)
		return dsp_mem_usage();
	unsigned long address = strtoul(argv[2], NULL, 16), count = strtoul(argv[3], NULL, 16);
	if (address + count > 0x10000u || count == 0)
		return dsp_mem_usage();
	const char *op = argv[1];
	bool nonzero = strcmp(op, "nonzero") == 0;
	unsigned long changed = 0, run_start = 0, run_end = 0;
	bool in_run = false;
	int ret = 0;

	for (unsigned long at = address; at < address + count && ret == 0;) {
		size_t n = address + count - at < 0x400u ? address + count - at : 0x400u;

		if (strcmp(op, "fill") == 0) {
			for (size_t i = 0; i < n; i++)
				buf[i] = mem_pattern(at + i);
			ret = dsp_mem_write((uint16_t)at, buf, n);
		} else if (nonzero || strcmp(op, "check") == 0) {
			/* Runs of words that differ from the pattern (or from 0), gaps under 16 words joined. */
			ret = dsp_mem_read(false, (uint16_t)at, buf, n);
			for (size_t i = 0; i < n && ret == 0; i++) {
				if (buf[i] == (nonzero ? 0 : mem_pattern(at + i)))
					continue;
				changed++;
				if (in_run && at + i - run_end > 16u) {
					printf("dsp-mem: changed D:%04lX-%04lX\n", run_start, run_end);
					in_run = false;
				}
				if (!in_run) {
					in_run = true;
					run_start = at + i;
				}
				run_end = at + i;
			}
		} else if (strcmp(op, "read") == 0 || strcmp(op, "pread") == 0) {
			ret = dsp_mem_read(op[0] == 'p', (uint16_t)at, buf, n);
			for (size_t i = 0; i < n && ret == 0; i += 8) {
				printf("dsp-mem: %c:%04lX", op[0] == 'p' ? 'P' : 'D', at + i);
				for (size_t j = i; j < i + 8 && j < n; j++)
					printf(" %04x", buf[j]);
				printf("\n");
			}
		} else {
			return dsp_mem_usage();
		}
		at += n;
	}
	if (in_run)
		printf("dsp-mem: changed D:%04lX-%04lX\n", run_start, run_end);
	printf("dsp-mem: %s %04lX %04lX ret=%d changed=%lu\n", op, address, count, ret, changed);
	return ret < 0 ? -1 : 0;
}

#define CHIP_TONE_S 2.0
#define CHIP_GAP_US 3000000u
#define CHIP_FREQ   880u
/* The stock S75's default step (doc/hw/dsp-audio-s75.md fact 9), not the RAM boot's quiet 2. */
#define CHIP_VOLUME 12u

/* The S75's one speaker serves calls and ringing (doc/hw/board-s75.md fact 34); the headset shares
 * USART0's lines with the console, so the probe uses the speaker only. */
static void chip_tone(void) {
	tone_locked(CHIP_FREQ, CHIP_TONE_S, CHIP_VOLUME, AUDIO_SPEAKER);
	usleep(CHIP_GAP_US);
}

int w2182_audio_cmd(int argc, char *argv[]) {
	int ret = 0;

	(void)argv;
	if (argc != 1) {
		printf("w2182-audio: usage: fw89 w2182-audio\n");
		return -1;
	}
	printf("w2182-audio: step 0 as started\n");
	fflush(stdout);
	chip_tone();
	for (unsigned int step = 1; step <= AUDIO_CHIP_STEPS; step++) {
		const char *desc;
		bool held;

		ret = audio_route_chip_step(step, &desc, &held);
		printf("w2182-audio: step %u %s: %d, flash held off %d\n", step, desc, ret, held);
		fflush(stdout);
		if (ret < 0 || !held)
			break;
		chip_tone();
	}
	printf("w2182-audio: done %d; switch the phone off and on before using it\n", ret);
	return ret;
}

#define DUMP_MAX 512

int w2182_dump_cmd(int argc, char *argv[]) {
	static uint32_t now[DUMP_MAX];
	const uint16_t *regs;
	const uint32_t *stock;
	uint32_t id;
	size_t n;
	int now_ret;

	(void)argv;
	if (argc != 1) {
		printf("w2182-dump: usage: fw89 w2182-dump\n");
		return -1;
	}
	const int ret = audio_route_chip_regs(&regs, &stock, &id, now, DUMP_MAX, &n, &now_ret);
	printf("w2182-dump: stock %d id=0x%08lx now %d regs=%u\n", ret, (unsigned long)id, now_ret,
	        (unsigned int)n);
	for (size_t i = 0; i < n && (ret == 0 || now_ret == 0); i++) {
		const bool both = ret == 0 && now_ret == 0;

		printf("w2182-dump: 0x%04x stock=0x%08lx now=0x%08lx%s\n", regs[i],
		        ret == 0 ? (unsigned long)stock[i] : 0ul, now_ret == 0 ? (unsigned long)now[i] : 0ul,
		        both && stock[i] != now[i] ? " differs" : "");
		fflush(stdout);
	}
	uint8_t pmic[AUDIO_PMIC_COUNT];
	const int pmic_ret = audio_route_pmic_regs(pmic);

	printf("w2182-dump: pmic %d 0x%02x:", pmic_ret, AUDIO_PMIC_FIRST);
	for (size_t i = 0; i < AUDIO_PMIC_COUNT; i++)
		printf(" %02x", pmic[i]);
	printf("\nw2182-dump: done\n");
	/* The dispatcher paused the UI for the reads (the chip leaves the pin bypass meanwhile). */
	char resume[] = "ui-resume";
	char *resume_argv[] = {resume};
	ui_command(1, resume_argv);
	return ret == 0 || now_ret == 0 ? 0 : -1;
}
