/* SPDX-License-Identifier: MIT */
/*
 * The stock audio-routing script's interpreter and executor (doc/hw/audio-scripts.md, D85),
 * written from that write-up. Plain C over a word array with the side effects behind callbacks, so
 * the host tests run it too. One request walks the script's decision tree from an entry node and
 * executes the commands of the branches the selectors pick: PMIC audio register writes, DSP
 * runtime commands, waits and the external amplifier handshake.
 *
 * A bad script fails the request, never the caller: every word read is bounds-checked, the call
 * stack is 32 deep (fact 10) and a request runs at most RS_MAX_STEPS commands.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RS_HEADER_WORDS 0x1Bu
#define RS_SELECTORS    21u /* the SGOLD's; the SGOLD2 has the first 15 */
#define RS_STACK        32u
#define RS_MAX_STEPS    100000u
#define RS_PMIC_FIRST   0x40u /* the shadowed audio registers, 0x40-0x5F */
#define RS_PMIC_COUNT   0x20u
#define RS_DSP_MAX      26u /* E71 DConfJTab: count + 25 words */

/* Header words naming the entry nodes (fact 22). */
enum rs_entry {
	RS_ON = 0x10,     /* the first user */
	RS_OFF = 0x11,    /* the last user leaves */
	RS_JOIN = 0x12,   /* another user joins */
	RS_LEAVE = 0x13,  /* a user leaves, others remain */
	RS_CHANGE = 0x14, /* volume or MMI change */
};

/* Selector numbers (fact 23); sel[n - 1] holds selector n. */
enum rs_selector {
	RS_SEL_TEST_MODE = 1,
	RS_SEL_ACTION,
	RS_SEL_FORMAT,
	RS_SEL_MMI_OPT,
	RS_SEL_WIRED_ACC,
	RS_SEL_BT_ACC,
	RS_SEL_ASP,
	RS_SEL_PROV_ID,
	RS_SEL_VOLUME,
	RS_SEL_SM_VOICE,
	RS_SEL_AUDIO_MUTE,
	RS_SEL_AUDIO_VIS,
	RS_SEL_EQUALIZER,
	RS_SEL_3D_AUDIO,
	RS_SEL_SAMPLE_CHN,
};

/* Selector values FW89 uses (the names in tools/audio_scripts.py SELECTORS). */
enum {
	RS_ACTION_SPEAKER = 0,
	RS_ACTION_WIRED = 1,
	RS_ACTION_RECORD = 6,
	RS_ACTION_RECORD_WIRED = 7,
	RS_FORMAT_CALL = 1,
	RS_FORMAT_AMR = 2,
	RS_FORMAT_SSE160 = 4,
	RS_FORMAT_ADPCM0 = 8,
	RS_FORMAT_PCM0 = 10,
	RS_FORMAT_SRTDSP = 12,
	RS_MMI_HANDSFREE = 2, /* 1 and 3, the alternatives, are empty on every phone (fact 66) */
	RS_MUTE_UPLINK = 1,
	RS_WIRED_HSET_MONO = 7,
	RS_WIRED_HSET_ST = 8,
	RS_SM_FREQ32 = 6,
	RS_SM_FREQ44 = 7,
	RS_SM_FREQ48 = 8,
	RS_CHN_MONO = 0,
	RS_CHN_STEREO = 1,
};

/*
 * The SGOLD stocks' scripts (DSP mask 0602, doc/hw/audio-scripts.md "SGOLD") have a header and
 * selectors of their own. rs_init() tells the two apart by the header. RS_ON, RS_OFF and RS_CHANGE
 * are the entries they have; ASP is always as sel gives it.
 */
enum rs_sgold_selector {
	RS_SG_WIRED_ACC = 1,
	RS_SG_MMI_OPT = 4,
	RS_SG_DL_DEST = 5,
	RS_SG_DL_PCM0 = 6,
	RS_SG_UL_SOURCE = 7,
	RS_SG_AUDIO_MODE = 8,
	RS_SG_VOICE_MEMO = 9,
	RS_SG_MIC_MUTE = 11,
	RS_SG_VOL_SPEECH = 14,
	RS_SG_VOL_PLAYER = 15,
	RS_SG_PCM0_RATE = 17,
	RS_SG_ASP = 20,
};

/* The names in tools/audio_scripts.py SGOLD_SELECTORS. */
enum {
	RS_SG_DL_SPEAKER = 1,
	RS_SG_DL_HEADSET = 3,
	RS_SG_UL_MIC = 1,
	RS_SG_UL_HEADSET = 2,
	RS_SG_MODE_CALL = 1,
	RS_SG_MODE_PLAY = 3,
	RS_SG_MODE_TONE = 4,
	RS_SG_MODE_RECORD = 5,
	RS_SG_PCM0_ADPCM = 3, /* and the synth */
	RS_SG_MEMO_RECORD = 1,
	RS_SG_FREQ16 = 3,
	RS_SG_FREQ32 = 6,
	RS_SG_ASP_ON = 0,
	RS_SG_ASP_OFF = 1,
	RS_SG_MIC_ON = 1,
	RS_SG_MMI_HANDSFREE = 2,
	RS_SG_WIRED_MONO = 7,
	RS_SG_WIRED_STEREO = 8,
	RS_SG_VOLUMES = 5,
};

/* rs_request()'s device for the ASP rule (fact 16); RS_ASP_GIVEN keeps sel's ASP as it is. */
#define RS_ASP_GIVEN (-1)

struct rs_ops {
	/* One PMIC register write (the shadow is already updated). */
	int (*pmic)(void *ctx, uint8_t reg, uint8_t value);
	/* One DSP command: pipe 1 or 2 (enum dsp_pipe), id, n words. */
	int (*dsp)(void *ctx, unsigned int pipe, uint16_t id, const uint16_t *words, size_t n);
	/* 30 WaitMS: waits and returns 0, or returns RS_SUSPEND to have the request suspended here
	 * (the stock's timer, fact 21): rs_resume() goes on once the time is up. */
	int (*wait_ms)(void *ctx, unsigned int ms);
	/* 31 ExtLSMic, 34 ExtLS, 35 ExtMic: the external amplifier client (fact 21). */
	int (*ext)(void *ctx, unsigned int op, unsigned int value);
	/* The resource MONO_CONTROL/STEREO_CONTROL bit 2 holds (fact 51): acquired when the first of
	 * the two sets it, released when the last clears it. May be NULL. */
	void (*vote)(void *ctx, bool hold);
	/* Opcodes 21 and 23 store their words (fact 20), opcode 32 Exit, and anything the executor
	 * doesn't know: for logs and the tests. May be NULL. */
	void (*note)(void *ctx, const char *what, unsigned int a, unsigned int b);
	/* 1D ASetVolt for supply 12, the microphone's: bit 6 of SWITCH_MUX_2 when NULL. */
	int (*supply)(void *ctx, bool on);
};

struct rs_script {
	const uint16_t *w;
	size_t n;
};

#define RS_SUSPEND 1

/* A request's walk through the tree: the call stack (fact 10) and the branch being run. */
struct rs_frame {
	uint32_t pos;
	uint8_t count, done;
};

struct rs_walk {
	struct rs_frame stack[RS_STACK];
	uint8_t depth;
	bool active;    /* a request is running or suspended */
	bool selecting; /* pos is a node, not a command */
	uint32_t pos;
	uint8_t count, done;
	uint8_t sel[RS_SELECTORS];
};

struct rs_state {
	struct rs_script s;
	struct rs_walk walk;
	bool sgold;
	uint8_t selectors;                      /* how many the script may choose by */
	uint8_t scaling;                        /* the header word of DSetScal's first default */
	uint8_t entries[RS_CHANGE - RS_ON + 1]; /* their header words; 0: the script has none */
	uint32_t volume_node; /* the last one that chose by a volume, for scripts without RS_CHANGE */
	const struct rs_ops *ops;
	void *ctx;
	uint8_t shadow[RS_PMIC_COUNT];
	uint16_t counters[8]; /* the JTAB record numbers per header group (fact 12) */
	uint16_t bank;        /* 0 or 0x80 (fact 13) */
	bool absolute;
	bool jtab_negate;
	uint16_t asp_value; /* opcode 37's argument in the last ASP dry run */
	bool asp_zero;      /* the last dry run gave 0 (the stock's A8EA7CA8, fact 16) */
	bool voted;
	bool dry;
	unsigned int steps;
	uint16_t pos; /* the command being run, for errors */
};

/*
 * Checks a script's header (fact 3): length, the format words 2, 22, 1, 4 and the entry
 * positions; for the SGOLD's, the mask and its format words. 0 or -EBADMSG.
 */
int rs_script_check(const uint16_t *w, size_t n);

/* State for a checked script; shadow: registers 0x40-0x5F as the PMIC holds them. */
void rs_init(struct rs_state *st, const uint16_t *w, size_t n, const struct rs_ops *ops, void *ctx,
        const uint8_t shadow[RS_PMIC_COUNT]);

/*
 * One request at entry (enum rs_entry) as the stock makes it (doc/hw/audio-scripts.md,
 * "Sequence"): the request state is reset; for every entry but RS_CHANGE the ASP dry run comes
 * first and, unless device is RS_ASP_GIVEN, sets sel's ASP from the stock's rule for that device
 * (fact 24's device codes). Returns 0, the first failing callback's error, -EBADMSG for a script
 * error (st->pos names the command), -ECANCELED when the script ran Exit, RS_SUSPEND when a wait
 * suspended it, -EBUSY while an earlier request is suspended, or -EINVAL for an entry the script
 * doesn't have. A SGOLD script without RS_CHANGE runs the last node again that chose by a volume,
 * as its stock does, and needs an "on" before.
 */
int rs_request(struct rs_state *st, unsigned int entry, uint8_t sel[RS_SELECTORS], int device);

/* A suspended request: true until rs_resume() has run it to its end or an error. */
bool rs_suspended(const struct rs_state *st);
/* Goes on with a suspended request after its wait; returns as rs_request() (0 when none). */
int rs_resume(struct rs_state *st);

/*
 * The same without any side effect: the commands are decoded and executed against a copy of the
 * state with the callbacks given (for the gain per volume step, the tests).
 */
int rs_simulate(const struct rs_state *st, unsigned int entry, uint8_t sel[RS_SELECTORS],
        int device, const struct rs_ops *ops, void *ctx);
