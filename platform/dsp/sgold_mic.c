/* SPDX-License-Identifier: MIT */
/*
 * SGOLD's microphone (doc/hw/sgold-s66-dsp.md, "The microphone" and "FW89's PCM recorder"). Its way is
 * the stock's voice recorder: the routing script's request first, then command 19 with the mode; at the
 * end command 19 with 0, then the script's reset. Mask ROM 0602 itself records AMR only: every 20 ms it
 * writes one frame to D:D8D7, sets COM flag 14 and raises interrupt line 3. PCM comes from a routine of
 * FW89's own (dsp/recorder), which copies the 160 samples that the ROM would encode.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/sgold.h>

#include "dsp_internal.h"
#include "dsp_recorder_code.h"
#include "mic_internal.h"
#include "sgold_internal.h"

#define VM_AMR_REC  0x0100u
#define VM_AMR_MODE 7u      /* 12.2 kbit/s */
#define VM_PCM_REC  0x0010u /* a bit that the ROM leaves alone; SGOLD2's PCM recorder has the same */
#define READY       (1u << 14)

#define AMR_BLOCKS 16u /* 320 ms for a reader that is held up */
#define PCM_BLOCKS 24u /* 240 ms at 16 kHz */
#define PCM_WORDS  160u
#define PLACES     3u

#define SHARED     0xd800u
#define WORD(name) (FW89_DSP_RECORDER_##name - SHARED)

#define STREAM_END 0x0dee /* no stock's stream has code of its own behind it (P:0FE0: the branches) */

#define FRONT  0x119db4a /* command 2C */
#define CLOCK  0x119e8e8 /* command 25 */
#define FILTER 0x11a0054 /* record 08 */

static uint16_t ring[PCM_BLOCKS * PCM_WORDS];
static uint64_t times[PCM_BLOCKS];
static bool attached, hooked, headset;
static uint16_t stock_hook;
static uint16_t taken; /* of the DSP's count of frames */
static unsigned int place;
#ifdef CONFIG_DEBUG_FEATURES
static bool mute;

void dsp_debug_mic_mute(bool on) {
	mute = on;
}
#endif

static const struct mic_port amr = {.flag = READY, .buffer = 0xd7, .words = DSP_MIC_AMR_WORDS,
        .samples = DSP_MIC_AMR_SAMPLES, .late_us = 10000, .rate = DSP_MIC_NARROW, .blocks = AMR_BLOCKS,
        .ring = ring, .time = times};
static const struct mic_port pcm = {.flag = READY, .buffer = WORD(SLOTS), .words = PCM_WORDS,
        .samples = PCM_WORDS, .late_us = 5000, .blocks = PCM_BLOCKS, .ring = ring, .time = times};
const struct mic_port *mic_port = &pcm;

#define SEND(pipe, ...) sgold_transfer(pipe, (const uint16_t[]){__VA_ARGS__}, \
        sizeof((const uint16_t[]){__VA_ARGS__}) / sizeof(uint16_t))
#define CHECK(expr) do { int result = (expr); if (result < 0) return result; } while (0)
#define CONFIG SGOLD_PIPE_CONFIG
#define OUTPUT SGOLD_PIPE_OUTPUT

static void request(int irq, void *arg) {
	(void)irq;
	(void)arg;
	dsp_mic_request();
}

/* The stock's words with some of this phone's own. */
static int stock_words(uint16_t cmd, unsigned int offset, unsigned int n,
        const uint8_t at[2], const uint16_t own[2]) {
	uint16_t words[16] = {cmd};
	const uint8_t *stock = sgold_route_words(offset, n);

	if (!stock)
		return -EINVAL;
	memcpy(words + 1, stock, n * 2);
	for (unsigned int i = 0; i < 2; i++)
		if (at[i])
			words[at[i]] = own[i];
	return sgold_transfer(CONFIG, words, n + 1);
}

static int gate(const struct fw89_board *b, uint16_t header) {
	return SEND(CONFIG, 0x2b, 5, header, 0x80, 0x7f80, b->mic_gate[1], b->mic_gate[2]);
}

/* One section of a filter record (b1/2, a1/2, b2, a2, b0, Q15) made for 8 kHz, at 16: the bilinear
 * transform's z^-1 = (3z^-1 - 1) / (3 - z^-1). A word may pass 1 then; the section gives way in gain. */
static void widen(uint16_t words[5]) {
	const int32_t w[5] = {(int16_t)words[0], (int16_t)words[1], (int16_t)words[2], (int16_t)words[3],
	                      (int16_t)words[4]};
	const int32_t zeros[3] = {w[4], 2 * w[0], w[2]}, poles[3] = {32768, 2 * w[1], w[3]};
	int32_t n[3], d[3], top;

	for (int i = 0; i < 2; i++) {
		const int32_t *c = i ? poles : zeros;
		int32_t *out = i ? d : n;
		out[0] = 9 * c[0] - 3 * c[1] + c[2];
		out[1] = -3 * c[0] + 5 * c[1] - 3 * c[2];
		out[2] = c[0] - 3 * c[1] + 9 * c[2];
	}
	top = d[0];
	for (int i = 0; i < 3; i++)
		if (abs(n[i]) >= top)
			top = abs(n[i]) + 1;
	words[0] = (uint16_t)((int64_t)n[1] * 32768 / top);
	words[1] = (uint16_t)((int64_t)d[1] * 32768 / d[0]);
	words[2] = (uint16_t)((int64_t)n[2] * 32768 / top);
	words[3] = (uint16_t)((int64_t)d[2] * 32768 / d[0]);
	words[4] = (uint16_t)((int64_t)n[0] * 32768 / top);
}

void sgold_mic_widen(uint16_t *words) {
	if (words[0] == 0x2b && (words[2] & 0xff) == 0x08) {
		widen(words + 3);
		widen(words + 8);
	} else if (words[0] == 0x25 && words[1] == 0x0c) {
		words[5] = words[7] = 0x1020;
	}
}

/* A record's header has its number in the chain in bits 8-12. */
static int chain(const struct fw89_board *b, bool wide) {
	unsigned int n = 0;
	uint16_t filter[13] = {0x2b, 11};

	if (b->mic_levels[0])
		CHECK(SEND(CONFIG, 0x2b, 2, n++ << 8 | 0x13, b->mic_levels[0]));
	if (b->mic_levels[1])
		CHECK(SEND(CONFIG, 0x2b, 2, n++ << 8 | 0x15, b->mic_levels[1]));
	filter[2] = (uint16_t)(n++ << 8 | 0x08);
	const void *words = b->mic_filter ? (const void *)b->mic_filter : sgold_route_words(FILTER, 10);
	if (!words)
		return -EINVAL;
	memcpy(filter + 3, words, 20);
	if (wide) {
		widen(filter + 3);
		widen(filter + 8);
	}
	CHECK(sgold_transfer(CONFIG, filter, 13));
	if (!b->mic_gate[0])
		CHECK(gate(b, (uint16_t)(n++ << 8 | 0x11)));
	if (b->mic_levels[2])
		CHECK(SEND(CONFIG, 0x2b, 2, n++ << 8 | 0x16, b->mic_levels[2]));
	CHECK(SEND(CONFIG, 0x2b, 1, n << 8));
	CHECK(SEND(CONFIG, 0x2b, 1, (n + 1) << 8 | 0x03));
	return b->mic_gate[0] ? gate(b, b->mic_gate[0]) : 0;
}

/* The stock's words 5 and 7 are the I2S line's rate, 1010 for 8 kHz; its player's have 1020 for 16. */
static int clocks(const struct fw89_board *b, bool wide) {
	uint16_t words[12] = {0x25};
	const uint8_t *stock = sgold_route_words(CLOCK, 11);

	if (!stock)
		return -EINVAL;
	memcpy(words + 1, stock, 22);
	words[10] = b->mic_clock;
	if (wide)
		words[5] = words[7] = 0x1020;
	return sgold_transfer(CONFIG, words, 12);
}

bool mic_port_rate(unsigned int rate) {
	mic_port = rate == DSP_MIC_AMR ? &amr : &pcm;
	return rate == DSP_MIC_AMR || rate == DSP_MIC_NARROW || rate == DSP_MIC_WIDE;
}

bool mic_port_block(struct mic_block *b) {
	*b = (struct mic_block){.at = mic_port->buffer};
	if (mic_port == &amr)
		return hal_dsp_flags() & READY;

	unsigned int waiting = (uint16_t)(hal_dsp_shared_get(WORD(COUNT)) - taken);
	if (!waiting)
		return false;
	/* The DSP may be writing the place after the newest: with all of them full, that is the oldest. */
	if (waiting >= PLACES) {
		b->lost = waiting - (PLACES - 1);
		taken = (uint16_t)(taken + b->lost);
		place = (place + b->lost) % PLACES;
		waiting = PLACES - 1;
	}
	b->younger = waiting - 1;
	b->at += place * PCM_WORDS;
	return true;
}

void mic_port_taken(void) {
	hal_dsp_flags_clear(READY);
	taken++;
	place = (place + 1) % PLACES;
}

static int hook_get(uint16_t *hook) {
	hal_dsp_shared_set(WORD(SLOTS), 0xffff);
	CHECK(SEND(CONFIG, DSP_CMD_READ_DSP, FW89_DSP_RECORDER_HOOK, WORD(SLOTS), 1));
	*hook = hal_dsp_shared_get(WORD(SLOTS));
	return 0;
}

static int hook_set(uint16_t hook) {
	hal_dsp_shared_set(WORD(SLOTS), hook);
	return SEND(CONFIG, DSP_CMD_WRITE_DSP, WORD(SLOTS), FW89_DSP_RECORDER_HOOK, 1);
}

/* The routine goes in with every recording: a restarted DSP has lost it. It is read back, since a call
 * of code that isn't there would hang the DSP. The hook is the stock stream's, whose patch the routine
 * calls; it is FW89's own already when it couldn't be given back the last time. */
static int load(void) {
	uint16_t code[sizeof(fw89_dsp_recorder_record_0) / sizeof(uint16_t)], back[sizeof(code) / 2], hook;
	const unsigned int words = sizeof(code) / 2;

	CHECK(hook_get(&hook));
	if (hook >= STREAM_END && (hook != FW89_DSP_RECORDER_CODE || !stock_hook))
		return -EADDRINUSE;
	if (hook != FW89_DSP_RECORDER_CODE)
		stock_hook = hook ? hook : FW89_DSP_RECORDER_NONE;
	memcpy(code, fw89_dsp_recorder_record_0, sizeof(code));
	code[FW89_DSP_RECORDER_STOCK + 1 - FW89_DSP_RECORDER_CODE] = stock_hook;
	hal_dsp_shared_write(WORD(COUNT), code, words);
	CHECK(SEND(CONFIG, DSP_CMD_WRITE_PROG, WORD(COUNT), FW89_DSP_RECORDER_CODE, words));
	for (unsigned int i = 0; i < words; i++)
		hal_dsp_shared_set(WORD(COUNT) + i, 0);
	CHECK(SEND(CONFIG, DSP_CMD_READ_PROG, FW89_DSP_RECORDER_CODE, WORD(COUNT), words));
	hal_dsp_shared_read(WORD(COUNT), back, words);
	if (memcmp(back, code, sizeof(back)))
		return -EIO;
	hal_dsp_shared_set(WORD(COUNT), 0);
	hal_dsp_shared_set(WORD(PLACE), FW89_DSP_RECORDER_SLOTS);
	taken = 0;
	place = 0;
#ifdef CONFIG_DEBUG_FEATURES
	if (mute)
		return 0;
#endif
	hooked = true;
	CHECK(hook_set(FW89_DSP_RECORDER_CODE));
	return 0;
}

/* A routine that stays only calls the stock's patch: nothing else sends its mode. */
static void unhook(void) {
	if (!hooked)
		return;
	int ret = hook_set(stock_hook == FW89_DSP_RECORDER_NONE ? 0 : stock_hook);
	if (ret < 0)
		hal_log(HAL_LOG_WARN, "microphone: the DSP kept FW89's recorder, %d", ret);
	hooked = false;
}

/* Before anything is touched: closing the route would cut what plays. */
int mic_port_hold(void) {
	return sgold_ima_running() || dsp_midi_running() ? -EBUSY : dsp_power_hold();
}

void mic_port_release(void) {
	dsp_power_release();
}

int mic_port_route(unsigned int rate, enum audio_output input) {
	const struct fw89_board *b = fw89_board();
	const bool wide = rate == DSP_MIC_WIDE;

	headset = input == AUDIO_HEADSET;
	if (!attached) {
		CHECK(hal_dsp_irq_attach(3, request, NULL));
		attached = true;
	}
	hal_dsp_irq_enable(3, true);
	if (headset)
		return sgold_headset_record(true, wide);
	CHECK(sgold_audio_reset());
	CHECK(sgold_audio_scale());
	CHECK(SEND(CONFIG, 0x2b, 1, 1));
	CHECK(stock_words(0x2c, FRONT, 14, (const uint8_t[]){2, 4}, b->mic_front));
	CHECK(SEND(CONFIG, 0x24, 0, 0, 4));
	CHECK(SEND(CONFIG, 0x2d, 0x240, 0xda2d, 0, 0, 0, 0, 0, 8000));
	CHECK(chain(b, wide));
	if (!hal_sgold_microphone(true, wide))
		return -EIO;
	CHECK(clocks(b, wide));
	return SEND(CONFIG, 0x2a, 0);
}

int mic_port_start(void) {
	if (mic_port == &pcm) {
		int ret = load();
		if (ret < 0) {
			hal_log(HAL_LOG_WARN, "microphone: FW89's recorder isn't in the DSP, %d", ret);
			return ret;
		}
	}
	const uint16_t mode = mic_port == &pcm ? VM_PCM_REC : VM_AMR_REC | VM_AMR_MODE << 12;
	return SEND(OUTPUT, 0x19, mode, 0x7fff, 0, 0, 0, 0, 0);
}

void mic_port_stop(bool command) {
	if (command)
		SEND(OUTPUT, 0x19, 0);
	unhook();
	int ret = headset ? sgold_headset_record(false, false) : sgold_audio_reset();
	hal_dsp_irq_enable(3, false);
	hal_dsp_flags_clear(READY);
	if (!headset)
		hal_sgold_microphone(false, false);
	struct dsp_mic_stats st;
	dsp_mic_get_stats(&st);
	hal_log(HAL_LOG_INFO, "microphone: %s %u Hz, %u frames, %u late, %u lost, %u..%u us apart, off %d",
	        mic_port == &pcm ? "PCM" : "AMR", (unsigned)st.rate, (unsigned)st.blocks, (unsigned)st.late,
	        (unsigned)st.lost, (unsigned)st.min_step_us,
	        (unsigned)st.max_step_us, ret);
}

int dsp_mic_read_amr(uint16_t frame[DSP_MIC_AMR_WORDS], uint32_t *age_us, unsigned int timeout_ms) {
	return mic_read(frame, DSP_MIC_AMR_WORDS, age_us, timeout_ms);
}
