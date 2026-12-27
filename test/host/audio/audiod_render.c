/* SPDX-License-Identifier: MIT */
/*
 * The host pipeline (doc/audiod.md, "Host reference"): plays a file through audiod's player as
 * the phone would, decoder, resampler, EQ and volume, and writes what reaches the output as a
 * stereo WAV at the output rate.
 *
 *   audiod_render IN OUT.wav [--eq PRESET] [--gains G0,G1,G2,G3,G4] [--seek MS] [--volume N]
 *                [--mp3-model N] [--direct 1] [--eq-at FRAMES:PRESET] [--beep-at FRAMES]
 *                [--unready FROM:TO] [--fifo FRAMES]
 *
 * --mp3-model N registers mp3-dsp with the C model of the DSP synthesis, refusing every Nth
 * granule (0: none); --direct 1 adds direct output (doc/mp3-dsp.md) with that model. --eq-at and
 * --beep-at set the EQ or ask for a beep once direct output has played FRAMES. --unready: the DSP
 * can't take granules while the output has FROM to TO frames. --fifo: it sends FRAMES at a time,
 * and keeps the rest, as for a headset.
 *
 * Prints "rate=<out rate> src_rate=<rate> channels=<n> frames=<frames> duration_ms=<ms>
 * direct_frames=<frames the direct output played>".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fakeout.h"

void mp3model_init(unsigned refuse_every);
void fakedirect_ops(struct player_out_ops *ops);
void fakedirect_at(size_t frames, void (*fn)(void *), void *arg);
void fakedirect_unready(size_t from, size_t to);
void fakedirect_fifo(size_t frames);
int fakedirect_history_error(void);

static struct player *player;
static unsigned int at_preset = AUDIOD_EQ_PRESETS;

static void at_eq(void *arg) {
	static const int8_t none[AUDIOD_EQ_BANDS];

	(void)arg;
	player_set_eq(player, at_preset, none);
}

static void at_beep(void *arg) {
	(void)arg;
	player_beep(player, AUDIOD_BEEP_CONFIRM);
}

static int16_t step_db10(unsigned int s) {
	return (int16_t)(s <= 1 ? -1000 : -30 * (int)(AUDIOD_STEPS - s));
}

int main(int argc, char **argv) {
	struct player_config pc = {0};
	struct fakeout fo;
	struct player *p;
	struct audiod_status st;
	unsigned int preset = AUDIOD_EQ_FLAT, level = AUDIOD_VOLUME_MAX;
	int8_t gains[AUDIOD_EQ_BANDS] = {0};
	uint32_t seek = 0;
	struct player_out_ops ops = fakeout_ops;
	int16_t *pcm;
	size_t n;
	int err;

	if (argc < 3) {
		fprintf(stderr,
		        "usage: %s IN OUT.wav [--eq PRESET] [--gains G0,..,G4] [--seek MS] "
		        "[--volume N]\n",
		        argv[0]);
		return 2;
	}
	for (int i = 3; i + 1 < argc; i += 2) {
		if (!strcmp(argv[i], "--eq")) {
			for (preset = 0; preset < AUDIOD_EQ_PRESETS; preset++)
				if (!strcmp(argv[i + 1], audiod_eq_name(preset)))
					break;
			if (preset == AUDIOD_EQ_PRESETS) {
				fprintf(stderr, "unknown preset %s\n", argv[i + 1]);
				return 2;
			}
		} else if (!strcmp(argv[i], "--gains")) {
			preset = AUDIOD_EQ_CUSTOM;
			if (sscanf(argv[i + 1], "%hhd,%hhd,%hhd,%hhd,%hhd", &gains[0], &gains[1], &gains[2],
			            &gains[3], &gains[4]) != 5)
				return 2;
		} else if (!strcmp(argv[i], "--seek")) {
			seek = (uint32_t)strtoul(argv[i + 1], NULL, 0);
		} else if (!strcmp(argv[i], "--volume")) {
			level = (unsigned int)strtoul(argv[i + 1], NULL, 0);
		} else if (!strcmp(argv[i], "--mp3-model")) {
			mp3model_init((unsigned)strtoul(argv[i + 1], NULL, 0));
		} else if (!strcmp(argv[i], "--direct")) {
			if (strtoul(argv[i + 1], NULL, 0))
				fakedirect_ops(&ops);
		} else if (!strcmp(argv[i], "--eq-at")) {
			char *name = strchr(argv[i + 1], ':');

			for (at_preset = 0; name && at_preset < AUDIOD_EQ_PRESETS; at_preset++)
				if (!strcmp(name + 1, audiod_eq_name(at_preset)))
					break;
			if (!name || at_preset == AUDIOD_EQ_PRESETS)
				return 2;
			fakedirect_at(strtoul(argv[i + 1], NULL, 0), at_eq, NULL);
		} else if (!strcmp(argv[i], "--unready")) {
			char *to = strchr(argv[i + 1], ':');

			if (!to)
				return 2;
			fakedirect_unready(strtoul(argv[i + 1], NULL, 0), strtoul(to + 1, NULL, 0));
		} else if (!strcmp(argv[i], "--fifo")) {
			fakedirect_fifo(strtoul(argv[i + 1], NULL, 0));
		} else if (!strcmp(argv[i], "--beep-at")) {
			fakedirect_at(strtoul(argv[i + 1], NULL, 0), at_beep, NULL);
		} else {
			fprintf(stderr, "unknown option %s\n", argv[i]);
			return 2;
		}
	}
	fakeout_init(&fo, 640, false);
	for (unsigned int s = 0; s <= AUDIOD_STEPS; s++)
		pc.step_db10[0][s] = pc.step_db10[1][s] = step_db10(s);
	pc.out = &ops;
	pc.out_ctx = &fo;
	pc.offline = true;
	err = player_create(&pc, &p);
	player = p;
	if (err) {
		fprintf(stderr, "player: %d\n", err);
		return 1;
	}
	player_set_volume(p, level);
	player_set_eq(p, preset, gains);
	err = player_open(p, 0, argv[1], seek, true);
	if (err) {
		fprintf(stderr, "open %s: %d\n", argv[1], err);
		player_destroy(p);
		return 1;
	}
	player_status(p, &st);
	err = player_wait_idle(p, 600000);
	struct player_stats ps;

	player_get_stats(p, &ps);
	player_destroy(p);
	n = fakeout_take(&fo, &pcm);
	if (!err)
		err = wav_write(argv[2], pcm, n / 2, 2, st.out_rate);
	printf("rate=%u src_rate=%u channels=%u frames=%zu duration_ms=%u direct_frames=%llu "
	       "history_error=%d\n",
	        st.out_rate, st.sample_rate, st.channels, n / 2, st.duration_ms,
	        (unsigned long long)ps.direct_frames, fakedirect_history_error());
	free(pcm);
	fakeout_free(&fo);
	return err ? 1 : 0;
}
