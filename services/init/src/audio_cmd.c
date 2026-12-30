/* SPDX-License-Identifier: MIT */
/*
 * `fw89 audio ...`: audiod's bus API from the console (application builds), for the emulator tests
 * (test/emu/audiod_test.py). Talks to audiod as a client on BUS_EP_TEST2.
 *
 * `fw89 play FILE [--backend NAME]`: plays FILE; with NAME, the decoder registry tries that
 * backend first (dec_prefer()) until the next `fw89 play` (test/emu/flac_dsp_test.py).
 *   play: <0 or the error>
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef FW89_BLUETOOTH
#include <bluetooth/audio.h>
#endif
#include <platform/dsp.h>
#include <platform/accessory.h>

#include "audiod/audiod.h"
#include "audiod/decoder.h"
#include "audiod/service.h"
#include "audiod/capture.h"
#include "bus/bus.h"
#ifdef FW89_TELEPHONY
#include <telephony/telephony.h>
#endif
#include "debug_cmd.h"

#define TIMEOUT_MS 10000

struct bus *debug_audio_client(void) {
	static struct bus *b;

	if (!b)
		b = bus_open(BUS_EP_TEST2, 0);
	return b;
}

#ifdef FW89_TELEPHONY
static volatile bool call_on;

bool debug_audio_call(void) {
	return call_on;
}
#endif

static const char *state_name(unsigned int s) {
	return s == AUDIOD_PLAYING ? "playing" : s == AUDIOD_PAUSED ? "paused" : "stopped";
}

static unsigned bluetooth_rate(void) {
#ifdef FW89_BLUETOOTH
	return bt_audio_rate();
#else
	return 0;
#endif
}

static int print_status(struct bus *b) {
	struct audiod_status st;
	int err = audiod_client_call(b, AUDIOD_REQ_STATUS, NULL, 0, &st, TIMEOUT_MS);

	if (err)
		return err;
	printf("audio: status state=%s pos=%lu dur=%lu track=%lu format=%u rate=%lu channels=%u "
	       "out_rate=%lu output=%s volume=%u eq=%s next=%u underruns=%lu direct=%u call_volume=%u\n",
	        state_name(st.state), (unsigned long)st.position_ms, (unsigned long)st.duration_ms,
	        (unsigned long)st.track, st.format, (unsigned long)st.sample_rate, st.channels,
	        (unsigned long)st.out_rate, bluetooth_rate() ? "bluetooth" :
	        st.output == AUDIOD_OUT_HEADSET ? "headset" : "speaker",
	        st.volume, audiod_eq_name(st.eq), st.has_next, (unsigned long)st.underruns,
	        (st.flags & AUDIOD_FLAG_DIRECT) != 0, st.call_volume);
	return 0;
}

static int print_stats(bool reset) {
	struct audiod_debug d;
	int err = audiod_debug_stats(&d, reset);

	if (err)
		return err;
	printf("audio: stats underruns=%lu underrun_ms=%lu blocks=%lu ring_min_ms=%lu "
	       "decode_us=%lu output_us=%lu decoded=%llu output=%llu direct=%llu\n",
	        (unsigned long)d.underruns, (unsigned long)d.underrun_ms, (unsigned long)d.blocks,
	        (unsigned long)d.ring_min_ms, (unsigned long)d.decode_us, (unsigned long)d.output_us,
	        (unsigned long long)d.decoded_frames, (unsigned long long)d.output_frames,
	        (unsigned long long)d.direct_frames);
	printf("audio: cache hits=%lu misses=%lu reads=%lu max_wait_ms=%lu ahead=%lu error=%ld "
	       "accessory_changes=%lu events_dropped=%lu\n",
	        (unsigned long)d.cache_hits, (unsigned long)d.cache_misses,
	        (unsigned long)d.cache_reads, (unsigned long)d.cache_max_wait_ms,
	        (unsigned long)d.cache_ahead, (long)d.cache_error, (unsigned long)d.accessory_changes,
	        (unsigned long)d.events_dropped);
	return 0;
}

int audio_cmd(int argc, char *argv[]) {
	struct bus *b = debug_audio_client();
	struct audiod_msg m;
	const char *sub = argc > 1 ? argv[1] : "status";
	int err;

	memset(&m, 0, sizeof(m));
	if (!b) {
		printf("audio: bus %d\n", -errno);
		return -1;
	}
	if (!strcmp(sub, "status")) {
		err = print_status(b);
	} else if (!strcmp(sub, "stats")) {
		err = print_stats(argc > 2 && !strcmp(argv[2], "reset"));
	} else if (!strcmp(sub, "lines")) {
		static const char *const types[] = {"stereo", "mono", "cable"};
		uint32_t l = accessory_lines();
		enum accessory_kind kind = accessory_detect();

		printf("audio: lines rx=%u tx=%u cts=%u rts=%u dcd=%u kind=%d%s%s\n", !!(l & ACCESSORY_RX),
		        !!(l & ACCESSORY_TX), !!(l & ACCESSORY_CTS), !!(l & ACCESSORY_RTS),
		        !!(l & ACCESSORY_DCD), (int)kind, kind == ACCESSORY_HEADSET ? " " : "",
		        kind == ACCESSORY_HEADSET ? types[accessory_headset_type()] : "");
		return 0;
#ifndef FW89_SGOLD_FULL
	} else if (!strcmp(sub, "keep-uart")) {
		accessory_keep_uart();
		printf("audio: keep-uart\n");
		return 0;
#endif
	} else if ((!strcmp(sub, "play") || !strcmp(sub, "open") || !strcmp(sub, "next")) && argc > 2) {
		uint32_t start = argc > 3 ? (uint32_t)strtoul(argv[3], NULL, 10) : 0;

		err = audiod_client_open(
		        b, argv[2], !strcmp(sub, "next") ? 1 : 0, start, !strcmp(sub, "play"), TIMEOUT_MS);
	} else if (!strcmp(sub, "resume")) {
		err = audiod_client_call(b, AUDIOD_REQ_PLAY, NULL, 0, NULL, TIMEOUT_MS);
	} else if (!strcmp(sub, "pause")) {
		err = audiod_client_call(b, AUDIOD_REQ_PAUSE, NULL, 0, NULL, TIMEOUT_MS);
	} else if (!strcmp(sub, "stop")) {
		err = audiod_client_call(b, AUDIOD_REQ_STOP, NULL, 0, NULL, TIMEOUT_MS);
	} else if (!strcmp(sub, "seek") && argc > 2) {
		m.u.value = (uint32_t)strtoul(argv[2], NULL, 10);
		err = audiod_client_call(b, AUDIOD_REQ_SEEK, &m, sizeof(m.u.value), NULL, TIMEOUT_MS);
	} else if (!strcmp(sub, "vol") && argc > 2) {
		m.u.volume.level = (int8_t)atoi(argv[2]);
		err = audiod_client_call(b, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL, TIMEOUT_MS);
	} else if (!strcmp(sub, "eq") && argc > 2) {
		unsigned int p = 0;

		while (p < AUDIOD_EQ_PRESETS && strcmp(argv[2], audiod_eq_name(p)))
			p++;
		m.u.eq.preset = (uint8_t)p;
		for (int i = 0; i < AUDIOD_EQ_BANDS && i + 3 < argc; i++)
			m.u.eq.gains[i] = (int8_t)atoi(argv[i + 3]);
		err = audiod_client_call(b, AUDIOD_REQ_EQ, &m, sizeof(m.u.eq), NULL, TIMEOUT_MS);
	} else if (!strcmp(sub, "beep") && argc > 2) {
		m.u.value = (uint32_t)strtoul(argv[2], NULL, 10);
		err = audiod_client_call(b, AUDIOD_REQ_BEEP, &m, sizeof(m.u.value), NULL, TIMEOUT_MS);
	} else if (!strcmp(sub, "srt")) {
		/* A stock SRT tone (doc/hw/srt.md): `srt N [TARGET]` plays tone N (1..) to the target
		 * (1 DSP, 2 DSP and ringer, 3 ringer), `srt stop` ends it. */
		if (argc > 2 && !strcmp(argv[2], "stop"))
			m.u.value = 0;
		else if (argc > 2 && atoi(argv[2]) > 0)
			m.u.value = AUDIOD_SRT((uint32_t)atoi(argv[2]), argc > 3 ? atoi(argv[3]) : 3);
		else {
			printf("audio: usage: fw89 audio srt N [1|2|3]|stop\n");
			return -1;
		}
		err = audiod_client_call(b, AUDIOD_REQ_SRT, &m, sizeof(m.u.value), NULL, TIMEOUT_MS);
#ifdef FW89_TELEPHONY
	} else if (!strcmp(sub, "call") && argc > 2) {
		/* `call on|off`: as if a call connected or ended; `call SPEAKER MUTED`: its loudspeaker
		 * and microphone, 0 or 1 each (-1: as it is). */
		m.u.call.speaker = m.u.call.muted = -1;
		if (!strcmp(argv[2], "on") || !strcmp(argv[2], "off")) {
			call_on = !strcmp(argv[2], "on");
			bus_send(b, BUS_EP_AUDIOD, AUDIOD_REQ_STATUS, NULL, 0);
			err = 0;
		} else {
			m.u.call.speaker = (int8_t)atoi(argv[2]);
			m.u.call.muted = argc > 3 ? (int8_t)atoi(argv[3]) : -1;
			err = audiod_client_call(b, AUDIOD_REQ_CALL, &m, sizeof(m.u.call), NULL, TIMEOUT_MS);
		}
	} else if (!strcmp(sub, "call-state") && argc > 2) {
		/* What telephony would say: `call-state STATE [CAUSE]` (enum telephony_call_state). */
		const struct telephony_call call = {
		        .state = (uint8_t)atoi(argv[2]), .cause = argc > 3 ? (uint8_t)atoi(argv[3]) : 0};
		err = bus_publish(b, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_CALL, &call, sizeof(call));
		err = err < 0 ? err : 0; /* else the number of subscribers */
	} else if (!strcmp(sub, "call-vol") && argc > 2) {
		m.u.volume.level = (int8_t)atoi(argv[2]);
		m.u.volume.call = 1;
		err = audiod_client_call(b, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL, TIMEOUT_MS);
#endif
	} else if (!strcmp(sub, "unplug-pause") && argc > 2) {
		m.u.options.pause_on_unplug = (uint8_t)atoi(argv[2]);
		err = audiod_client_call(b, AUDIOD_REQ_OPTIONS, &m, sizeof(m.u.options), NULL, TIMEOUT_MS);
	} else {
		printf("audio: usage: fw89 audio status|stats [reset]|lines|play PATH [MS]|open PATH [MS]|"
		       "next PATH|resume|pause|stop|seek MS|vol 0-%u|eq NAME [G0..G4]|beep ID|srt N "
		       "[T]|stop|"
		       "call on|off|SPEAKER [MUTED]|call-state STATE [CAUSE]|call-vol 0-5|unplug-pause "
		       "0|1\n",
		        AUDIOD_VOLUME_MAX);
		return -1;
	}
	printf("audio: %s %d\n", sub, err);
	return err;
}

int play_cmd(int argc, char *argv[]) {
	const struct dec_backend *backend = NULL;
	struct bus *b = debug_audio_client();
	int err;

	if (argc != 2 && !(argc == 4 && !strcmp(argv[2], "--backend"))) {
		printf("play: usage: fw89 play FILE [--backend NAME]\n");
		return -1;
	}
	if (argc == 4 && !(backend = dec_backend_named(argv[3]))) {
		printf("play: no backend %s\n", argv[3]);
		return -1;
	}
	if (!b) {
		printf("play: bus %d\n", -errno);
		return -1;
	}
	dec_prefer(backend);
	err = audiod_client_open(b, argv[1], 0, 0, true, TIMEOUT_MS);
	printf("play: %d\n", err);
	return err;
}

/* A PCM WAV's header, for a microphone recording to look at on a PC. */
static int mic_wav_header(int fd, unsigned rate, uint32_t samples) {
	const uint32_t bytes = samples * 2;
	const uint32_t h[11] = {0x46464952, bytes + 36, 0x45564157, 0x20746D66, 16, 1 | 1 << 16, rate,
	        rate * 2, 2 | 16 << 16, 0x61746164, bytes};
	return lseek(fd, 0, SEEK_SET) == 0 && write(fd, h, sizeof(h)) == (ssize_t)sizeof(h) ? 0
	                                                                                    : -errno;
}

/* mic SECONDS [RATE] [stall] [mute] [hang] [/FILE]: the capture's blocks. A time step over 30 ms is a lost
   block. "mute": FW89's recorder on SGOLD gives nothing, so the mask ROM's AMR one takes over.
   "hang": the DSP hangs after 1 s. A play request meanwhile must be refused (-EBUSY: the capture has the audio path). */
int mic_cmd(int argc, char *argv[]) {
	unsigned seconds = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 0) : 3;
	/* "stall": a reader that falls 300 ms behind a 4-block ring, whose lost blocks must show. */
	bool stall = false, hang = false;
	unsigned rate = 16000;
	const char *path = NULL;
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "stall"))
			stall = true;
#ifdef FW89_DIAGNOSTICS
		else if (!strcmp(argv[i], "hang"))
			hang = true;
#endif
#ifdef FW89_SGOLD_FULL
		else if (!strcmp(argv[i], "mute"))
			dsp_debug_mic_mute(true);
#endif
		else if (argv[i][0] == '/')
			path = argv[i];
		else
			rate = (unsigned)strtoul(argv[i], NULL, 0);
	}
	int fd = path ? open(path, O_RDWR | O_CREAT | O_TRUNC, 0666) : -1;
	struct bus *b = debug_audio_client();
	struct audiod_capture *c = audiod_capture_create(rate, stall ? 4 : 100);
	if (!b || !c || (path && (fd < 0 || mic_wav_header(fd, rate, 0)))) {
		audiod_capture_unref(c);
		if (fd >= 0)
			close(fd);
		printf("mic: FAIL no bus, memory or file, or a rate that isn't 8000 or 16000\n");
		return -EINVAL;
	}
	struct audiod_msg m = {.u.capture.capture = (uint64_t)(uintptr_t)c};
	int err = audiod_client_call(b, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL, TIMEOUT_MS);
	if (err) {
		audiod_capture_unref(c);
		if (fd >= 0)
			close(fd);
		printf("mic: FAIL capture %d\n", err);
		return err;
	}
	int16_t pcm[AUDIOD_CAPTURE_BLOCK_MAX];
	uint64_t first = 0, last = 0, sq = 0;
	unsigned long samples = 0, crossings = 0;
	unsigned blocks = 0, gaps = 0, max_gap = 0;
	uint32_t written = 0;
	int peak = 0, prev = 0, play = 1;
	long n = 0;
	while (blocks < seconds * AUDIOD_CAPTURE_BLOCKS_S) {
		uint64_t t;
		n = audiod_capture_read(c, pcm, AUDIOD_CAPTURE_BLOCK_MAX, &t, hang ? 5000 : 500);
		if (n <= 0)
			break;
		if (blocks) {
			unsigned gap = (unsigned)((t - last) / 1000);
			gaps += gap > 30;
			max_gap = gap > max_gap ? gap : max_gap;
		} else {
			first = t;
		}
		last = t;
		if (fd >= 0) {
			if (write(fd, pcm, (size_t)n * 2) != n * 2) {
				n = -errno;
				break;
			}
			written += (uint32_t)n;
		}
		/* The first blocks hold the uplink's start-up, not the microphone. */
		for (long i = 0; blocks >= 5 && i < n; i++) {
			int v = pcm[i];
			sq += (uint64_t)((int64_t)v * v);
			peak = abs(v) > peak ? abs(v) : peak;
			crossings += (prev < 0) != (v < 0);
			prev = v;
		}
		samples += blocks >= 5 ? (unsigned long)n : 0;
		if (++blocks == 25)
			play = audiod_client_call(b, AUDIOD_REQ_PLAY, NULL, 0, NULL, TIMEOUT_MS);
		if (stall && blocks == 100)
			usleep(300000);
#ifdef FW89_DIAGNOSTICS
		if (hang && blocks == AUDIOD_CAPTURE_BLOCKS_S)
			dsp_debug_hang();
#endif
	}
	if (!audiod_capture_shutdown(c))
		err = audiod_client_call(
		        b, AUDIOD_REQ_CAPTURE_STOP, &m, sizeof(m.u.capture), NULL, TIMEOUT_MS);
	long end = audiod_capture_read(c, pcm, AUDIOD_CAPTURE_BLOCK_MAX, NULL, 1000);
	while (end > 0)
		end = audiod_capture_read(c, pcm, AUDIOD_CAPTURE_BLOCK_MAX, NULL, 1000);
#ifdef FW89_SGOLD_FULL
	dsp_debug_mic_mute(false);
#endif
	uint32_t dropped = audiod_capture_dropped(c);
	audiod_capture_unref(c);
	if (fd >= 0) {
		int r = mic_wav_header(fd, rate, written);
		if (close(fd) != 0 || r)
			n = -EIO;
	}
	double rms = samples ? __builtin_sqrt((double)sq / (double)samples) : 0;
	printf("mic: %u Hz, %u blocks over %lu ms, gaps %u (max %u ms), dropped %lu, peak %d, rms %d, "
	       "%lu Hz, play during capture %d, stop %d, end %ld\n",
	        rate, blocks, (unsigned long)((last - first) / 1000), gaps, max_gap,
	        (unsigned long)dropped, peak, (int)rms,
	        samples ? (unsigned long)((uint64_t)crossings * (rate / 2) / samples) : 0ul, play, err,
	        end);
#ifndef FW89_SGOLD_FULL
	struct dsp_mic_stats st;
	dsp_mic_get_stats(&st);
	printf("mic: DSP at %lu Hz: %lu blocks, late %lu, lost %lu, %lu to %lu us apart, copy up to "
	       "%lu us, timeouts %lu\n",
	        (unsigned long)st.rate, (unsigned long)st.blocks, (unsigned long)st.late,
	        (unsigned long)st.lost, (unsigned long)st.min_step_us, (unsigned long)st.max_step_us,
	        (unsigned long)st.max_copy_us, (unsigned long)st.timeouts);
#endif
	bool ok = n > 0 && !err && end == -EPIPE && play == -EBUSY;
	printf("mic: %s\n", ok ? "PASS" : "FAIL");
	return ok ? 0 : -EIO;
}
