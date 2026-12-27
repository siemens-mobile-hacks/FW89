/* SPDX-License-Identifier: MIT */
/*
 * Audio routing (doc/architecture.md section 6, "Audio"; D85): the phone's stock audio-routing
 * script, run by FW89's interpreter (platform/audio, doc/hw/audio-scripts.md), sets up the DSP's
 * processing graph and the PMIC's paths and gains for what plays. Players are its users: the
 * first one's open is the script's "on" request, another's "e12", a volume change "e14", a close
 * "e13" while others remain and "off" for the last (fact 22). What the script doesn't send stays
 * with the player: the PCM buffer protocol and its start and stop commands, the synth's waves
 * and frames.
 *
 * Volume steps run from 1 (mute) to AUDIO_VOLUME_STEPS, as in the stock firmware (the script's
 * Volume selector is step - 1).
 *
 * Requests run in the caller's thread, one at a time. Open and close wait out the script's waits
 * (nothing plays then). A volume change returns at its first wait and the rest runs from
 * audio_route_poll(), which the players call with every block, or before the next request
 * (doc/audiod.md, "Routing").
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum audio_output {
	AUDIO_SPEAKER,
	AUDIO_HEADSET,
	AUDIO_EARPIECE, /* calls and their tones only */
};

/* The wired headset's kind, which the script has routes of its own for. */
enum audio_headset {
	AUDIO_HEADSET_STEREO,
	AUDIO_HEADSET_MONO,
	AUDIO_HEADSET_CABLE, /* the music cable: a stereo headset, but calls stay on the earpiece */
};
/* What AUDIO_HEADSET is, for the requests that follow; a stereo headset until told. */
void audio_route_headset(enum audio_headset kind);

#define AUDIO_VOLUME_STEPS 16
#define AUDIO_VOLUME_MUTE  1

enum audio_route_user {
	AUDIO_ROUTE_PCM,  /* platform/dsp pcm.c, the PCM player */
	AUDIO_ROUTE_MIDI, /* platform/dsp midi.c, the wavetable synth */
	AUDIO_ROUTE_CALL, /* exclusive, managed by audio_route_call() */
	AUDIO_ROUTE_RECORD, /* platform/dsp mic.c, the microphone (the stock's sound recorder) */
	AUDIO_ROUTE_TONE,   /* exclusive, managed by audio_route_tone_open() */
	AUDIO_ROUTE_USERS,
};

struct audio_route_config {
	enum audio_output output;
	unsigned int rate;     /* Hz: 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000 */
	unsigned int channels; /* 1 or 2 */
	unsigned int step;     /* AUDIO_VOLUME_MUTE to AUDIO_VOLUME_STEPS */
	bool muted;            /* a call's microphone is off */
};

/* The PMIC's boot mutes and the script: found, checked, its state set up. Once at start-up. */
int audio_route_init(void);
/* 0 when the script was found and accepted, else why not (-ENOENT, -EACCES, -EBADMSG). */
int audio_route_ready(void);

/* A user starts: the script's "on" or "e12" request. */
int audio_route_open(enum audio_route_user user, const struct audio_route_config *config);
/* A user's volume step: "e14"; may finish later, from audio_route_poll(). */
int audio_route_volume(enum audio_route_user user, unsigned int step);
/* A user stops: "e13" or "off". */
int audio_route_close(enum audio_route_user user);
/* Runs the rest of a suspended request once its wait is over; cheap otherwise. */
void audio_route_poll(void);

/* Connected speech, serialized by audiod's output thread: its level from 1 to AUDIO_CALL_LEVELS, or
 * 0 when the call is over. Another output or the microphone switched closes the route and opens it
 * again, as the stock does; another level alone is a volume request. The SGOLD's stocks have four
 * levels and no close in between (platform/dsp/sgold_call.c). */
#define AUDIO_CALL_LEVELS       5
#define AUDIO_CALL_LEVELS_SGOLD 4
struct audio_call {
	unsigned int level;
	enum audio_output output;
	bool muted;
};
int audio_route_call(const struct audio_call *call);
/* The level of a phone whose user has chosen none. */
unsigned int audio_route_call_default(void);
/* The stock's steps for its five levels (doc/hw/audio-scripts.md fact 64). */
static inline unsigned int audio_call_step(unsigned int level) {
	static const uint8_t steps[AUDIO_CALL_LEVELS] = {2, 5, 9, 13, 16};

	return steps[level < 1 ? 0 : (level > AUDIO_CALL_LEVELS ? AUDIO_CALL_LEVELS : level) - 1];
}

/*
 * The DSP's tone generator (doc/hw/srt.md fact 20), a module of the graph. During a call it is the
 * call's own, in the call's output and level; otherwise audio_route_tone_open() sets up a route for
 * it alone, -EBUSY while anything else has one. *tone gets what lib/srt's block needs. audiod's
 * output thread calls all three.
 */
struct audio_tone {
	int16_t param[2];
	uint16_t rate; /* Hz */
	uint8_t volume; /* percent */
	bool in_call;
};
int audio_route_tone_open(enum audio_output output, unsigned int step, struct audio_tone *tone);
int audio_route_tone(const int16_t block[9]);
int audio_route_tone_close(void);

/*
 * The stock's click on a key press, the PMIC's key-click generator (doc/hw/pmic.md fact 42):
 * every SGOLD2 phone has it (fact 44). 0 or a negative errno. audiod's output thread calls it.
 */
int audio_route_key_click(void);

/*
 * A stock SRT tone (doc/hw/srt.md): the table the image carries (D124) (0, *data and
 * *size; else -ENOENT; the records are read with lib/srt's srt_record_at()), and the outputs the
 * stock's player has, for audiod to give its srt_out: the PMIC's 0x40 and 0x42 through the
 * script's write, the ringer on CAPCOM1 CC5 (hal/ringin.h; the MONO_CONTROL write with bit 2
 * holds it, as the stock's PASIC does). The synthesizer and the motor have no binding.
 */
int audio_route_srt_table(const uint8_t **data, size_t *size);
int audio_route_srt_gain_get(uint8_t *gain);
int audio_route_srt_mono_get(uint8_t *mono);
int audio_route_srt_gain_set(uint8_t gain);
int audio_route_srt_mono_set(uint8_t mono);
/* The ringer's gain at a volume step, mute for a step out of range. -ENOTSUP without a ringer: only the DSP
 * plays tones on SGOLD. */
int audio_route_srt_level(unsigned int step, uint8_t *gain);
/* A ringer note in Hz, or silence for 0. */
int audio_route_srt_ringer(unsigned int note);

/* Bluetooth digital gain in Q15. Level 0 mutes and 20 is unity. */
uint16_t audio_wireless_gain(unsigned level);

/* The PMIC gain code (low 6 bits of the gain register) the script gives a PCM user at a step on
 * an output, from a request run without side effects; HAL_PMIC_GAIN_MUTE when unknown. */
uint8_t audio_route_gain(enum audio_output output, unsigned int step);

struct audio_route_info {
	int state;          /* audio_route_ready() */
	uintptr_t script;   /* where it is read */
	uint16_t words;     /* its length */
	uint16_t version;   /* header word 0 */
	uint8_t sha256[4];  /* the start of its hash */
	unsigned int users; /* bit per enum audio_route_user */
	uint32_t requests, errors;
	int last_error;
	uint16_t error_pos; /* the script position of the last error */
};
void audio_route_info(struct audio_route_info *info);

/*
 * S75 bring-up: one step of the W2182 audio probe (doc/hw/w2182.md, "Audio"), cumulative from 1
 * to AUDIO_CHIP_STEPS: 1 the display's pin bypass off (CLK32 on), 2-5 stock register writes, 6
 * the pin bypass on again. *desc names the step; *held_off is hal/w2182's flash LED hold-off
 * after it. -ENODEV on other boards or without the chip, -EINVAL for an unknown step.
 */
#define AUDIO_CHIP_STEPS 6
int audio_route_chip_step(unsigned int step, const char **desc, bool *held_off);

/*
 * S75 bring-up: the stock's I2S routing in the chip (doc/hw/w2182.md fact 66): out of the pin
 * bypass, the routing writes, back into the bypass (the state the stock plays its melody in).
 * The UI must not draw meanwhile. *held_off as above; -ENODEV on other boards or without the chip.
 */
int audio_route_chip_route(bool *held_off);

/*
 * S75 bring-up: the W2182 registers the stock uses (hal_w2182_snapshot(), hal_w2182_dump()):
 * *regs and *stock as the stock left them before FW89's reset (memory card boot; the result
 * -ENODATA after a RAM boot), and now[] read from the chip now (its own result in *now_ret).
 * -ENODEV on other boards.
 */
int audio_route_chip_regs(const uint16_t **regs, const uint32_t **stock, uint32_t *stock_id,
        uint32_t *now, size_t n, size_t *count, int *now_ret);
/*
 * S75 bring-up: the SGOLD2 side of the chip's paths, read only: pin bypass, CLK32 (CGU_CON2 and
 * GPIO 61), the chip's power and bypass pins and the I2S2 pins' GPIO configurations. -ENODEV on
 * other boards.
 */
struct audio_route_chip_pins {
	bool powered, bypassed, clk32;
	uint32_t con2, clk32_pin, dif_bypass, reset, mm_en;
	uint32_t i2s[6]; /* CLK0, RX, TX, WA0, CLK1, WA1 */
};
int audio_route_chip_pins(struct audio_route_chip_pins *p);

/* The PMIC's audio registers 0x40-0x5D read now (read only; 0 or the first read's error). */
#define AUDIO_PMIC_FIRST 0x40u
#define AUDIO_PMIC_COUNT 0x1Eu
int audio_route_pmic_regs(uint8_t values[AUDIO_PMIC_COUNT]);
