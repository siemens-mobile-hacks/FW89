/* SPDX-License-Identifier: MIT */
/*
 * S8.2 GSM sync test (doc/hw/gsm-l1.md, doc/spikes/S8.2-gsm-l1.md). FW89's own layer-1 code
 * written from the facts in doc/hw/gsm-l1*.md: it boots the DSP with the stock stream from the
 * stock region, programs the TPU and the HD155153NP, scans all four bands with the DSP's power
 * monitor, searches the FCCH on the strongest channel, aligns the TPU frame to it and decodes the
 * SCH. Prints the BSIC and the frame number. Runs on os/bare as a HAL-test suite, on both phones
 * (test/emu/gsm-sync/run.py).
 *
 * The sequence follows the stock EL71v45 trace (doc/hw/gsm-l1.md, "Sequence") and the bsp's
 * unit/dsp/hle/gsm-l1/gsm-l1.c (MIT), which reproduces the same trace. Channel telegrams are
 * computed (doc/hw/gsm-l1-rf.md fact 6); no stock table, calibration or EEPROM value is used:
 * the receiver runs at the stock start-up gain and the AFC at its start-up value.
 */
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/gpio.h>
#include <hal/i2c.h>
#include <hal/os.h>
#include <hal/wdt.h>
#include <peripheral/pmic/D1094XX.h>
#include <pmb887x.h>

#include "../../../platform/dsp/stream.h"
#include "../../hal/tap.h"

/* ---- TPU (doc/hw/gsm-l1.md facts 1-10) ---- */

#define FRAME_TICKS    10000u
#define TIMER_RAM      512u  /* first timer-RAM word */
#define BANK1_EVENTS   0xFFu /* bank 1's first event, relative to TIMER_RAM */
#define RF_RAM         64u   /* first RF-control-RAM word */
#define RF_SLOT_WORDS  4u
#define BANK_RF_SLOTS  20u
#define RF_TRIGGER_0   8u /* trigger 8 sends RF slot 0 */
#define EVENT_WORDS    3u
#define BITS_PER_FRAME 1250u
#define TICKS_PER_BIT  8u

enum ev_op {
	REPL = 0x0000,
	SET = 0x4000,
	CLR = 0x8000,
	TA = 0xC000
};
enum ev_dec {
	D_EQON = 1,
	D_MONON = 2,
	D_SCON = 3,
	D_FCON = 4,
	D_RX_CLEAR = 5,
	D_RXON = 6,
	D_RXOFF = 7,
	D_GP0 = 10,
	D_FRAME = 15,
};

#define DEC(d)  ((uint32_t)(d) << 6)
#define RF(s)   ((uint32_t)(s) + RF_TRIGGER_0) /* bank 0 slot; bank 1 adds BANK_RF_SLOTS */
#define ADC     BIT(11)
#define TOUT(n) BIT(12 + (n))

struct ev {
	uint16_t op;
	uint8_t group;
	uint16_t tick;
	uint32_t trig;
};

/* RF work-table slots (gsm-l1-rf.md fact 9). */
enum {
	SLOT_MON_CHANNEL = 0, /* 0-3: the four monitors' R1 */
	SLOT_FC_GAIN = 2,     /* FCCH/SCH R2 */
	SLOT_FC_CHANNEL = 3,  /* FCCH/SCH R1 */
	SLOT_MON_GAIN = 4,    /* 4-7: the four monitors' R2 */
	SLOT_RX_END = 13,     /* R4 = 0 at the end of every receive window */
	INIT_SLOTS = 7,       /* RF init: slots 0-6 */
};

/* Windows from the stock EL71v45 trace (gsm-l1.md facts 11-16), TGER values with them. */
static const struct ev W_POWER_UP[] = {{TA, 31, 0, 0}};

static const struct ev W_RF_INIT[] = {
        {SET, 0, 0x0001, DEC(D_FRAME)},
        {CLR, 3, 0x0004, DEC(D_RX_CLEAR)},
        {CLR, 3, 0x0190, TOUT(2) | TOUT(3)},
        {SET, 3, 0x07D0, RF(0)},
        {SET, 3, 0x0834, RF(1)},
        {SET, 3, 0x0898, RF(2)},
        {SET, 3, 0x08FC, RF(3)},
        {SET, 3, 0x0960, RF(4)},
        {SET, 3, 0x09C4, RF(5)},
        {SET, 3, 0x0A28, RF(6)},
        {SET, 31, 0x7FF8, TOUT(0)},
};

#define MONITOR(n, base)                                                                   \
	{SET, 1, (base), RF(SLOT_MON_CHANNEL + (n))},                                          \
	        {SET, 1, (base) + 0xAE, RF(SLOT_MON_GAIN + (n))},                              \
	        {SET, 1, (base) + 0x182, DEC(D_RXON)}, {SET, 1, (base) + 0x21A, DEC(D_MONON)}, \
	        {CLR, 1, (base) + 0x42A, DEC(D_RX_CLEAR) | RF(SLOT_RX_END)}, {                 \
		CLR, 1, (base) + 0x42C, DEC(D_RXOFF)                                               \
	}

static const struct ev W_SEARCH[] = {
        {SET, 0, 0x0001, DEC(D_FRAME)},
        MONITOR(0, 0x0A10),
        MONITOR(1, 0x1000),
        MONITOR(2, 0x15F0),
        {SET, 15, 0x1A40, TOUT(12)},
        {SET, 15, 0x1AFE, ADC},
        {CLR, 15, 0x1B08, TOUT(12)},
        {SET, 15, 0x1BC6, DEC(D_GP0)},
        MONITOR(3, 0x1BE0),
        {SET, 31, 0x7FF8, TOUT(0)},
};

static const struct ev W_FCCH[] = {
        {SET, 0, 0x0001, DEC(D_FRAME)},
        {CLR, 6, 0x0008, DEC(D_RX_CLEAR) | RF(SLOT_RX_END)},
        {CLR, 6, 0x000A, DEC(D_RXOFF)},
        {SET, 1, 0x003C, RF(SLOT_FC_CHANNEL)},
        {SET, 1, 0x00EA, RF(SLOT_FC_GAIN)},
        {SET, 1, 0x01BE, DEC(D_RXON)},
        {SET, 1, 0x0256, DEC(D_FCON)},
        {CLR, 4, 0x1120, DEC(D_RX_CLEAR) | RF(SLOT_RX_END)},
        {CLR, 4, 0x1122, DEC(D_RXOFF)},
        {CLR, 8, 0x2E6C, DEC(D_RX_CLEAR) | RF(SLOT_RX_END)},
        {CLR, 8, 0x2E6E, DEC(D_RXOFF)},
        {SET, 31, 0x7FF8, TOUT(0)},
};

static const struct ev W_SCH[] = {
        {SET, 0, 0x0001, DEC(D_FRAME)},
        {TA, 10, 0, 0},
        {CLR, 6, 0x000A, DEC(D_RX_CLEAR)},
        {CLR, 1, 0x000C, DEC(D_RX_CLEAR) | RF(SLOT_RX_END)},
        {CLR, 1, 0x000E, DEC(D_RXOFF)},
        {SET, 6, 0x0014, DEC(D_SCON)},
        {SET, 1, 0x003C, RF(SLOT_FC_CHANNEL)},
        {SET, 1, 0x00EA, RF(SLOT_FC_GAIN)},
        {SET, 1, 0x01BE, DEC(D_RXON)},
        {SET, 1, 0x0256, DEC(D_SCON)},
        {CLR, 6, 0x051A, DEC(D_RX_CLEAR) | RF(SLOT_RX_END)},
        {CLR, 1, 0x075C, DEC(D_RX_CLEAR) | RF(SLOT_RX_END)},
        {CLR, 1, 0x075E, DEC(D_RXOFF)},
        {TA, 10, 0, 0},
        {SET, 31, 0x7FF8, TOUT(0)},
};

static const struct ev W_IDLE[] = {
        {SET, 0, 0x0001, DEC(D_FRAME)},
        {SET, 31, 0x7FF8, TOUT(0)},
};

#define TGER_POWER_UP   0x8000C000u
#define TGER_RF_INIT    0x8000C00Au
#define TGER_RF_INIT_2  0x8000400Au
#define TGER_QUIET      0x80004000u
#define TGER_SEARCH     0x8000C003u
#define TGER_FCCH_PREP  0x8000C041u
#define TGER_FCCH_START 0x8000C003u
#define TGER_FCCH_HOLD  0x8000C001u
#define TGER_SCH        0x8000C003u
#define SCH_BOUNDARY    0x0E8Bu /* the stock's CORRECTION 0x0E8A after the SCH window */
#define FCCH_ADVANCE    72u     /* ticks before the burst start (bsp gsm-l1.c) */

/* ---- HD155153NP (doc/hw/gsm-l1-rf.md) ---- */

#define R1_CHANNEL    1u
#define R2_GAIN       2u
#define R1_RECEIVE    BIT(16)
#define R1_TX_OFFSET  BIT(18)
#define INITIAL_GAIN  0x4Fu /* stock start-up gain state: range 1, step 15 */
#define GAIN_RANGE(g) (((g) >> 6) & 3u)
#define GAIN_STEP(g)  ((g) & 0x3Fu)
#define RF_STR0_PIN   56u /* bsp lib/data/pmb8876.cfg: RF_STR0, ALT0 = TPU RFSTR0 */

enum band {
	B900,
	B1800,
	B1900,
	B850,
	BANDS
};
static const char *const BAND_NAME[BANDS] = {"GSM900", "DCS1800", "PCS1900", "GSM850"};

struct channel {
	uint8_t band;
	uint16_t arfcn;
};

/* ---- DSP (doc/hw/gsm-l1-dsp.md) ---- */

#define PIPE0          0x05u
#define PIPE_TIMEOUT   20000u
#define STAGING        0x300u
#define CMD_FC_INIT    1u
#define CMD_MODU_INIT  2u
#define CMD_IQ_SWAP_1  3u
#define CMD_IQ_SWAP_2  4u
#define CMD_BB_OFF     13u
#define CMD_IDLE       14u
#define CMD_READ_DSP   33u
#define CMD_RF_ADAPT   67u
#define W_FCCH_RESULT  89u  /* status, start, quality, rms, frequency */
#define W_SCH_POSITION 103u /* equalizer position */
#define W_SCH_RESULT   112u /* metric, status, data low, data high */
#define W_MON_INDEX    191u
#define W_MON_VALUES   192u
#define MON_FIRST      4u
#define W_AFC_STATE    0x57Au
#define FLAGS_FCCH     (BIT(3) | BIT(4))
#define FLAG_SCH       BIT(3)
#define FCCH_SENTINEL  0xA500u
#define SCH_SENTINEL   0x5A00u
#define AFC_START      0x4800u /* stock AFCVAL before the AFC loop runs */

/* ---- sequencer state, shared with the frame interrupt ---- */

enum phase {
	P_POWER_UP,
	P_RF_INIT,
	P_QUIET,
	P_RF_INIT_2,
	P_IDLE,
	P_SCAN,
	P_FC_QUIET,
	P_FC_INIT,
	P_FC_PREP,
	P_FC_WAIT_CMD,
	P_FC_WAIT,
	P_SCH_RX,
	P_SCH_READ,
	P_DONE,
	P_FAIL,
};

#define SCAN_CHANNELS 971u
#define MONITORS      4u
#define FCCH_TRIES    12u
#define FCCH_FRAMES   60u /* frames one FC_INIT may take before it counts as lost */

static struct {
	volatile enum phase phase;
	volatile uint32_t frames;
	unsigned int bank;
	unsigned int count;
	/* scan */
	unsigned int scan_at;
	unsigned int scan_repeat;
	uint16_t req[MONITORS];
	int16_t level[SCAN_CHANNELS];
	uint8_t measured[SCAN_CHANNELS];
	/* FCCH and SCH */
	struct channel target;
	volatile bool fc_request;
	unsigned int fc_frames;
	unsigned int fc_tries;
	uint16_t fcch[5];
	uint16_t fc_tick;
	uint16_t sch[4];
	int16_t sch_position;
	unsigned int sch_tries;
	/* latency: TPU counter at the handler's start and after the last TGER write */
	uint16_t lat_entry_max;
	uint16_t lat_tger_max;
	uint32_t lat_sum;
	uint32_t lat_n;
} l1;

static struct channel channel_at(unsigned int i) {
	if (i < 125)
		return (struct channel){B900, (uint16_t)i};
	if ((i -= 125) < 49)
		return (struct channel){B900, (uint16_t)(975 + i)};
	if ((i -= 49) < 374)
		return (struct channel){B1800, (uint16_t)(512 + i)};
	if ((i -= 374) < 299)
		return (struct channel){B1900, (uint16_t)(512 + i)};
	return (struct channel){B850, (uint16_t)(128 + i - 299)};
}

/*
 * R1 for receiving a channel (gsm-l1-rf.md fact 6): band code, the downlink frequency in 100 kHz
 * steps (GSM850/900) or 200 kHz steps (DCS/PCS), RECEIVE, and TX_OFFSET in the stock's ranges.
 */
static uint32_t r1_receive(struct channel c) {
	uint32_t div, band, txo = 0;

	switch (c.band) {
		case B900:
			band = 1;
			div = c.arfcn >= 975 ? 9350u - 2u * (1024u - c.arfcn) : 9350u + 2u * c.arfcn;
			txo = c.arfcn >= 975;
			break;
		case B1800:
			band = 2;
			div = 9026u + (c.arfcn - 512u);
			txo = c.arfcn >= 662;
			break;
		case B1900:
			band = 3;
			div = 9651u + (c.arfcn - 512u);
			break;
		default:
			band = 0;
			div = 8692u + 2u * (c.arfcn - 128u);
			txo = c.arfcn >= 205 && c.arfcn <= 213;
			break;
	}
	return band | div << 2 | R1_RECEIVE | (txo ? R1_TX_OFFSET : 0);
}

/* R2: FRONT_END from the gain range (range 0 = 3, 1 = 2, 2 = 0) and the PGA step. */
static uint32_t r2_gain(uint16_t gain) {
	static const uint8_t FRONT_END[3] = {3, 2, 0};

	return (uint32_t)FRONT_END[GAIN_RANGE(gain) % 3] << 6 | GAIN_STEP(gain);
}

/* A telegram of bytes (1-3) bytes, MSB first: register value << 3 | address. */
static void slot_write(
        unsigned int bank, unsigned int slot, uint32_t addr, uint32_t value, unsigned int bytes) {
	uint32_t t = value << 3 | addr;
	unsigned int w = RF_RAM + (bank * BANK_RF_SLOTS + slot) * RF_SLOT_WORDS;

	TPU_RAM(w) = 0x0300u | (bytes - 1u) << 4; /* MSB first, strobe 0 */
	for (unsigned int i = 0; i < 3; i++)
		TPU_RAM(w + 1 + i) = i < bytes ? (t >> (8 * (bytes - 1 - i))) & 0xFFu : 0;
}

/* RF init telegrams (gsm-l1-rf.md fact 8) less R6 slots 5-7, which are per phone. */
static void slots_init(unsigned int bank) {
	static const uint32_t R6[] = {0x026060, 0x001151, 0x00F252, 0x0E0004};

	slot_write(bank, 0, R1_CHANNEL, 0, 3);
	slot_write(bank, 1, 5, 0x000008, 3);
	for (unsigned int i = 0; i < 4; i++)
		slot_write(bank, 2 + i, 6, R6[i], 3);
	slot_write(bank, 6, 7, 0, 1);
	slot_write(bank, SLOT_RX_END, 4, 0, 1);
}

static void slots_monitor(unsigned int bank, const uint16_t *req) {
	for (unsigned int m = 0; m < MONITORS; m++) {
		if (req[m] == UINT16_MAX)
			slot_write(bank, SLOT_MON_CHANNEL + m, 4, 0, 1);
		else
			slot_write(bank, SLOT_MON_CHANNEL + m, R1_CHANNEL, r1_receive(channel_at(req[m])), 3);
		slot_write(bank, SLOT_MON_GAIN + m, R2_GAIN, r2_gain(INITIAL_GAIN), 2);
	}
	slot_write(bank, SLOT_RX_END, 4, 0, 1);
}

static void slots_receive(unsigned int bank, struct channel c) {
	slot_write(bank, SLOT_FC_CHANNEL, R1_CHANNEL, r1_receive(c), 3);
	slot_write(bank, SLOT_FC_GAIN, R2_GAIN, r2_gain(INITIAL_GAIN), 2);
	slot_write(bank, SLOT_RX_END, 4, 0, 1);
}

static void publish(unsigned int bank, const struct ev *ev, unsigned int n, uint32_t tger) {
	unsigned int first = bank ? BANK1_EVENTS : 0;

	for (unsigned int i = 0; i < n; i++) {
		uint32_t trig = ev[i].trig;
		uint32_t rf = trig & 0x3Fu;
		unsigned int w = TIMER_RAM + first + i * EVENT_WORDS;

		if (bank && rf >= RF_TRIGGER_0 && rf < RF_TRIGGER_0 + BANK_RF_SLOTS)
			trig += BANK_RF_SLOTS;
		TPU_RAM(w) = ev[i].op | (uint32_t)ev[i].group << 9 | ((trig >> 16) & 0x1FFu);
		TPU_RAM(w + 1) = ev[i].tick | ((trig >> 25) & 1u) << 15;
		TPU_RAM(w + 2) = trig & 0xFFFFu;
	}
	TPU_EAPT = first + n * EVENT_WORDS;
	TPU_EAPB = first;
	TPU_TGER = tger;
}

#define PUBLISH(bank, w, tger) publish((bank), (w), sizeof(w) / sizeof((w)[0]), (tger))

static int16_t monitor_decode(uint16_t raw) {
	if (raw == 0xFF80u)
		return 0;
	return (int16_t)raw >= 0 ? (int16_t)(raw >> 2) : (int16_t)raw;
}

/* One scan request: four channels, published in two frames; results read in the third. */
static bool scan_frame(unsigned int bank) {
	if (l1.scan_repeat == 1) {
		l1.scan_repeat = 2;
	} else {
		if (l1.scan_repeat == 2) {
			for (unsigned int m = 0; m < MONITORS; m++) {
				uint16_t raw = hal_dsp_shared_get(W_MON_VALUES + MON_FIRST + m);

				if (raw == UINT16_MAX || l1.req[m] == UINT16_MAX)
					continue;
				l1.level[l1.req[m]] = monitor_decode(raw);
				l1.measured[l1.req[m]]++;
				hal_dsp_shared_set(W_MON_VALUES + MON_FIRST + m, UINT16_MAX);
			}
		}
		if (l1.scan_at >= SCAN_CHANNELS)
			return false;
		for (unsigned int m = 0; m < MONITORS; m++) {
			unsigned int i = l1.scan_at + m;

			l1.req[m] = i < SCAN_CHANNELS ? (uint16_t)i : UINT16_MAX;
		}
		l1.scan_at += MONITORS;
		l1.scan_repeat = 1;
	}
	slots_monitor(bank, l1.req);
	PUBLISH(bank, W_SEARCH, TGER_SEARCH);
	hal_dsp_shared_set(W_MON_INDEX, MON_FIRST);
	return true;
}

static void fcch_reset(void) {
	for (unsigned int i = 0; i < 5; i++)
		hal_dsp_shared_set(W_FCCH_RESULT + i, (uint16_t)(FCCH_SENTINEL + i));
}

/* Next frame's tick at which the frame after the FCCH burst should start (bsp gsm-l1.c). */
static uint16_t fcch_tick(uint16_t start) {
	int32_t t = (int32_t)(start % BITS_PER_FRAME) * TICKS_PER_BIT - FCCH_ADVANCE;

	return (uint16_t)(t < 0 ? t + (int32_t)FRAME_TICKS : t);
}

static void fcch_frame(unsigned int bank) {
	switch (l1.phase) {
		case P_FC_QUIET:
			slots_init(bank);
			PUBLISH(bank, W_RF_INIT, TGER_QUIET);
			if (++l1.count >= 2)
				l1.phase = P_FC_INIT;
			return;
		case P_FC_INIT:
			slots_init(bank);
			PUBLISH(bank, W_RF_INIT, TGER_RF_INIT);
			l1.phase = P_FC_PREP;
			l1.count = 0;
			return;
		case P_FC_PREP:
			slots_receive(bank, l1.target);
			PUBLISH(bank, W_FCCH, TGER_FCCH_PREP);
			if (++l1.count >= 2) {
				fcch_reset();
				l1.fc_request = true;
				l1.phase = P_FC_WAIT_CMD;
			}
			return;
		case P_FC_WAIT_CMD:
			slots_receive(bank, l1.target);
			if (l1.fc_request) {
				PUBLISH(bank, W_FCCH, TGER_FCCH_HOLD);
				return;
			}
			PUBLISH(bank, W_FCCH, TGER_FCCH_START);
			l1.phase = P_FC_WAIT;
			l1.fc_frames = 0;
			return;
		case P_FC_WAIT:
			slots_receive(bank, l1.target);
			l1.fc_frames++;
			if ((hal_dsp_flags() & FLAGS_FCCH) == 0 &&
			        hal_dsp_shared_get(W_FCCH_RESULT) != FCCH_SENTINEL) {
				hal_dsp_shared_read(W_FCCH_RESULT, l1.fcch, 5);
				if (l1.fcch[0] == 2) {
					l1.fc_tick = fcch_tick(l1.fcch[1]);
					TPU_CORRECTION = (uint32_t)(l1.fc_tick - 1u);
					for (unsigned int i = 0; i < 4; i++)
						hal_dsp_shared_set(W_SCH_RESULT + i, (uint16_t)(SCH_SENTINEL + i));
					PUBLISH(bank, W_SCH, TGER_SCH);
					l1.phase = P_SCH_RX;
					return;
				}
			} else if (l1.fc_frames < FCCH_FRAMES) {
				PUBLISH(bank, W_FCCH, TGER_FCCH_HOLD);
				return;
			}
			l1.phase = ++l1.fc_tries < FCCH_TRIES ? P_FC_PREP : P_FAIL;
			l1.count = 1;
			PUBLISH(bank, W_FCCH, TGER_FCCH_PREP);
			return;
		default:
			return;
	}
}

static void sch_frame(unsigned int bank) {
	if (l1.phase == P_SCH_RX) {
		if ((hal_dsp_flags() & FLAG_SCH) == 0) {
			TPU_CORRECTION = SCH_BOUNDARY - 1u;
			l1.phase = P_SCH_READ;
		}
		PUBLISH(bank, W_IDLE, TGER_SEARCH);
		return;
	}
	hal_dsp_shared_read(W_SCH_RESULT, l1.sch, 4);
	l1.sch_position = (int16_t)hal_dsp_shared_get(W_SCH_POSITION);
	l1.sch_tries++;
	if (l1.sch[1] == 0) {
		l1.phase = P_DONE;
		PUBLISH(bank, W_IDLE, TGER_SEARCH);
		return;
	}
	/* Not decoded: search the FCCH again, as the bsp's refinement does. */
	l1.phase = l1.sch_tries < FCCH_TRIES ? P_FC_PREP : P_FAIL;
	l1.count = 1;
	slots_receive(bank, l1.target);
	PUBLISH(bank, W_FCCH, TGER_FCCH_PREP);
}

static void on_frame(int irq, void *arg) {
	uint16_t entry = (uint16_t)TPU_COUNTER;
	unsigned int bank;

	(void)irq;
	(void)arg;
	TPU_SRC(0) = TPU_SRC(0) | MOD_SRC_CLRR;
	l1.frames++;
	bank = l1.bank ^= 1u;
	switch (l1.phase) {
		case P_POWER_UP:
			l1.phase = P_RF_INIT;
			/* fall through */
		case P_RF_INIT:
			slots_init(bank);
			PUBLISH(bank, W_RF_INIT, TGER_RF_INIT);
			l1.phase = P_QUIET;
			l1.count = 0;
			break;
		case P_QUIET:
			PUBLISH(bank, W_IDLE, TGER_POWER_UP);
			if (++l1.count >= 2)
				l1.phase = P_RF_INIT_2;
			break;
		case P_RF_INIT_2:
			slots_init(bank);
			PUBLISH(bank, W_RF_INIT, TGER_RF_INIT_2);
			l1.phase = P_IDLE;
			break;
		case P_SCAN:
			if (!scan_frame(bank)) {
				PUBLISH(bank, W_IDLE, TGER_SEARCH);
				l1.phase = P_IDLE;
			}
			break;
		case P_FC_QUIET:
		case P_FC_INIT:
		case P_FC_PREP:
		case P_FC_WAIT_CMD:
		case P_FC_WAIT:
			fcch_frame(bank);
			break;
		case P_SCH_RX:
		case P_SCH_READ:
			sch_frame(bank);
			break;
		default:
			PUBLISH(bank, W_IDLE, TGER_SEARCH);
			break;
	}

	uint16_t done = (uint16_t)TPU_COUNTER;

	if (entry < 5000u) {
		if (entry > l1.lat_entry_max)
			l1.lat_entry_max = entry;
		if (done > l1.lat_tger_max)
			l1.lat_tger_max = done;
		l1.lat_sum += done;
		l1.lat_n++;
	}
}

/* ---- DSP commands on pipe 0 ---- */

static int command(uint16_t id, const uint16_t *params, size_t n) {
	uint64_t start;

	hal_dsp_shared_set(PIPE0, id);
	if (n)
		hal_dsp_shared_write(PIPE0 + 1, params, n);
	start = hal_time_us();
	hal_dsp_flags_set(1u);
	hal_dsp_signal(1u);
	while (hal_dsp_flags() & 1u) {
		if (hal_time_us() - start > PIPE_TIMEOUT) {
			hal_dsp_flags_clear(1u);
			return -ETIMEDOUT;
		}
	}
	return hal_dsp_shared_get(PIPE0) == (uint16_t)-id ? 0 : -EIO;
}

static int send_record(const struct dsp_record *r, void *arg) {
	(void)arg;
	return hal_dsp_boot_write((enum hal_dsp_boot)r->type, r->address,
	        (const uint16_t *)(const void *)r->data, r->count);
}

static bool dsp_boot(void) {
	struct dsp_stream s;
	uint16_t mask = 0;
	const uint16_t ready[] = {HAL_DSP_SHARED_DSP, STAGING, 1};

	if (!tap_ok(dsp_stream_find(
	                    (const uint8_t *)FW89_FLASH_STOCK_START, FW89_FLASH_STOCK_SIZE, &s) == 0 &&
	                    dsp_stream_check(&s, HAL_DSP_BOOT_MAX_WORDS) == 0,
	            "stock DSP stream in the stock region"))
		return false;
	tap_diag("stream: mask %04x, %lu bytes, branch %04x", s.mask, (unsigned long)s.size, s.branch);
	if (!tap_eq_u32("mask ROM answers", 0, (uint32_t)hal_dsp_start(&mask)) ||
	        !tap_eq_u32("mask ROM is the stream's", s.mask, mask))
		return false;
	if (!tap_ok(dsp_stream_walk(&s, send_record, NULL) == 0 && hal_dsp_boot_branch(s.branch) == 0,
	            "stream loaded, BRANCH taken"))
		return false;
	uint64_t start = hal_time_us();
	int ret;
	do
		ret = command(CMD_READ_DSP, ready, 3);
	while (ret != 0 && hal_time_us() - start < 50000u);
	return tap_eq_u32("stream answers READ_DSP", 0, (uint32_t)ret);
}

/* The stock's GSM set-up after BRANCH (gsm-l1-dsp.md fact 3), without the speech decoder
 * profiles (DEC_INIT) and with the per-phone values (I/Q offsets, UNK8) at zero. */
static bool dsp_gsm_init(void) {
	static const uint16_t RF_ADAPT[] = {0, 0x0599, 1, 0x0010, 0};
	uint16_t modu[] = {0, 0, 220, 220, 0, 21, 0, 0, 0};
	const uint16_t on = 1;
	int ret = 0;

	ret |= command(CMD_MODU_INIT, modu, 9);
	ret |= command(CMD_RF_ADAPT, RF_ADAPT, 5);
	hal_dsp_shared_set(W_AFC_STATE, 0xC000);
	ret |= command(CMD_IDLE, NULL, 0);
	ret |= command(CMD_IQ_SWAP_1, &on, 1);
	ret |= command(CMD_IQ_SWAP_2, &on, 1);
	modu[6] = 1;
	ret |= command(CMD_MODU_INIT, modu, 9);
	ret |= command(CMD_IDLE, NULL, 0);
	hal_dsp_shared_set(W_MON_INDEX, 0);
	hal_dsp_shared_fill(W_MON_VALUES, UINT16_MAX, 8);
	return tap_eq_u32("MODU_INIT, RF_ADAPT, IDLE, IQ_SWAP_1/2, MODU_INIT, IDLE acknowledged", 0,
	        (uint32_t)ret);
}

/* ---- board: RF pins, rails, AFC, TPU (gsm-l1-rf.md facts 1-4, gsm-l1.md fact 1) ---- */

static bool rf_board_init(void) {
	hal_gpio_config(FW89_GPIO_RF_FE_CTR_GSM, HAL_GPIO_OUT_ALT(0));
	hal_gpio_config(FW89_GPIO_RF_FE_CTR_DCS, HAL_GPIO_OUT_ALT(0));
	hal_gpio_config(FW89_GPIO_RF_BAND_SW, HAL_GPIO_OUT_ALT(0));
	hal_gpio_config(RF_STR0_PIN, HAL_GPIO_OUT_ALT(0));
	hal_gpio_config(FW89_GPIO_PM_RF2_EN, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT | HAL_GPIO_HIGH);

	/* As the stock does at 1.268 s (gsm-l1-rf.md fact 3), VRF3's level kept. */
	uint8_t volt = 0;
	int ret = hal_i2c_init();
	if (ret == 0)
		ret = hal_i2c_read_reg(D1094XX_I2C_ADDR, D1094XX_RF_VOLTAGE, &volt, 1);
	volt &= (uint8_t)~(D1094XX_RF_VOLTAGE_VRF1_LEVEL | D1094XX_RF_VOLTAGE_VRF2_LEVEL);
	if (ret == 0)
		ret = hal_i2c_write_reg(D1094XX_I2C_ADDR, D1094XX_RF_VOLTAGE,
		        volt | D1094XX_RF_VOLTAGE_VRF1_LEVEL_2850MV | D1094XX_RF_VOLTAGE_VRF2_LEVEL_2850MV);
	if (ret == 0)
		ret = hal_i2c_write_reg(D1094XX_I2C_ADDR, D1094XX_RF_ENABLE,
		        D1094XX_RF_ENABLE_VRF1_EN | D1094XX_RF_ENABLE_VRF2_EN);
	tap_eq_u32("PMIC VRF1/VRF2 at 2.85 V", 0, (uint32_t)ret);
	hal_udelay(1000);

	AFC_CLC = 0x100;
	AFC_AFCVAL = AFC_START;
	TPU_CLC = 0x100;
	TPU_RFCON1 = TPU_RFCON1_STBSEL_ACTIVE_HIGH;
	TPU_RFCON2 = 0;
	for (unsigned int i = 0; i < TPU_RAM_SIZE / 4; i++)
		TPU_RAM(i) = 0;
	TPU_GSMCLK1 = 1;
	TPU_GSMCLK2 = 4;
	TPU_GSMCLK3 = TPU_GSMCLK3_INIT;
	TPU_OVERFLOW = FRAME_TICKS - 1u;
	TPU_OFFSET = 0;
	TPU_INT(0) = 0;
	TPU_SRC(0) = MOD_SRC_CLRR | MOD_SRC_SRE;
	l1.phase = P_POWER_UP;
	l1.bank = 0;
	PUBLISH(0, W_POWER_UP, TGER_POWER_UP);
	hal_irq_attach(VIC_TPU_INT0_IRQ, on_frame, NULL);
	hal_irq_set_prio(VIC_TPU_INT0_IRQ, 8);
	hal_irq_enable(VIC_TPU_INT0_IRQ);
	TPU_PARAM = TPU_PARAM_TINI | TPU_PARAM_FDIS;
	AFC_AFCVAL = AFC_START | AFC_AFCVAL_ENAFC;
	return true;
}

static void rf_board_stop(void) {
	TPU_PARAM = 0;
	hal_irq_disable(VIC_TPU_INT0_IRQ);
	TPU_SRC(0) = MOD_SRC_CLRR;
	(void)command(CMD_BB_OFF, NULL, 0);
	(void)command(CMD_IDLE, NULL, 0);
}

static bool wait_phase(enum phase until, uint32_t timeout_ms) {
	uint64_t start = hal_time_us();

	while (l1.phase != until && l1.phase != P_FAIL) {
		if (l1.fc_request) {
			static const uint16_t FC[] = {0, 0x73, 0x23};

			(void)command(CMD_FC_INIT, FC, 3);
			l1.fc_request = false;
		}
		hal_pmic_wdt_poll();
		if (hal_time_us() - start > timeout_ms * 1000ull)
			return false;
	}
	return l1.phase == until;
}

/* ---- SCH data (gsm-l1-dsp.md fact 13; 3GPP TS 45.002 3.3.2.2.1) ---- */

struct sch_info {
	uint8_t bsic;
	uint16_t t1;
	uint8_t t2, t3;
	uint32_t fn;
};

static struct sch_info sch_decode(uint32_t d) {
	struct sch_info s;
	uint32_t t3p = ((d >> 24) & 1u) | ((d >> 15) & 6u);

	s.bsic = (uint8_t)((d >> 2) & 0x3Fu);
	s.t1 = (uint16_t)(((d >> 23) & 1u) | ((d >> 7) & 0x1FEu) | ((d << 9) & 0x600u));
	s.t2 = (uint8_t)((d >> 18) & 0x1Fu);
	s.t3 = (uint8_t)(t3p * 10u + 1u);
	s.fn = 51u * 26u * s.t1 + 51u * ((s.t3 + 26u - s.t2) % 26u) + s.t3;
	return s;
}

/* ---- the test ---- */

static unsigned int strongest(unsigned int skip_a, unsigned int skip_b) {
	unsigned int best = UINT32_MAX;

	for (unsigned int i = 0; i < SCAN_CHANNELS; i++) {
		if (i == skip_a || i == skip_b || !l1.measured[i])
			continue;
		if (best == UINT32_MAX || l1.level[i] > l1.level[best])
			best = i;
	}
	return best;
}

HALTEST_SUITE(gsm_sync) {
	memset(&l1, 0, sizeof(l1));
	if (!dsp_boot() || !dsp_gsm_init())
		return;
	rf_board_init();

	uint64_t t0 = hal_time_us();
	uint32_t f0 = l1.frames;
	tap_ok(wait_phase(P_IDLE, 1000), "TPU frame interrupt runs, RF init telegrams sent");
	while (l1.frames - f0 < 100 && hal_time_us() - t0 < 2000000u)
		hal_pmic_wdt_poll();
	uint32_t us = (uint32_t)(hal_time_us() - t0);
	tap_in_range("frame period (us, over 100 frames)", us / 100u, 4500, 4730);

	/* Power scan: every channel of the four bands, four monitors per request. */
	t0 = hal_time_us();
	l1.phase = P_SCAN;
	bool scanned = wait_phase(P_IDLE, 10000);
	unsigned int measured = 0;
	for (unsigned int i = 0; i < SCAN_CHANNELS; i++)
		measured += l1.measured[i] != 0;
	tap_ok(scanned && measured == SCAN_CHANNELS, "power scan: %u of %u channels measured in %lu ms",
	        measured, SCAN_CHANNELS, (unsigned long)((hal_time_us() - t0) / 1000u));
	unsigned int b0 = strongest(UINT32_MAX, UINT32_MAX);
	unsigned int b1 = strongest(b0, UINT32_MAX);
	unsigned int b2 = strongest(b0, b1);
	if (b0 == UINT32_MAX)
		return;
	unsigned int best[3] = {b0, b1, b2};
	for (unsigned int k = 0; k < 3 && best[k] != UINT32_MAX; k++)
		tap_diag("strongest %u: %s ARFCN %u, monitor %d (dB x4 at gain %02x)", k + 1,
		        BAND_NAME[channel_at(best[k]).band], channel_at(best[k]).arfcn, l1.level[best[k]],
		        INITIAL_GAIN);
	l1.target = channel_at(b0);
	tap_ok(l1.target.band == B1800 && l1.target.arfcn == 512,
	        "strongest channel is the emulator's cell, DCS1800 ARFCN 512");

	/* FCCH, frame alignment, SCH. */
	t0 = hal_time_us();
	(void)command(CMD_BB_OFF, NULL, 0);
	l1.count = 0;
	l1.phase = P_FC_QUIET;
	bool synced = wait_phase(P_DONE, 20000);
	tap_diag("FCCH: status %u start %u quality %u rms %d frequency %d -> CORRECTION %u, tries %u",
	        l1.fcch[0], l1.fcch[1], l1.fcch[2], (int16_t)l1.fcch[3], (int16_t)l1.fcch[4],
	        l1.fc_tick - 1u, l1.fc_tries + 1u);
	tap_ok(l1.fcch[0] == 2, "FCCH found on %s ARFCN %u", BAND_NAME[l1.target.band],
	        l1.target.arfcn);
	uint32_t data = l1.sch[2] | (uint32_t)l1.sch[3] << 16;
	struct sch_info s = sch_decode(data);
	tap_diag("SCH: metric %u status %u data %08lx position %d, %u attempt(s), %lu ms", l1.sch[0],
	        l1.sch[1], (unsigned long)data, l1.sch_position, l1.sch_tries,
	        (unsigned long)((hal_time_us() - t0) / 1000u));
	if (tap_ok(synced, "SCH decoded")) {
		tap_diag("BSIC %u (NCC %u, BCC %u), frame number %lu (T1 %u, T2 %u, T3 %u)", s.bsic,
		        s.bsic >> 3, s.bsic & 7u, (unsigned long)s.fn, s.t1, s.t2, s.t3);
		tap_ok(s.t3 % 10u == 1u && s.t3 <= 41u && s.t2 < 26u && s.fn < 2715648u,
		        "frame number fields valid: T3 an SCH frame, T2 < 26, FN < 2715648");
		tap_eq_u32("BSIC is the emulator cell's", 0, s.bsic);
	}
	tap_diag("frame interrupt latency: entry max %u ticks, last TGER write max %u, mean %lu "
	         "(1 tick = 0.4615 us)",
	        l1.lat_entry_max, l1.lat_tger_max,
	        (unsigned long)(l1.lat_n ? l1.lat_sum / l1.lat_n : 0));
	rf_board_stop();
}
