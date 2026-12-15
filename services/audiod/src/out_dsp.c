/* SPDX-License-Identifier: MIT */
/* audiod's output on the phone: the DSP manager's PCM path (platform/dsp.h), the PMIC's volume
 * steps (platform/audio_route.h) and headset detection (platform/accessory.h). Also the decoders
 * that run on the DSP (doc/audiod-decoders.md "FLAC on the DSP"), registered when the board's
 * DSP takes FW89 code. Debug builds leave them out with this line in /data/fw89-test.cfg or
 * /card/fw89-test.cfg:
 *   audio.dsp_decoders = 0
 * Serial line: "audiod: dsp decoders <names>|none" */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <hal/pmic.h>
#include <platform/accessory.h>
#include <platform/audio_route.h>
#include <platform/cpu.h>
#include <platform/dsp.h>

#include "audiod/decoder.h"
#include "audiod/flac_dsp.h"
#include "audiod/service.h"
#include "player.h"

static enum audio_output route(unsigned int output) {
	return output == AUDIOD_OUT_HEADSET ? AUDIO_HEADSET : AUDIO_SPEAKER;
}

static int o_start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
	struct dsp_pcm_config c = {
	        .rate = rate,
	        .channels = 2,
	        .output = route(output),
	        .volume = step,
	};

	(void)ctx;
	/* While the DSP plays, idle keeps SDRAM and the PLL clocks (D70). */
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	int err = dsp_pcm_start(&c);
	if (err)
		cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return err;
}

static size_t o_block(void *ctx) {
	(void)ctx;
	return dsp_pcm_block_words();
}

static int o_write(void *ctx, const int16_t *s, size_t n) {
	(void)ctx;
	return dsp_pcm_write(s, n);
}

static int o_volume(void *ctx, unsigned int step) {
	(void)ctx;
	return dsp_midi_running() ? dsp_midi_volume(step) : dsp_pcm_volume(step);
}

static int o_stop(void *ctx) {
	(void)ctx;
	int err = dsp_pcm_stop();
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return err;
}

/* MIDI: the DSP synth with the bank from the flash (doc/audiod.md "MIDI"). */
static int o_midi_bank(void *ctx, struct midi_bank *bank) {
	struct dsp_midi_bank b;
	int err = dsp_midi_bank(&b);

	(void)ctx;
	if (err)
		return err;
	bank->table = b.table;
	bank->words = b.table_words;
	return 0;
}

static int o_midi_start(void *ctx, unsigned int output, unsigned int step, const uint16_t *frame) {
	(void)ctx;
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	int err = dsp_midi_start(route(output), step, frame);
	if (err)
		cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return err;
}

static int o_midi_write(void *ctx, const uint16_t *frame) {
	(void)ctx;
	return dsp_midi_write(frame);
}

static int o_midi_stop(void *ctx) {
	(void)ctx;
	int err = dsp_midi_stop();
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return err;
}

static void o_voice(void *ctx, bool active) {
	(void)ctx;
	int err = audio_route_call(active);

	printf("audiod: handset call %s %d\n", active ? "on" : "off", err);
}

/* The stock's click on a key press: the PMIC's key-click generator (doc/hw/pmic.md fact 39), on
 * the phones whose stock firmware plays it. */
static int o_key_click(void *ctx) {
	(void)ctx;
	if (!fw89_board_is(FW89_PHONE_EL71) && !fw89_board_is(FW89_PHONE_S68))
		return -ENOTSUP;
	return hal_pmic_key_click();
}

static const struct player_out_ops dsp_ops = {
        .voice = o_voice,
        .start = o_start,
        .block = o_block,
        .write = o_write,
        .volume = o_volume,
        .stop = o_stop,
        .midi_bank = o_midi_bank,
        .midi_start = o_midi_start,
        .midi_write = o_midi_write,
        .midi_stop = o_midi_stop,
        .key_click = o_key_click,
};

static int detect(void *ctx) {
	(void)ctx;
	return accessory_detect() == ACCESSORY_HEADSET ? AUDIOD_OUT_HEADSET : AUDIOD_OUT_SPEAKER;
}

#ifdef DEC_HAVE_FLAC
static long flac_frame(void *ctx, const struct dec_flac_frame *f, int16_t *pcm) {
	const struct dsp_flac_frame d = {
	        .data = f->data,
	        .len = f->len,
	        .header_len = f->header_len,
	        .blocksize = f->blocksize,
	        .assignment = f->assignment,
	        .channels = f->channels,
	        .bps = f->bps,
	};

	(void)ctx;
	long n = dsp_flac_decode(&d, pcm);
	return n >= 0 ? n : DEC_ERR_UNSUPPORTED;
}
#endif

#ifdef FW89_DEBUG
/* No sscanf scansets: NuttX is built without CONFIG_LIBC_SCANSET. */
static void read_test_cfg(const char *path, bool *dsp_decoders) {
	static const char key[] = "audio.dsp_decoders";
	FILE *f = fopen(path, "r");
	char line[96];

	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		const char *p = line + strspn(line, " \t");

		if (strncmp(p, key, sizeof(key) - 1))
			continue;
		p += sizeof(key) - 1;
		p += strspn(p, " \t");
		if (*p == '=')
			*dsp_decoders = strtol(p + 1, NULL, 10) != 0;
	}
	fclose(f);
}
#endif

static void register_dsp_decoders(void) {
	bool enabled = true;
	const char *names = "none";

#ifdef FW89_DEBUG
	read_test_cfg("/data/fw89-test.cfg", &enabled);
	read_test_cfg("/card/fw89-test.cfg", &enabled);
#endif
#ifdef DEC_HAVE_FLAC
	static const struct dec_flac_dsp_ops flac_ops = {.frame = flac_frame};

	if (enabled && dsp_flac_available()) {
		dec_flac_dsp_init(&flac_ops);
		if (dec_register(&dec_backend_flac_dsp) == DEC_OK)
			names = dec_backend_flac_dsp.name;
	}
#endif
	printf("audiod: dsp decoders %s\n", names);
}

int audiod_platform_config(struct audiod_config *cfg) {
	struct dsp_info info;

	dsp_get_info(&info);
	if (info.state)
		return info.state;
	memset(cfg, 0, sizeof(*cfg));
	cfg->out = &dsp_ops;
	cfg->priorities = true;
	cfg->accessory = detect;
	accessory_init();
	/* A PMIC gain code is 1.5 dB (doc/hw/dsp-audio-el71.md fact 39); step 1 mutes. */
	for (unsigned int o = 0; o < 2; o++) {
		uint8_t top = audio_route_gain(route(o), AUDIO_VOLUME_STEPS);

		cfg->step_db10[o][0] = cfg->step_db10[o][1] = -1000;
		for (unsigned int s = 2; s <= AUDIO_VOLUME_STEPS; s++)
			cfg->step_db10[o][s] = (int16_t)(-15 * ((int)audio_route_gain(route(o), s) - top));
	}
	register_dsp_decoders();
	return 0;
}
