/* SPDX-License-Identifier: MIT */
/*
 * A receive-only look at the GSM network on the CX70 (doc/hw/gsm-l1-sgold.md): the power of every
 * channel, then the FCCH and the SCH of the strongest ones. The sequence is SieGSM's gsm-sync
 * test (third_party/siegsm/test/emu/gsm-sync), whose windows, masks and DSP commands the CX70's
 * stock uses too; the PMB6270's telegrams and their ticks, and the result words, are the CX70's.
 *
 * It never transmits: no window here has a TXON, CODON, ramp or band-switch event, no telegram
 * sets the transmit path, and the power amplifier's pin isn't configured.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/afc.h>
#include <hal/dsp.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/rf.h>
#include <hal/sgold.h>
#include <hal/tpu.h>
#include <platform/cpu.h>
#include <platform/sgold_sim.h>

#define SET HAL_TPU_SET
#define CLR HAL_TPU_CLEAR
#define TA  HAL_TPU_ADVANCE
#define DEC HAL_TPU_DEC
#define RF  HAL_TPU_RF

/* ---- the PMB6270 (24-bit telegrams, the register in bits 3:0) ---- */

#define CHANNEL2_ON  (3u << 15)
#define RF_OFF       0x0048B2u /* CHANNEL2 with the power off: the stock's end of every window */
#define GAIN_RECEIVE 0x0009E4u /* the stock's highest; its scan starts at 0008D4 and adapts */

/* The stock's start: the crystal's set-up, then a channel with the power off. */
static const uint32_t RF_INIT[] = {
        0x000406, 0x000208, 0x040ECA, 0x00211C, 0x84010E, 0x77801E, 0x13B130, RF_OFF, 0x0008C4, RF_OFF};
#define N_INIT (sizeof(RF_INIT) / sizeof(RF_INIT[0]))

/* hal_tpu_slot_disable()'s telegram; not used here. */
uint32_t hal_rf_end(void) {
	return RF_OFF & 0xFF;
}

/* ---- the HD155155 (HW_DET_RF_TYPE 0: the owner's CX70), the register in bits 2:0 ---- */

#define HD_END  0x000004u /* one byte: ends every window */
#define HD_AUX  0x000602u /* before every gain */
#define HD_GAIN(step) (2u | (uint32_t)(step) << 3) /* two bytes; full front end, 2 dB a step */
#define HD_STEP 25u /* the stock's scan */
#define HD_STEP_MAX 45u
#define HD_LEVEL 207 /* the level the S68's stock keeps with its HD155165BP (hal_rf_level_ref()) */

static const struct {
	uint32_t value;
	uint8_t bytes;
} HD_INIT[] = {{0x000001, 3}, {0x007345, 3}, {0x00500D, 3}, {0x0186, 2}, {0x004C4E, 3},
        {0x011256, 3}, {0x001E, 2}, {0x07, 1}};
#define N_HD_INIT (sizeof(HD_INIT) / sizeof(HD_INIT[0]))

static bool hitachi;

struct channel {
	uint8_t band; /* enum hal_rf_band */
	uint16_t arfcn;
	uint32_t hz;
};

/* E-GSM 900, DCS 1800 and PCS 1900: the bands of the CX70's stock scan. */
#define N_CHANNELS (174u + 374u + 299u)

static struct channel channel_at(unsigned int i) {
	struct channel c;
	if (i < 174u) {
		c.band = HAL_RF_GSM900;
		c.arfcn = (uint16_t)(i < 125u ? i : 975u + i - 125u);
		c.hz = i < 125u ? 935000000u + 200000u * i : 925200000u + 200000u * (i - 125u);
	} else if (i < 174u + 374u) {
		c.band = HAL_RF_DCS1800;
		c.arfcn = (uint16_t)(512u + i - 174u);
		c.hz = 1805200000u + 200000u * (i - 174u);
	} else {
		c.band = HAL_RF_PCS1900;
		c.arfcn = (uint16_t)(512u + i - 548u);
		c.hz = 1930200000u + 200000u * (i - 548u);
	}
	return c;
}

/* The synthesiser runs at 4 times the low bands' frequency and twice the high ones', in units of
 * 26 MHz / 2^23, rounded down (847 channels of the stock's scan). */
static void tune(struct channel c, uint32_t *ch1, uint32_t *ch2) {
	uint32_t code = c.band == HAL_RF_GSM900 ? 0u : c.band == HAL_RF_DCS1800 ? 2u : 3u;
	uint64_t n = (((uint64_t)c.hz * (code ? 2u : 4u)) << 23) / 26000000u;
	*ch1 = (uint32_t)(n & 0xFFFFFu) << 4;
	*ch2 = 2u | (uint32_t)(n >> 20 & 7u) << 4 | (uint32_t)(n >> 23 & 0xFFu) << 7 | CHANNEL2_ON | code << 19;
}

/* The EL71's receive telegram (hal/src/rf/rf.c, doc/hw/gsm-l1-rf.md facts 5 and 6): the stock's on
 * all 847 channels. */
static uint32_t hd_channel(struct channel c) {
	uint32_t low = c.band == HAL_RF_GSM900, code = low ? 1u : c.band == HAL_RF_DCS1800 ? 2u : 3u;
	bool offset = low ? c.arfcn >= 975 : c.band == HAL_RF_DCS1800 && c.arfcn >= 662;
	return 1u | code << 3 | c.hz / (low ? 100000u : 200000u) << 5 | 1u << 19 | (offset ? 1u << 21 : 0u);
}

/* ---- the windows; three slots a receive (channel in two telegrams, gain), one that ends it ---- */

#define MONITORS 4u
#define S_CH1(m) (3u * (m))
#define S_CH2(m) (3u * (m) + 1u)
#define S_GAIN(m) (3u * (m) + 2u)
#define S_OFF    12u
#define TOUT0    HAL_TPU_TOUT(0)

#define MONITOR(m, at)                                                                    \
	{SET, 1, (at), RF(S_CH1(m))}, {SET, 1, (at) + 0x16, RF(S_CH2(m))},                    \
	        {SET, 1, (at) + 0xD4, DEC(HAL_TPU_RXON)}, {SET, 1, (at) + 0x122, RF(S_GAIN(m))}, \
	        {SET, 1, (at) + 0x1F0, DEC(HAL_TPU_MONON)},                                   \
	        {CLR, 1, (at) + 0x400, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {                  \
		CLR, 1, (at) + 0x402, DEC(HAL_TPU_RXOFF)                                          \
	}
#define FRAME {SET, 0, 0x0001, DEC(HAL_TPU_FRAME)}
#define CLOSE {SET, 31, 0x7FF8, TOUT0}

static const struct hal_tpu_event W_SCAN[] = {FRAME, MONITOR(0, 0x0A3A), MONITOR(1, 0x102A),
        MONITOR(2, 0x161A), MONITOR(3, 0x1C0A), CLOSE};

static const struct hal_tpu_event W_FCCH[] = {FRAME,
        {CLR, 6, 0x0008, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 6, 0x000A, DEC(HAL_TPU_RXOFF)},
        {SET, 1, 0x0066, RF(S_CH1(0))}, {SET, 1, 0x007C, RF(S_CH2(0))},
        {SET, 1, 0x013A, DEC(HAL_TPU_RXON)}, {SET, 1, 0x0188, RF(S_GAIN(0))},
        {SET, 1, 0x0256, DEC(HAL_TPU_FCON)},
        {CLR, 4, 0x1120, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 4, 0x1122, DEC(HAL_TPU_RXOFF)},
        {CLR, 8, 0x2E6C, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 8, 0x2E6E, DEC(HAL_TPU_RXOFF)},
        CLOSE};

static const struct hal_tpu_event W_SCH[] = {FRAME, {TA, 10, 0, 0},
        {CLR, 6, 0x000A, DEC(HAL_TPU_RX_CLEAR)},
        {CLR, 1, 0x000C, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 1, 0x000E, DEC(HAL_TPU_RXOFF)},
        {SET, 6, 0x0014, DEC(HAL_TPU_SCON)}, {SET, 1, 0x0066, RF(S_CH1(0))},
        {SET, 1, 0x007C, RF(S_CH2(0))}, {SET, 1, 0x013A, DEC(HAL_TPU_RXON)},
        {SET, 1, 0x0188, RF(S_GAIN(0))}, {SET, 1, 0x0256, DEC(HAL_TPU_SCON)},
        {CLR, 6, 0x0516, DEC(HAL_TPU_RX_CLEAR)},
        {CLR, 1, 0x075C, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 1, 0x075E, DEC(HAL_TPU_RXOFF)},
        {TA, 10, 0, 0}, CLOSE};

/* The HD155155's: S_CH2 is its HD_AUX. */
#define HD_MONITOR(m, at)                                                                 \
	{SET, 1, (at) + 0x3C, RF(S_CH1(m))}, {SET, 1, (at) + 0x8A, RF(S_CH2(m))},             \
	        {SET, 1, (at) + 0xC0, RF(S_GAIN(m))}, {SET, 1, (at) + 0xD4, DEC(HAL_TPU_RXON)}, \
	        {SET, 1, (at) + 0x1F0, DEC(HAL_TPU_MONON)},                                   \
	        {CLR, 1, (at) + 0x400, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {                  \
		CLR, 1, (at) + 0x402, DEC(HAL_TPU_RXOFF)                                          \
	}

static const struct hal_tpu_event W_HD_SCAN[] = {FRAME, HD_MONITOR(0, 0x0A3A),
        HD_MONITOR(1, 0x102A), HD_MONITOR(2, 0x161A), HD_MONITOR(3, 0x1C0A), CLOSE};

static const struct hal_tpu_event W_HD_FCCH[] = {FRAME,
        {CLR, 6, 0x0008, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 6, 0x000A, DEC(HAL_TPU_RXOFF)},
        {SET, 1, 0x00A2, RF(S_CH1(0))}, {SET, 1, 0x00F0, RF(S_CH2(0))},
        {SET, 1, 0x0126, RF(S_GAIN(0))}, {SET, 1, 0x013A, DEC(HAL_TPU_RXON)},
        {SET, 1, 0x0256, DEC(HAL_TPU_FCON)},
        {CLR, 4, 0x1120, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 4, 0x1122, DEC(HAL_TPU_RXOFF)},
        {CLR, 8, 0x2E6C, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 8, 0x2E6E, DEC(HAL_TPU_RXOFF)},
        CLOSE};

static const struct hal_tpu_event W_HD_SCH[] = {FRAME, {TA, 10, 0, 0},
        {CLR, 6, 0x000A, DEC(HAL_TPU_RX_CLEAR)},
        {CLR, 1, 0x000C, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 1, 0x000E, DEC(HAL_TPU_RXOFF)},
        {SET, 6, 0x0014, DEC(HAL_TPU_SCON)}, {SET, 1, 0x00A2, RF(S_CH1(0))},
        {SET, 1, 0x00F0, RF(S_CH2(0))}, {SET, 1, 0x0126, RF(S_GAIN(0))},
        {SET, 1, 0x013A, DEC(HAL_TPU_RXON)}, {SET, 1, 0x0256, DEC(HAL_TPU_SCON)},
        {CLR, 6, 0x0516, DEC(HAL_TPU_RX_CLEAR)},
        {CLR, 1, 0x075C, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 1, 0x075E, DEC(HAL_TPU_RXOFF)},
        {TA, 10, 0, 0}, CLOSE};

/* A normal burst on timeslot 0, the stock's idle receive. */
static const struct hal_tpu_event W_NB[] = {FRAME, {SET, 1, 0x0066, RF(S_CH1(0))},
        {SET, 1, 0x007C, RF(S_CH2(0))}, {SET, 1, 0x013A, DEC(HAL_TPU_RXON)},
        {SET, 1, 0x0188, RF(S_GAIN(0))}, {SET, 1, 0x0256, DEC(HAL_TPU_EQON)},
        {CLR, 1, 0x075A, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 1, 0x075C, DEC(HAL_TPU_RXOFF)},
        CLOSE};

static const struct hal_tpu_event W_HD_NB[] = {FRAME, {SET, 1, 0x00A2, RF(S_CH1(0))},
        {SET, 1, 0x00F0, RF(S_CH2(0))}, {SET, 1, 0x0126, RF(S_GAIN(0))},
        {SET, 1, 0x013A, DEC(HAL_TPU_RXON)}, {SET, 1, 0x0256, DEC(HAL_TPU_EQON)},
        {CLR, 1, 0x075A, DEC(HAL_TPU_RX_CLEAR) | RF(S_OFF)}, {CLR, 1, 0x075C, DEC(HAL_TPU_RXOFF)},
        CLOSE};

static const struct hal_tpu_event W_IDLE[] = {FRAME, CLOSE};
static const struct hal_tpu_event W_POWER_UP[] = {{TA, 31, 0, 0}};
#define N_W_INIT (N_INIT + 4u)
static struct hal_tpu_event w_init[N_W_INIT];
static size_t n_w_init;

#define TGER_POWER_UP   0x8000C000u
#define TGER_RF_INIT    0x8000C00Au
#define TGER_QUIET      0x80004000u
#define TGER_WINDOW     0x8000C003u /* the scan, the FCCH's first frame, the SCH */
#define TGER_FCCH_PREP  0x8000C041u
#define TGER_FCCH_HOLD  0x8000C001u
#define SCH_BOUNDARY    0x0E8Bu
#define FCCH_ADVANCE    72
#define AFTER_SCH       0x3F8Eu /* the frame after the SCH's reading: TS 0 at 0x256 from then on */

/* ---- the DSP: the EL71's commands, the results where the CX70's stock reads them ---- */

#define PIPE0         0x05u
#define CMD_FC_INIT   1u
#define CMD_MODU_INIT 2u
#define CMD_IQ_SWAP_1 3u
#define CMD_IQ_SWAP_2 4u
#define CMD_CCH_RX    7u
#define CMD_BB_OFF    13u
#define CMD_IDLE      14u
#define R_FCCH        0x59u /* status, start, quality, rms, frequency */
#define R_SCH         0x68u /* metric, status, data low, data high */
#define R_MON_INDEX   0xA7u
#define R_MON_VALUES  0xA8u
#define R_BLOCK       0xC2u /* low nibble 0 = new, 2 = bad CRC, 3 = taken by the ARM; then 23 bytes */
#define MON_FIRST     4u
#define FLAGS_FCCH    0x18u
#define FLAG_SCH      0x08u
#define FCCH_SENTINEL 0xA500u
#define SCH_SENTINEL  0x5A00u

enum phase { POWER_UP, INIT, QUIET, INIT_2, IDLE, SCAN, FC_QUIET, FC_INIT, FC_PREP, FC_COMMAND,
	FC_WAIT, SCH_RX, SCH_READ, CAMP, DONE, FAIL };

#define MULTIFRAMES 16u /* of BCCH; the system information repeats after 8 */
#define BLOCK       23u
#define TRIES       5u
#define FCCH_FRAMES 60u /* an FCCH comes every 10 or 11 frames */

static struct {
	volatile enum phase phase;
	volatile uint32_t frames;
	volatile bool request;
	unsigned int bank, count, tries, waited, at;
	bool repeat;
	uint16_t asked[MONITORS];
	struct channel target;
	uint32_t gain; /* the target's gain telegram */
	uint16_t fcch[5], sch[4];
	/* The cell being read: fn is the frame under way. */
	uint32_t fn, sch_fn;
	unsigned int bsic, asked_blocks, good, bad;
	bool camped;
	uint8_t block[MULTIFRAMES][BLOCK];
} l1;
static int16_t level[N_CHANNELS]; /* INT16_MIN: not measured */

static int command(uint16_t id, const uint16_t *params, size_t n) {
	hal_dsp_shared_set(PIPE0, id);
	if (n)
		hal_dsp_shared_write(PIPE0 + 1, params, n);
	uint64_t start = hal_time_us();
	hal_dsp_flags_set(1u);
	hal_dsp_signal(1u);
	while (hal_dsp_flags() & 1u)
		if (hal_time_us() - start > 20000u) {
			hal_dsp_flags_clear(1u);
			return -ETIMEDOUT;
		}
	return hal_dsp_shared_get(PIPE0) == (uint16_t)-id ? 0 : -EIO;
}

static int gsm_setup(void) {
	/* The stock's MODU_INIT without the phone's own I/Q offsets: they matter to a transmitter. */
	uint16_t modu[] = {0, 0, 0xFA, 0xFA, 0, 0x15, 0, 0, 0};
	/* Sent by the stock in this place; what they set isn't known (doc/hw/gsm-l1-sgold.md, fact 3). */
	static const uint16_t c12[] = {0, 0x333, 1, 0x18, 0}, c12_hd[] = {0, 0x599, 1, 0x10, 0}, c33[] = {0xE680, 0xA, 1},
	                      c32[] = {0xA, 0xE680, 1, 0x18};
	const uint16_t on = 1;
	int ret = command(CMD_MODU_INIT, modu, 9);
	if (ret == 0)
		ret = command(12, hitachi ? c12_hd : c12, 5);
	/* The stock sends these two only with the PMB6270. */
	if (ret == 0 && !hitachi)
		ret = command(33, c33, 3);
	if (ret == 0 && !hitachi)
		ret = command(CMD_IDLE, NULL, 0);
	if (ret == 0 && !hitachi)
		ret = command(32, c32, 4);
	if (ret == 0)
		ret = command(CMD_IDLE, NULL, 0);
	if (ret == 0)
		ret = command(CMD_IQ_SWAP_1, &on, 1);
	if (ret == 0)
		ret = command(CMD_IQ_SWAP_2, &on, 1);
	modu[6] = 1;
	if (ret == 0)
		ret = command(CMD_MODU_INIT, modu, 9);
	if (ret == 0)
		ret = command(CMD_IDLE, NULL, 0);
	hal_dsp_shared_set(R_MON_INDEX, 0);
	hal_dsp_shared_fill(R_MON_VALUES, UINT16_MAX, 8);
	return ret;
}

/* ---- the frame interrupt ---- */

#define PUBLISH(w, tger) hal_tpu_publish(l1.bank, (w), sizeof(w) / sizeof((w)[0]), (tger))
#define PUBLISH_RX(w, hd, tger)     \
	do {                            \
		if (hitachi)                \
			PUBLISH(hd, tger);      \
		else                        \
			PUBLISH(w, tger);       \
	} while (0)

static void slots_init(void) {
	if (hitachi) {
		for (unsigned int i = 0; i < N_HD_INIT; i++)
			hal_tpu_slot(l1.bank, i, HD_INIT[i].value, HD_INIT[i].bytes);
		return;
	}
	for (unsigned int i = 0; i < N_INIT; i++)
		hal_tpu_slot(l1.bank, i, RF_INIT[i], 3);
}

static void slots_receive(unsigned int m, struct channel c, uint32_t gain) {
	uint32_t ch1, ch2;
	if (hitachi) {
		hal_tpu_slot(l1.bank, S_CH1(m), hd_channel(c), 3);
		hal_tpu_slot(l1.bank, S_CH2(m), HD_AUX, 3);
		hal_tpu_slot(l1.bank, S_GAIN(m), gain, 2);
		hal_tpu_slot(l1.bank, S_OFF, HD_END, 1);
		return;
	}
	tune(c, &ch1, &ch2);
	hal_tpu_slot(l1.bank, S_CH1(m), ch1, 3);
	hal_tpu_slot(l1.bank, S_CH2(m), ch2, 3);
	hal_tpu_slot(l1.bank, S_GAIN(m), gain, 3);
	hal_tpu_slot(l1.bank, S_OFF, RF_OFF, 3);
}

/* Four channels in two frames; the results are read in the third. */
static bool scan_frame(void) {
	if (!l1.repeat) {
		for (unsigned int m = 0; m < MONITORS; m++) {
			uint16_t raw = hal_dsp_shared_get(R_MON_VALUES + MON_FIRST + m);
			if (l1.asked[m] < N_CHANNELS && raw != UINT16_MAX)
				level[l1.asked[m]] = raw == 0xFF80u ? 0 : (int16_t)raw >= 0 ? (int16_t)(raw >> 2) : (int16_t)raw;
			hal_dsp_shared_set(R_MON_VALUES + MON_FIRST + m, UINT16_MAX);
			l1.asked[m] = (uint16_t)(l1.at < N_CHANNELS ? l1.at++ : UINT16_MAX);
		}
		if (l1.asked[0] == UINT16_MAX)
			return false;
	}
	l1.repeat = !l1.repeat;
	for (unsigned int m = 0; m < MONITORS; m++)
		slots_receive(m, channel_at(l1.asked[m] < N_CHANNELS ? l1.asked[m] : 0), hitachi ? HD_GAIN(HD_STEP) : GAIN_RECEIVE);
	PUBLISH_RX(W_SCAN, W_HD_SCAN, TGER_WINDOW);
	hal_dsp_shared_set(R_MON_INDEX, MON_FIRST);
	return true;
}

static void search_again(void) {
	l1.phase = ++l1.tries < TRIES ? FC_PREP : FAIL;
	l1.count = 1;
	PUBLISH_RX(W_FCCH, W_HD_FCCH, TGER_FCCH_PREP);
}

/* 3GPP TS 45.002 3.3.2.2.1; the word order is gsm-l1-dsp.md fact 13's. */
static void sch_decode(void) {
	uint32_t d = l1.sch[2] | (uint32_t)l1.sch[3] << 16;
	uint32_t t3 = ((d >> 24 & 1u) | (d >> 15 & 6u)) * 10u + 1u, t2 = d >> 18 & 0x1Fu;
	uint32_t t1 = (d >> 23 & 1u) | (d >> 7 & 0x1FEu) | (d << 9 & 0x600u);
	l1.bsic = d >> 2 & 0x3Fu;
	l1.sch_fn = 51u * 26u * t1 + 51u * ((t3 + 26u - t2) % 26u) + t3;
}

static void search_frame(void) {
	slots_receive(0, l1.target, l1.gain);
	switch (l1.phase) {
		case FC_PREP:
			PUBLISH_RX(W_FCCH, W_HD_FCCH, TGER_FCCH_PREP);
			if (++l1.count >= 2) {
				hal_dsp_shared_set(R_FCCH, FCCH_SENTINEL);
				l1.request = true;
				l1.phase = FC_COMMAND;
			}
			return;
		case FC_COMMAND:
			PUBLISH_RX(W_FCCH, W_HD_FCCH, l1.request ? TGER_FCCH_HOLD : TGER_WINDOW);
			if (!l1.request) {
				l1.phase = FC_WAIT;
				l1.waited = 0;
			}
			return;
		case FC_WAIT:
			l1.waited++;
			if ((hal_dsp_flags() & FLAGS_FCCH) != 0 || hal_dsp_shared_get(R_FCCH) == FCCH_SENTINEL) {
				if (l1.waited < FCCH_FRAMES)
					PUBLISH_RX(W_FCCH, W_HD_FCCH, TGER_FCCH_HOLD);
				else
					search_again();
				return;
			}
			hal_dsp_shared_read(R_FCCH, l1.fcch, 5);
			if (l1.fcch[0] != 2) {
				search_again();
				return;
			}
			/* The next frame starts where the burst did: the SCH is one frame later. */
			int32_t tick = (int32_t)(l1.fcch[1] % 1250u) * 8 - FCCH_ADVANCE;
			hal_tpu_frame_ticks((uint32_t)(tick < 1 ? tick + (int32_t)HAL_TPU_FRAME_TICKS : tick));
			for (unsigned int i = 0; i < 4; i++)
				hal_dsp_shared_set(R_SCH + i, (uint16_t)(SCH_SENTINEL + i));
			PUBLISH_RX(W_SCH, W_HD_SCH, TGER_WINDOW);
			l1.phase = SCH_RX;
			return;
		case SCH_RX:
			if ((hal_dsp_flags() & FLAG_SCH) == 0) {
				hal_tpu_frame_ticks(SCH_BOUNDARY);
				l1.phase = SCH_READ;
			}
			PUBLISH(W_IDLE, TGER_WINDOW);
			return;
		default:
			hal_dsp_shared_read(R_SCH, l1.sch, 4);
			if (l1.sch[1] != 0) {
				search_again();
				return;
			}
			PUBLISH(W_IDLE, TGER_WINDOW);
			hal_tpu_frame_ticks(AFTER_SCH);
			sch_decode();
			l1.asked_blocks = l1.good = l1.bad = 0;
			l1.camped = false;
			l1.phase = CAMP;
	}
}

/* A command from the frame interrupt: sent, not waited for. */
static bool post(uint16_t id, const uint16_t *params, size_t n) {
	if (hal_dsp_flags() & 1u)
		return false;
	hal_dsp_shared_set(PIPE0, id);
	if (n)
		hal_dsp_shared_write(PIPE0 + 1, params, n);
	hal_dsp_flags_set(1u);
	hal_dsp_signal(1u);
	return true;
}

/* The BCCH: frames 2 to 5 of each 51. What is published now runs in the next frame. */
static void camp_frame(void) {
	/* The SCH's frame and the long one after it are over at the first interrupt. */
	l1.fn = l1.camped ? l1.fn + 1u : l1.sch_fn + 2u;
	if (!l1.camped)
		(void)post(CMD_BB_OFF, NULL, 0);
	l1.camped = true;
	unsigned int t3 = l1.fn % 51u, next = (l1.fn + 1u) % 51u;

	if (t3 == 6u && l1.asked_blocks) {
		uint16_t status = hal_dsp_shared_get(R_BLOCK), w[12];
		if ((status & 0xFu) == 0) {
			hal_dsp_shared_read(R_BLOCK + 1, w, 12);
			for (unsigned int i = 0; i < BLOCK; i++)
				l1.block[l1.good][i] = (uint8_t)(w[i / 2] >> (8u * (i & 1u)));
			l1.good++;
		} else {
			l1.bad++;
		}
		hal_dsp_shared_set(R_BLOCK, (uint16_t)((status & 0xFFF0u) | 3u));
		if (l1.asked_blocks >= MULTIFRAMES) {
			PUBLISH(W_IDLE, TGER_WINDOW);
			l1.phase = DONE;
			return;
		}
	}
	if (next == 2u) {
		/* The training sequence is the base station's colour code. */
		const uint16_t rx[] = {0xFFFF, (uint16_t)(l1.bsic & 7u), 2, 7, 0, 1, 1};
		if (post(CMD_CCH_RX, rx, 7))
			l1.asked_blocks++;
	}
	if (next >= 2u && next <= 5u) {
		slots_receive(0, l1.target, l1.gain);
		PUBLISH_RX(W_NB, W_HD_NB, TGER_WINDOW);
	} else {
		PUBLISH(W_IDLE, TGER_WINDOW);
	}
}

static void on_frame(int irq, void *arg) {
	(void)irq;
	(void)arg;
	l1.frames++;
	l1.bank ^= 1u;
	switch (l1.phase) {
		case POWER_UP:
		case INIT:
		case INIT_2:
			slots_init();
			hal_tpu_publish(l1.bank, w_init, n_w_init, TGER_RF_INIT);
			l1.phase = l1.phase == INIT_2 ? IDLE : QUIET;
			l1.count = 0;
			return;
		case QUIET:
			PUBLISH(W_IDLE, TGER_POWER_UP);
			if (++l1.count >= 2)
				l1.phase = INIT_2;
			return;
		case SCAN:
			if (!scan_frame()) {
				PUBLISH(W_IDLE, TGER_WINDOW);
				l1.phase = IDLE;
			}
			return;
		case FC_QUIET:
			slots_init();
			hal_tpu_publish(l1.bank, w_init, n_w_init, TGER_QUIET);
			if (++l1.count >= 2)
				l1.phase = FC_INIT;
			return;
		case FC_INIT:
			slots_init();
			hal_tpu_publish(l1.bank, w_init, n_w_init, TGER_RF_INIT);
			l1.phase = FC_PREP;
			l1.count = 0;
			return;
		case FC_PREP:
		case FC_COMMAND:
		case FC_WAIT:
		case SCH_RX:
		case SCH_READ:
			search_frame();
			return;
		case CAMP:
			camp_frame();
			return;
		default:
			PUBLISH(W_IDLE, TGER_WINDOW);
	}
}

/* ---- the thread ---- */

static bool wait_phase(enum phase until, uint32_t ms) {
	static const uint16_t fc[] = {0, 0x73, 0x23};
	uint64_t start = hal_time_us();

	while (l1.phase != until && l1.phase != FAIL) {
		if (l1.request) {
			(void)command(CMD_FC_INIT, fc, 3);
			l1.request = false;
		}
		if (hal_time_us() - start > ms * 1000ull)
			return false;
		hal_msleep(1);
	}
	return l1.phase == until;
}

#define AFC_START 0x3AA2u /* the owner's phone: its stock's first value */

static int radio_on(void) {
	/* The front end's and the transceiver's strobe pins as the stock sets them; not TXONPA (43). */
	static const uint8_t pins[] = {45, 46, 51, 56};
	for (unsigned int i = 0; i < sizeof(pins); i++)
		hal_gpio_config(pins[i], HAL_GPIO_OUT_ALT(0));
	int ret = hal_sgold_pmic_rf(true, hitachi);
	if (ret < 0)
		return ret;
	hal_gpio_config(50, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT | HAL_GPIO_HIGH);
	hal_msleep(20);
	hal_afc_init();
	hal_afc_set(AFC_START, true);

	unsigned int k = 0;
	w_init[k++] = (struct hal_tpu_event)FRAME;
	w_init[k++] = (struct hal_tpu_event){CLR, 3, 0x0004, DEC(HAL_TPU_RX_CLEAR)};
	/* The antenna switch to receive: its transmit pins low. */
	w_init[k++] = (struct hal_tpu_event){CLR, 3, 0x0190, HAL_TPU_TOUT(2) | HAL_TPU_TOUT(3)};
	for (unsigned int i = 0; i < (hitachi ? N_HD_INIT : N_INIT); i++) {
		/* The HD155155's last telegram waits three places longer. */
		unsigned int at = hitachi && i == N_HD_INIT - 1 ? i + 2u : i;
		w_init[k++] = (struct hal_tpu_event){SET, 3, (uint16_t)(0x07D0 + 0x64 * at), RF(i)};
	}
	w_init[k++] = (struct hal_tpu_event)CLOSE;
	n_w_init = k;
	hal_tpu_init(HAL_TPU_FRAME_TICKS);
	if (!hitachi)
		hal_tpu_strobe_low(); /* the HD155155's is high, as the EL71's */
	PUBLISH(W_POWER_UP, TGER_POWER_UP);
	ret = hal_tpu_irq_attach(on_frame, NULL, 8);
	if (ret < 0)
		return ret;
	hal_tpu_irq_enable(true);
	hal_tpu_start();
	return 0;
}

static void radio_off(void) {
	hal_tpu_irq_enable(false);
	hal_tpu_stop();
	(void)command(CMD_BB_OFF, NULL, 0);
	(void)command(CMD_IDLE, NULL, 0);
	hal_gpio_config(50, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT);
	(void)hal_sgold_pmic_rf(false, hitachi);
}

static const char *const BANDS[] = {"GSM900", "DCS1800", "PCS1900"};

/* The operators of Ukraine, the owner's; others by their number alone. */
static const char *operator_name(unsigned int mcc, unsigned int mnc) {
	if (mcc == 1u)
		return "test";
	if (mcc != 255u)
		return "?";
	return mnc == 1u ? "Vodafone UA" : mnc == 3u ? "Kyivstar" : mnc == 6u ? "lifecell" : "?";
}

/* System information, 3GPP TS 44.018 9.1.31 to 9.1.43: byte 2 is the type. */
static void log_broadcast(void) {
	uint32_t seen = 0;
	printf("cell: BCCH: %u blocks good, %u bad\n", l1.good, l1.bad);
	for (unsigned int k = 0; k < l1.good; k++) {
		const uint8_t *b = l1.block[k];
		char hex[2 * BLOCK + 1];
		if (b[1] != 6u || (seen >> (b[2] & 31u) & 1u))
			continue;
		seen |= 1u << (b[2] & 31u);
		for (unsigned int i = 0; i < BLOCK; i++)
			snprintf(hex + 2 * i, 3, "%02x", b[i]);
		printf("cell: SI %02x: %s\n", b[2], hex);
		if (b[2] != 0x1Bu)
			continue;
		unsigned int mcc = (b[5] & 15u) * 100u + (b[5] >> 4) * 10u + (b[6] & 15u);
		unsigned int mnc = (b[7] & 15u) * 10u + (b[7] >> 4), third = b[6] >> 4;
		if (third < 10u)
			mnc = mnc * 10u + third;
		printf("cell: network %03u %02u %s, area %u, cell %u\n", mcc, mnc, operator_name(mcc, mnc),
		        b[8] << 8 | b[9], b[3] << 8 | b[4]);
	}
}

static void sync_to(unsigned int i) {
	l1.target = channel_at(i);
	l1.gain = GAIN_RECEIVE;
	if (hitachi) {
		/* 8 units of the level a gain step; the FCCH isn't found in a signal far below HD_LEVEL. */
		int step = (int)HD_STEP - (level[i] - HD_LEVEL) / 8;
		l1.gain = HD_GAIN(step < 0 ? 0 : step > (int)HD_STEP_MAX ? (int)HD_STEP_MAX : step);
	}
	/* The crystal may be off by more than the DSP's search takes in (about 5 Hz a step on the
	 * EL71's curve): around the start value, then on from where a cell was found. */
	static const int16_t AROUND[] = {0, 700, -700, 1400, -1400, 2100, -2100};
	static uint16_t afc = AFC_START;
	static bool known;
	uint16_t used = afc;
	bool found = false;
	for (unsigned int k = 0; !found && k < (known ? 1u : sizeof(AROUND) / sizeof(AROUND[0])); k++) {
		used = (uint16_t)(afc + AROUND[k]);
		hal_afc_set(used, true);
		(void)command(CMD_BB_OFF, NULL, 0);
		l1.count = l1.tries = 0;
		memset(l1.fcch, 0, sizeof(l1.fcch));
		memset(l1.sch, 0, sizeof(l1.sch));
		l1.phase = FC_QUIET;
		found = wait_phase(DONE, 9000);
		if (!found && l1.fcch[0] == 2)
			printf("cell: %s %u: FCCH at afc %04x: quality %u offset %d, SCH %04x %04x\n",
			        BANDS[l1.target.band], l1.target.arfcn, used, l1.fcch[2], (int16_t)l1.fcch[4],
			        l1.sch[0], l1.sch[1]);
	}
	if (found) {
		afc = used;
		known = true;
	}
	if (!found) {
		printf("cell: %s %u: no sync, gain %lx, FCCH %04x %04x %04x %04x %d, SCH %04x %04x\n",
		        BANDS[l1.target.band], l1.target.arfcn, (unsigned long)l1.gain, l1.fcch[0], l1.fcch[1],
		        l1.fcch[2], l1.fcch[3], (int16_t)l1.fcch[4], l1.sch[0], l1.sch[1]);
		return;
	}
	printf("cell: %s %u: BSIC %lu, frame %lu, FCCH quality %u offset %d, try %u, afc %04x, gain %lx\n",
	        BANDS[l1.target.band], l1.target.arfcn, (unsigned long)l1.bsic, (unsigned long)l1.sch_fn, l1.fcch[2],
	        (int16_t)l1.fcch[4], l1.tries + 1u, used, (unsigned long)l1.gain);
	log_broadcast();
}

#define STRONGEST 12u

/* The hardware's variant (HW_DET_RF_TYPE, BAND_SEL, EXT_STEPUP), read as the stock does. */
static void log_straps(void) {
	unsigned int v = 0;
	for (unsigned int i = 0; i < 3; i++) {
		hal_gpio_config(71 + i, HAL_GPIO_MANUAL);
		hal_msleep(1);
		v |= (hal_gpio_get_config(71 + i) >> 9 & 1u) << i;
	}
	hitachi = !(v & 1u);
	printf("cell: rf type %u, band %u, step-up %u\n", v & 1u, v >> 1 & 1u, v >> 2);
}

/* Every channel's level, 32 to a line, in hexadecimal. */
static void log_levels(void) {
	char line[32 * 2 + 1];
	for (unsigned int i = 0; i < N_CHANNELS; i += 32) {
		unsigned int n = N_CHANNELS - i < 32 ? N_CHANNELS - i : 32;
		for (unsigned int k = 0; k < n; k++)
			snprintf(line + 2 * k, 3, "%02x", (unsigned int)level[i + k] & 0xFFu);
		printf("cell: map %03u %s\n", i, line);
		hal_msleep(10);
	}
}

static void *look(void *arg) {
	(void)arg;
	hal_msleep(4000); /* the start's own work first */
	cpu_request(CPU_CLIENT_L1, CPU_LEVEL_104M);
	log_straps();
	int ret = gsm_setup();
	if (ret == 0)
		ret = radio_on();
	if (ret < 0) {
		printf("cell: radio start failed %d\n", ret);
		goto out;
	}
	for (unsigned int i = 0; i < N_CHANNELS; i++)
		level[i] = INT16_MIN;
	if (!wait_phase(IDLE, 1000)) {
		printf("cell: no frame interrupt (%lu)\n", (unsigned long)l1.frames);
		goto stop;
	}
	uint64_t start = hal_time_us();
	memset(l1.asked, 0xFF, sizeof(l1.asked));
	l1.phase = SCAN;
	bool scanned = wait_phase(IDLE, 10000);
	unsigned int measured = 0;
	for (unsigned int i = 0; i < N_CHANNELS; i++)
		measured += level[i] != INT16_MIN;
	printf("cell: scan %s, %u of %u channels in %lu ms\n", scanned ? "done" : "stopped", measured,
	        N_CHANNELS, (unsigned long)((hal_time_us() - start) / 1000u));
	int low = INT16_MAX, high = INT16_MIN;
	long sum = 0;
	for (unsigned int i = 0; i < N_CHANNELS; i++)
		if (level[i] != INT16_MIN) {
			low = level[i] < low ? level[i] : low;
			high = level[i] > high ? level[i] : high;
			sum += level[i];
		}
	printf("cell: levels %d to %d, mean %ld\n", low, high, measured ? sum / (long)measured : 0);
	log_levels();
	for (unsigned int k = 0; k < STRONGEST; k++) {
		unsigned int best = 0;
		for (unsigned int i = 1; i < N_CHANNELS; i++)
			if (level[i] > level[best])
				best = i;
		if (level[best] == INT16_MIN)
			break;
		struct channel c = channel_at(best);
		printf("cell: strongest %u: %s %u, level %d\n", k + 1, BANDS[c.band], c.arfcn, level[best]);
		sync_to(best);
		level[best] = INT16_MIN;
	}
stop:
	radio_off();
out:
	cpu_request(CPU_CLIENT_L1, CPU_LEVEL_6M5);
	printf("cell: end\n");
	fflush(stdout);
	return NULL;
}

void sgold_cell_start(void) {
	pthread_attr_t attr;
	struct sched_param prio = {.sched_priority = 80}; /* below the UI */
	pthread_t thread;

	if (!fw89_board_is(FW89_PHONE_CX70))
		return;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 4096);
	pthread_attr_setschedparam(&attr, &prio);
	if (pthread_create(&thread, &attr, look, NULL) == 0)
		pthread_detach(thread);
	pthread_attr_destroy(&attr);
}
