/* SPDX-License-Identifier: MIT */
/*
 * SGOLD's microphone: the stock's voice recorder (doc/hw/sgold-s66-dsp.md, "The microphone"). Mask
 * ROM 0602 records AMR only: every 20 ms it writes one frame to D:D8D7, sets COM flag 14 and raises
 * interrupt line 3. The routing script's request comes first, then command 19 with the mode; at the
 * end command 19 with 0, then the script's reset.
 */
#include <errno.h>
#include <string.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/sgold.h>

#include "dsp_internal.h"
#include "mic_internal.h"
#include "sgold_internal.h"

#define VM_AMR_REC  0x0100u
#define VM_AMR_MODE 7u /* 12.2 kbit/s */
#define BLOCKS      16u /* 320 ms for a reader that is held up */

#define FRONT  0x119db4a /* command 2C */
#define CLOCK  0x119e8e8 /* command 25 */
#define FILTER 0x11a0054 /* record 08 */

static uint16_t ring[BLOCKS * DSP_MIC_AMR_WORDS];
static uint64_t times[BLOCKS];
static bool attached;

const struct mic_port mic_port = {.flag = 1u << 14, .buffer = 0xd7, .words = DSP_MIC_AMR_WORDS,
        .samples = DSP_MIC_AMR_SAMPLES, .late_us = 10000, .blocks = BLOCKS, .ring = ring, .time = times};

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

/* A record's header has its number in the chain in bits 8-12. */
static int chain(const struct fw89_board *b) {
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
	CHECK(sgold_transfer(CONFIG, filter, 13));
	if (!b->mic_gate[0])
		CHECK(gate(b, (uint16_t)(n++ << 8 | 0x11)));
	if (b->mic_levels[2])
		CHECK(SEND(CONFIG, 0x2b, 2, n++ << 8 | 0x16, b->mic_levels[2]));
	CHECK(SEND(CONFIG, 0x2b, 1, n << 8));
	CHECK(SEND(CONFIG, 0x2b, 1, (n + 1) << 8 | 0x03));
	return b->mic_gate[0] ? gate(b, b->mic_gate[0]) : 0;
}

bool mic_port_rate(unsigned int rate) {
	return rate == DSP_MIC_NARROW;
}

/* Before anything is touched: closing the route would cut what plays. */
int mic_port_hold(void) {
	return sgold_ima_running() || dsp_midi_running() ? -EBUSY : 0;
}

void mic_port_release(void) {
}

int mic_port_route(unsigned int rate, enum audio_output input) {
	const struct fw89_board *b = fw89_board();

	(void)rate;
	(void)input;
	if (!attached) {
		CHECK(hal_dsp_irq_attach(3, request, NULL));
		attached = true;
	}
	hal_dsp_irq_enable(3, true);
	CHECK(sgold_audio_reset());
	CHECK(sgold_audio_scale());
	CHECK(SEND(CONFIG, 0x2b, 1, 1));
	CHECK(stock_words(0x2c, FRONT, 14, (const uint8_t[]){2, 4}, b->mic_front));
	CHECK(SEND(CONFIG, 0x24, 0, 0, 4));
	CHECK(SEND(CONFIG, 0x2d, 0x240, 0xda2d, 0, 0, 0, 0, 0, 8000));
	CHECK(chain(b));
	if (!hal_sgold_microphone(true))
		return -EIO;
	CHECK(stock_words(0x25, CLOCK, 11, (const uint8_t[]){10, 0}, (const uint16_t[]){b->mic_clock, 0}));
	return SEND(CONFIG, 0x2a, 0);
}

int mic_port_start(void) {
	return SEND(OUTPUT, 0x19, VM_AMR_REC | VM_AMR_MODE << 12, 0x7fff, 0, 0, 0, 0, 0);
}

void mic_port_stop(bool command) {
	if (command)
		SEND(OUTPUT, 0x19, 0);
	int ret = sgold_audio_reset();
	hal_dsp_irq_enable(3, false);
	hal_dsp_flags_clear(mic_port.flag);
	hal_sgold_microphone(false);
	struct dsp_mic_stats st;
	dsp_mic_get_stats(&st);
	hal_log(HAL_LOG_INFO, "microphone: %u frames, %u late, %u lost, %u..%u us apart, off %d",
	        (unsigned)st.blocks, (unsigned)st.late, (unsigned)st.lost, (unsigned)st.min_step_us,
	        (unsigned)st.max_step_us, ret);
}

int dsp_mic_read_amr(uint16_t frame[DSP_MIC_AMR_WORDS], uint32_t *age_us, unsigned int timeout_ms) {
	return mic_read(frame, DSP_MIC_AMR_WORDS, age_us, timeout_ms);
}
