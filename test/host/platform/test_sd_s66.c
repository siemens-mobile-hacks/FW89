/* SPDX-License-Identifier: MIT */
/*
 * platform/sd on the S66 host (hal/src/mmci/s1d13716_mmc.c) on a fake S1D13716 card controller
 * with an RS-MMC behind it. The fake answers in register terms from doc/hw/sgold-s66-card.md
 * (start codes, status, response and FIFO registers). The checks cover the stock's order of
 * the controller init and of a command's registers, the clock fields, bounded waits without a
 * card or a controller, the polled card detect, and reads and writes through the FIFO. The board
 * is made MMC-only like the S66, so identification is the stock's MMC sequence.
 *
 * The owner's S66 showed 6106 reading 00 after CMD0 and after a CMD8 the card didn't answer, so
 * the fake also runs as that hardware: 6106 stays 00 after commands and a missing response shows
 * only as a missing 6008 response event, or not at all when 6008 never reports.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <hal/mmci.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/sd.h>

#include "../lib/check.h"
#include "s1d13716_mmc.h"

#define BLOCKS   131072u /* 64 MiB */
#define LOG_MAX  65536u
#define BUSY_POLLS 3u

/* hal/os.h: one thread; virtual time moves with every look at the clock and every sleep. */
static uint64_t now_us;

uint64_t hal_time_us(void) {
	return now_us += 50;
}

void hal_msleep(uint32_t ms) {
	now_us += (uint64_t)ms * 1000u;
}

void hal_udelay(uint32_t us) {
	now_us += us;
}

void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}

void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
}

void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
}

void hal_sem_init(hal_sem_t *s, unsigned int value) {
	(void)s;
	(void)value;
}

void hal_sem_wait(hal_sem_t *s) {
	(void)s;
}

bool hal_sem_timedwait(hal_sem_t *s, uint32_t timeout_ms) {
	(void)s;
	now_us += (uint64_t)timeout_ms * 1000u;
	return false;
}

void hal_sem_post(hal_sem_t *s) {
	(void)s;
}

void *hal_dma_alloc(size_t size) {
	return aligned_alloc(
	        HAL_DCACHE_LINE, (size + HAL_DCACHE_LINE - 1) & ~(size_t)(HAL_DCACHE_LINE - 1));
}

bool hal_dma_reachable(const void *addr, size_t len) {
	(void)addr;
	(void)len;
	return true;
}

static bool quiet;
static unsigned int dropped_logs; /* the driver's self-test found the card block dead */
static unsigned int cd_high_logs; /* the driver's no-card line */

void hal_vlog(enum hal_log_level level, const char *fmt, va_list ap) {
	char line[256];

	(void)level;
	vsnprintf(line, sizeof(line), fmt, ap);
	if (strstr(line, "writes DROPPED"))
		dropped_logs++;
	if (strstr(line, "no card (detect high"))
		cd_high_logs++;
	if (!quiet)
		fprintf(stderr, "%s\n", line);
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	hal_vlog(level, fmt, ap);
	va_end(ap);
}

/* The fake bridge. */
static struct {
	bool up;
	bool in_session;
	unsigned int sessions, outside;
	uint16_t reg[0x10000];
	struct {
		uint16_t addr, value;
	} log[LOG_MAX];
	unsigned int n_log;
	uint8_t fifo[512];
	unsigned int fifo_pos, fifo_len;
	unsigned int busy_polls;
	bool dead; /* every command fails */
	bool hw_status; /* 6106 reads 00 after a command, answered or not */
	bool no_events; /* 6008 reads 0 */
	unsigned int clock_fields[16];
	unsigned int sent[64];     /* commands launched, by index */
	unsigned int armed;        /* command launches preceded by 600C=70 and 600A bits 70 */
	unsigned int clk32_at;     /* 1 + writes logged when CLK32K was requested first; 0: never */
	bool unclocked;            /* the card block without CLKI: its writes dropped, reads 0 */
	unsigned int pll_released; /* sessions ended in power save (0014 bit 0), the PLL starting */
} br;

/* The card: an RS-MMC in byte mode unless kind says otherwise. */
enum { IDLE, READY, IDENT, STBY, TRAN, DATA, RCV };
enum kind { MMC, MMC_SECTOR, SDSC, SDHC };
static struct {
	enum kind kind;
	bool present, app, ext_csd;
	unsigned int state, busy, multi_lba, write_left;
	uint32_t rca;
	struct {
		uint32_t lba;
		uint8_t data[512];
	} store[64];
	unsigned int n_store, cmd1_count, bad_frames;
} card;

static void pattern(uint32_t lba, uint8_t out[512]) {
	for (unsigned int i = 0; i < 512; i++)
		out[i] = (uint8_t)((lba * 2654435761u + i * 40503u) >> 13);
}

static void card_block(uint32_t lba, uint8_t out[512]) {
	for (unsigned int i = 0; i < card.n_store; i++)
		if (card.store[i].lba == lba) {
			memcpy(out, card.store[i].data, 512);
			return;
		}
	pattern(lba, out);
}

static void card_put(uint32_t lba, const uint8_t *data) {
	for (unsigned int i = 0; i < card.n_store; i++)
		if (card.store[i].lba == lba) {
			memcpy(card.store[i].data, data, 512);
			return;
		}
	if (card.n_store < 64) {
		card.store[card.n_store].lba = lba;
		memcpy(card.store[card.n_store++].data, data, 512);
	}
}

static void set_bits128(uint8_t r[16], unsigned int lsb, unsigned int width, uint32_t v) {
	for (unsigned int i = 0; i < width; i++) {
		unsigned int b = lsb + i;
		uint8_t m = (uint8_t)(1u << (b % 8));
		uint8_t *p = &r[15 - b / 8];
		*p = (v >> i) & 1u ? (uint8_t)(*p | m) : (uint8_t)(*p & ~m);
	}
}

static void put_response(const uint8_t *bytes, unsigned int n) {
	for (unsigned int i = 0; i < n; i++)
		br.reg[S1D_RESP + 2 * (16 - n + i)] = bytes[i];
}

static void short_response(uint8_t first, uint32_t v) {
	uint8_t b[6] = {first, (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v,
	        0x01};
	put_response(b, 6);
}

static uint32_t r1(unsigned int state) {
	return state << 9 | 1u << 8;
}

/* A command's response: false for none. */
static bool is_sd(void) {
	return card.kind == SDSC || card.kind == SDHC;
}

static bool sector(void) {
	return card.kind == MMC_SECTOR || card.kind == SDHC;
}

/* The SD commands, and an SD card's answers where they differ from an MMC's. */
static int sd_command(unsigned int index, uint32_t arg) {
	uint8_t r[16] = {0};
	bool app = card.app;

	card.app = false;
	if (app && index == 41) {
		if (card.state != IDLE && card.state != READY)
			return 0;
		uint32_t ccs = card.kind == SDHC && (arg & (1u << 30)) ? 1u << 30 : 0;
		if (card.busy) {
			card.busy--;
			short_response(0x3F, 0x00FF8000u);
		} else {
			card.state = READY;
			short_response(0x3F, 0x80FF8000u | ccs);
		}
		return 1;
	}
	switch (index) {
		case 1:
			return 0; /* an SD card doesn't know CMD1 */
		case 8:
			if (card.state != IDLE)
				return 0;
			short_response(8, arg & 0xFFF);
			return 1;
		case 55:
			card.app = true;
			short_response(55, r1(card.state) | 1u << 5);
			return 1;
		case 3:
			if (card.state != IDENT)
				return 0;
			card.rca = 0x1234;
			short_response(3, 0x1234u << 16 | 0x0500u);
			card.state = STBY;
			return 1;
		case 9:
			if (card.state != STBY || arg >> 16 != card.rca)
				return 0;
			if (card.kind == SDHC) {
				set_bits128(r, 126, 2, 1);
				set_bits128(r, 48, 22, BLOCKS / 1024u - 1u);
			} else {
				set_bits128(r, 62, 12, BLOCKS / 512u - 1u);
				set_bits128(r, 47, 3, 7);
			}
			set_bits128(r, 96, 8, 0x32);
			set_bits128(r, 84, 12, 0x5B5);
			set_bits128(r, 80, 4, 9);
			set_bits128(r, 0, 1, 1);
			put_response(r, 16);
			return 1;
		default:
			return -1; /* as an MMC */
	}
}

static bool card_command(unsigned int index, uint32_t arg) {
	uint8_t r[16] = {0};

	if (!card.present || br.dead)
		return false;
	if (is_sd()) {
		int done = sd_command(index, arg);
		if (done >= 0)
			return done;
	}
	switch (index) {
		case 0:
			card.state = IDLE;
			card.busy = 4;
			card.app = false;
			return true;
		case 1:
			if (card.state != IDLE && card.state != READY)
				return false;
			card.cmd1_count++;
			uint32_t access = card.kind == MMC_SECTOR ? 1u << 30 : 0;
			if (arg && card.busy) {
				card.busy--;
				short_response(0x3F, 0x00FF8000u | access);
			} else if (arg) {
				/* A sector-mode card is ready only for a host that sets the sector-mode bit. */
				if (access && !(arg & (1u << 30)))
					return false;
				card.state = READY;
				short_response(0x3F, 0x80FF8000u | access);
			} else {
				short_response(0x3F, 0x00FF8000u | access);
			}
			return true;
		case 2:
			if (card.state != READY)
				return false;
			set_bits128(r, 120, 8, 0x15);
			set_bits128(r, 0, 1, 1);
			put_response(r, 16);
			card.state = IDENT;
			return true;
		case 3:
			if (card.state != IDENT)
				return false;
			card.rca = arg >> 16;
			short_response(3, r1(IDENT));
			card.state = STBY;
			return true;
		case 9:
			if (card.state != STBY || arg >> 16 != card.rca)
				return false;
			set_bits128(r, 126, 2, 2);
			set_bits128(r, 122, 4, card.kind == MMC_SECTOR ? 4 : 3);
			set_bits128(r, 96, 8, 0x2A);
			set_bits128(r, 84, 12, 0x5B5);
			set_bits128(r, 80, 4, 9);
			set_bits128(r, 62, 12, BLOCKS / 512u - 1u);
			set_bits128(r, 47, 3, 7);
			set_bits128(r, 0, 1, 1);
			put_response(r, 16);
			return true;
		case 7:
			if (card.state != STBY || arg >> 16 != card.rca)
				return false;
			short_response(7, r1(STBY));
			card.state = TRAN;
			return true;
		case 12:
			if (card.state != DATA && card.state != RCV)
				return false;
			short_response(12, r1(card.state));
			card.state = TRAN;
			return true;
		case 13:
			if (arg >> 16 != card.rca || card.state < STBY)
				return false;
			short_response(13, r1(card.state));
			return true;
		case 8: /* MMC SEND_EXT_CSD */
			if (card.state != TRAN)
				return false;
			short_response(8, r1(TRAN));
			card.ext_csd = true;
			return true;
		case 16:
			if (card.state != TRAN)
				return false;
			short_response(16, r1(TRAN));
			return true;
		case 17:
		case 18:
		case 24:
		case 25:
			if (card.state != TRAN || (!sector() && arg % 512u) ||
			        (sector() ? arg : arg / 512u) >= BLOCKS)
				return false;
			short_response((uint8_t)index, r1(TRAN));
			card.multi_lba = sector() ? arg : arg / 512u;
			card.state = index == 18 ? DATA : index >= 24 ? RCV : TRAN;
			card.write_left = index == 24 ? 1 : BLOCKS;
			return true;
		default:
			return false; /* CMD8, CMD55: not MMC commands */
	}
}

static void next_block(void) {
	card_block(card.multi_lba++, br.fifo);
	br.fifo_pos = 0;
	br.fifo_len = 512;
	br.reg[S1D_STATUS] = 0x30;
}

/* START written: the controller runs it at once. */
static void start(uint16_t v) {
	br.reg[S1D_START] = 0;
	if (v & S1D_START_RESET) {
		br.reg[S1D_STATUS] = br.hw_status ? 0 : 0x20;
		return;
	}
	if (v == S1D_START_CLOCK) {
		br.clock_fields[(br.reg[S1D_CLOCK] >> 4) & 15]++;
		return;
	}
	if (v == S1D_START_INIT)
		return;
	if (v == S1D_START_READ) {
		next_block();
		return;
	}
	if (v == (S1D_START_BUSY | S1D_START_WRITE)) {
		if (br.fifo_len != 512)
			card.bad_frames++;
		card_put(card.multi_lba++, br.fifo);
		if (!--card.write_left)
			card.state = TRAN;
		br.fifo_len = 0;
		br.reg[S1D_STATUS] = 0x20;
		br.reg[S1D_START] = S1D_START_BUSY;
		br.busy_polls = BUSY_POLLS;
		return;
	}
	unsigned int index = br.reg[S1D_INDEX] & 63;
	uint32_t arg = 0;
	br.sent[index]++;
	if ((br.reg[0x600A] & 0x70) == 0x70 && br.reg[0x600C] == 0x70)
		br.armed++;
	br.reg[0x600C] = 0;
	for (unsigned int i = 0; i < 4; i++)
		arg = arg << 8 | (br.reg[S1D_ARG + 2 * i] & 0xFF);
	bool data = index == 17 || index == 18 || index == 24 || index == 25 ||
	            (index == 8 && v == 0x68);
	if (v != s1d_start_code(index) && !(index == 8 && v == 0x68))
		card.bad_frames++;
	if ((br.reg[S1D_MODE] & 6) != s1d_mode_bits(index))
		card.bad_frames++;
	if (data && (br.reg[S1D_LEN_LO] != 0 || br.reg[S1D_LEN_HI] != 2))
		card.bad_frames++;
	br.reg[0x6008] |= 0x40;
	/* As on the owner's S66 (fact 46): no answer is Response Over (bit 2); an R3, whose CRC
	   field is all ones, always sets the response CRC error (bit 1). */
	if (!card_command(index, arg)) {
		br.reg[S1D_STATUS] = br.hw_status ? 0 : 0x24;
		return;
	}
	br.reg[0x6008] |= v & 0x30;
	br.reg[S1D_STATUS] = br.hw_status ? 0 : index == 1 || index == 41 ? 0x22 : 0x20;
	if (card.ext_csd) {
		card.ext_csd = false;
		memset(br.fifo, 0, 512);
		br.fifo[212] = (uint8_t)BLOCKS;
		br.fifo[213] = (uint8_t)(BLOCKS >> 8);
		br.fifo[214] = (uint8_t)(BLOCKS >> 16);
		br.fifo[215] = (uint8_t)(BLOCKS >> 24);
		br.fifo_pos = 0;
		br.fifo_len = 512;
		br.reg[S1D_STATUS] = 0x30;
	} else if (index == 17 || index == 18) {
		next_block();
	}
	br.fifo_len = index == 24 || index == 25 ? 0 : br.fifo_len;
}

void hal_s66_bridge_lock(void) {
}

void hal_s66_bridge_unlock(void) {
}

bool hal_s66_bridge_begin(void) {
	if (!br.up)
		return false;
	if (br.in_session)
		br.outside++;
	br.in_session = true;
	br.sessions++;
	return true;
}

void hal_s66_bridge_end(void) {
	if (!br.in_session)
		br.outside++;
	if (br.reg[0x0014] & 1)
		br.pll_released++;
	br.in_session = false;
}

bool hal_s66_bridge_yield(uint32_t ms) {
	hal_s66_bridge_end();
	if (ms)
		hal_msleep(ms);
	return hal_s66_bridge_begin();
}

void hal_s66_bridge_clk32(uint32_t *con2, uint32_t *pin) {
	br.clk32_at = br.clk32_at ? br.clk32_at : br.n_log + 1;
	if (con2)
		*con2 = 0x2100E122u;
	if (pin)
		*pin = 0x20u;
}

bool hal_s66_bridge_read(uint16_t addr, uint16_t *value) {
	if (!br.in_session)
		br.outside++;
	if (br.unclocked && addr >= 0x6000) {
		*value = 0;
	} else if (addr == S1D_CARD_PINS) {
		/* 6002 bit 0 set (its reset value FF) read MMC_CD low on the owner's S66 (fact 43). */
		*value = (br.reg[0x6002] & 1) || card.present ? 0 : 1;
	} else if (addr == 0x6008) {
		*value = br.no_events ? 0 : br.reg[addr];
	} else if (addr == S1D_FIFO) {
		*value = br.fifo_pos < br.fifo_len ? br.fifo[br.fifo_pos++] : 0;
	} else if (addr == S1D_START && br.busy_polls) {
		*value = br.reg[addr];
		if (!--br.busy_polls)
			br.reg[S1D_START] = 0;
	} else {
		*value = br.reg[addr];
	}
	return true;
}

bool hal_s66_bridge_write(uint16_t addr, uint16_t value) {
	if (!br.in_session)
		br.outside++;
	if (br.n_log < LOG_MAX)
		br.log[br.n_log].addr = addr, br.log[br.n_log++].value = value;
	if (br.unclocked && addr >= 0x6000)
		return true;
	if (addr == S1D_FIFO) {
		if (br.fifo_len < 512)
			br.fifo[br.fifo_len++] = (uint8_t)value;
		return true;
	}
	if (addr == 0x600C)
		br.reg[0x6008] &= (uint16_t)~value;
	br.reg[addr] = value;
	if (addr == S1D_START)
		start(value);
	return true;
}

/* Index of the first logged write of (addr, value) at or after from; -1 if none. */
static int find(unsigned int from, uint16_t addr, uint16_t value) {
	for (unsigned int i = from; i < br.n_log; i++)
		if (br.log[i].addr == addr && br.log[i].value == value)
			return (int)i;
	return -1;
}

static bool wrote(uint16_t addr) {
	for (unsigned int i = 0; i < br.n_log; i++)
		if (br.log[i].addr == addr)
			return true;
	return false;
}

static void test_helpers(void) {
	CHECK_INT(s1d_start_code(0), 0x40);
	CHECK_INT(s1d_start_code(7), 0x70);
	CHECK_INT(s1d_start_code(12), 0x70);
	CHECK_INT(s1d_start_code(38), 0x70);
	CHECK_INT(s1d_start_code(17), 0x68);
	CHECK_INT(s1d_start_code(18), 0x68);
	CHECK_INT(s1d_start_code(1), 0x60);
	CHECK_INT(s1d_start_code(13), 0x60);
	CHECK_INT(s1d_start_code(24), 0x60);
	CHECK_INT(s1d_start_code(25), 0x60);
	CHECK_INT(s1d_mode_bits(2), 4);
	CHECK_INT(s1d_mode_bits(9), 4);
	CHECK_INT(s1d_mode_bits(10), 4);
	CHECK_INT(s1d_mode_bits(18), 2);
	CHECK_INT(s1d_mode_bits(25), 2);
	CHECK_INT(s1d_mode_bits(17), 0);
	/* q = 52000 / kHz: <5, 5-62, 63-130, 131, 132-255, 256 on. */
	CHECK_INT(s1d_clock_field(20000), 0x30);
	CHECK_INT(s1d_clock_field(10401), 0x30);
	CHECK_INT(s1d_clock_field(10400), 0x50);
	CHECK_INT(s1d_clock_field(839), 0x50);
	CHECK_INT(s1d_clock_field(825), 0x90);
	CHECK_INT(s1d_clock_field(400), 0x90);
	CHECK_INT(s1d_clock_field(396), 0xA0);
	CHECK_INT(s1d_clock_field(390), 0xE0);
	CHECK_INT(s1d_clock_field(204), 0xE0);
	CHECK_INT(s1d_clock_field(203), 0xF0);
	CHECK_INT(s1d_clock_field(0), 0xF0);

	uint32_t r[4];
	static const uint8_t r1b[6] = {0x0D, 0x00, 0x00, 0x09, 0x00, 0x33};
	s1d_unpack(r1b, false, r);
	CHECK_INT(r[0], 0x900);
	uint8_t csd[16];
	for (unsigned int i = 0; i < 16; i++)
		csd[i] = (uint8_t)(0x10 + i);
	s1d_unpack(csd, true, r);
	CHECK_INT(r[0], 0x10111213);
	CHECK_INT(r[3], 0x1C1D1E1F);
}

/* The display hasn't brought the bridge up: no card, no register touched. */
static void test_no_bridge(void) {
	CHECK_INT(sd_probe(), -ENODEV);
	CHECK_INT(br.n_log, 0);
	CHECK(sd_cd_level());
}

/* Register 0000 isn't the S1D13716's: nothing written, no card. */
static void test_wrong_identity(void) {
	br.up = true;
	br.reg[S1D_ID] = 0x0000;
	CHECK_INT(sd_probe(), -ENODEV);
	CHECK_INT(br.n_log, 0);
}

static void test_no_card(void) {
	br.reg[S1D_ID] = 0x006B;
	br.reg[0x0014] = 0x1600;
	br.reg[0x6002] = 0x00FF;
	card.present = false;
	uint64_t t0 = now_us;
	CHECK_INT(sd_probe(), -ENODEV);
	CHECK(now_us - t0 < 2000000u);
	/* CLKI before the first bridge write (facts 39-40), then the wake from 0180 on. */
	CHECK_INT(br.clk32_at, 1);
	int i = find(0, 0x0180, 0x0800);
	CHECK(i == 0);
	static const uint16_t order[][2] = {{0x0014, 0x0600}, {0x000C, 0x1027}, {0x000E, 0x2840},
	        {0x0010, 0x0103}, {0x0018, 0}, {0x0014, 0x0601}, {0x0012, 0}, {0x0014, 0x0600},
	        {0x030C, 0}, {0x030C, 2}, {0x0300, 3}, {0x0110, 0}, {0x0114, 1}, {0x0100, 1},
	        {0x0110, 0x0409}, {0x6000, 1}, {0x6000, 9}, {0x6104, 1}, {0x600C, 0xFFFF},
	        {0x600A, 0x0100}, {0x6100, 0}, {0x6002, 0x00FE}, {0x600A, 0x0070}, {0x600A, 0x0100},
	        {0x6002, 0x00E2}, {0x6104, 1}, {0x6104, 2}, {0x6104, 0x80}, {0x6002, 0x00FE}};
	for (unsigned int k = 0; k < sizeof(order) / sizeof(order[0]); k++) {
		int j = find((unsigned int)i, order[k][0], order[k][1]);
		if (j < 0)
			fprintf(stderr, "write %04x=%04x missing\n", order[k][0], order[k][1]);
		CHECK(j >= i);
		i = j < 0 ? i : j;
	}
	/* As in the stock, MMC_CD high stops every command (fact 16), said once per power-on. */
	CHECK(find(0, S1D_START, 0x40) < 0);
	CHECK_INT(cd_high_logs, 1);
	/* A forced probe sends them anyway and finds nothing. */
	CHECK_INT(sd_probe_forced(), -ENODEV);
	CHECK(find(0, S1D_START, 0x40) >= 0);
	CHECK_INT(cd_high_logs, 2);
	/* fw89 card pins: the raw registers, then the detect change acknowledged. */
	uint16_t regs[8], values[8];
	CHECK_INT(hal_mmci_pins(regs, values, 8), 5);
	CHECK_INT(regs[1], S1D_CARD_PINS);
	CHECK_INT(values[1] & 1, 1);
	CHECK(find(0, 0x600C, 0x0100) >= 0);
	/* The MMC_VCC probe pulls SDCMD down and restores 00E2 (fact 43). */
	CHECK(find(0, 0x6002, 0x00EA) >= 0);
	CHECK(!wrote(0x0A02));
	CHECK(br.clock_fields[0xE] >= 1);
	/* The PLL starts with the bridge held in power save (fact 41). */
	CHECK_INT(br.pll_released, 0);
	CHECK_INT(dropped_logs, 0);
}

/* The owner's first logs: a card block without its clock drops writes and reads 0. The self-test
 * says so at every power-on; nothing hangs. */
static void test_unclocked(void) {
	br.unclocked = true;
	card.present = true;
	uint64_t t0 = now_us;
	CHECK_INT(sd_probe(), -ENODEV);
	CHECK(now_us - t0 < 5000000u);
	CHECK_INT(dropped_logs, 1);
	CHECK(!br.in_session);
	br.unclocked = false;
	card.present = false;
	dropped_logs = 0;
	/* The detect level read as "card in" while the block was dead: resynchronised. */
	CHECK_INT(sd_probe(), -ENODEV);
	CHECK_INT(dropped_logs, 0);
}

static void test_insert_and_read(void) {
	uint8_t *buf = malloc(40 * 512);
	uint8_t want[512];
	struct sd_info info;

	CHECK(!sd_wait_event(1000));
	card.present = true;
	CHECK(sd_wait_event(2000));
	br.n_log = 0;
	CHECK_INT(sd_probe(), 0);
	sd_get_info(&info);
	CHECK(info.present && info.mmc && !info.high_capacity);
	CHECK_INT(info.rca, 1);
	CHECK_INT(info.csd.blocks, BLOCKS);
	CHECK_INT(info.clock_hz, 12000000);
	CHECK_INT(card.bad_frames, 0);
	CHECK(card.cmd1_count >= 5);
	CHECK_INT(br.clock_fields[3], 1);
	/* CMD9's registers in the stock's order: mode, argument, index, start (fact 19). */
	int i = find(0, S1D_INDEX, 9);
	CHECK(i >= 6);
	if (i >= 6) {
		CHECK_INT(br.log[i - 5].addr, S1D_MODE);
		CHECK_INT(br.log[i - 4].addr, S1D_ARG);
		CHECK_INT(br.log[i - 4].value, 0);
		CHECK_INT(br.log[i - 3].value, 1);
		CHECK_INT(br.log[i - 1].addr, S1D_ARG + 6);
		CHECK_INT(br.log[i + 1].addr, S1D_START);
		CHECK_INT(br.log[i + 1].value, 0x60);
	}

	CHECK_INT(sd_read(7, buf, 1), 0);
	pattern(7, want);
	CHECK(memcmp(buf, want, 512) == 0);
	CHECK_INT(sd_read(100, buf, 40), 0);
	for (unsigned int b = 0; b < 40; b++) {
		pattern(100 + b, want);
		CHECK(memcmp(buf + 512 * b, want, 512) == 0);
	}
	CHECK_INT(card.bad_frames, 0);
	CHECK_INT(br.outside, 0);
	CHECK(!br.in_session);
	free(buf);
}

static void test_write(void) {
	uint8_t *buf = malloc(3 * 512);
	uint8_t *back = malloc(3 * 512);

	for (unsigned int i = 0; i < 3 * 512; i++)
		buf[i] = (uint8_t)(i * 7 + 1);
	br.n_log = 0;
	CHECK_INT(sd_write(50, buf, 3), 0);
	unsigned int programs = 0;
	for (unsigned int i = 0; i < br.n_log; i++)
		programs += br.log[i].addr == S1D_START && br.log[i].value == 0x14;
	CHECK_INT(programs, 3);
	CHECK_INT(sd_read(50, back, 3), 0);
	CHECK(memcmp(buf, back, 3 * 512) == 0);
	CHECK_INT(sd_write(60, buf, 1), 0);
	CHECK_INT(sd_read(60, back, 1), 0);
	CHECK(memcmp(buf, back, 512) == 0);
	CHECK_INT(card.bad_frames, 0);
	CHECK_INT(br.outside, 0);
	free(buf);
	free(back);
}

static void test_remove(void) {
	uint8_t buf[512];

	card.present = false;
	CHECK(sd_wait_event(2000));
	CHECK(!sd_alive());
	CHECK(sd_read(0, buf, 1) < 0);
	sd_release();
}

/* A card that is in but never answers: bounded, then no card. */
static void test_dead_card(void) {
	card.present = true;
	br.dead = true;
	uint64_t t0 = now_us;
	CHECK_INT(sd_probe(), -ENODEV);
	CHECK(now_us - t0 < 5000000u);
	br.dead = false;
	CHECK(!br.in_session);
	CHECK_INT(br.outside, 0);
}

static void probe_as_owner_phone(bool no_events) {
	struct sd_info info;

	card.present = true;
	card.state = IDLE;
	br.hw_status = true;
	br.no_events = no_events;
	memset(br.sent, 0, sizeof(br.sent));
	br.armed = 0;
	CHECK_INT(sd_probe(), 0);
	sd_get_info(&info);
	CHECK(info.present && info.mmc);
	CHECK_INT(info.csd.blocks, BLOCKS);
	/* The stock's sequence: CMD0 twice, CMD1 until ready, CMD2, 3, 9, 13, 7, 16; no SD command. */
	CHECK_INT(br.sent[0], 2);
	CHECK(br.sent[1] >= 5);
	CHECK_INT(br.sent[8], 0);
	CHECK_INT(br.sent[55], 0);
	CHECK_INT(br.sent[41], 0);
	CHECK_INT(br.sent[13], 1);
	CHECK_INT(br.sent[16], 1);
	CHECK_INT(br.armed, br.sent[0] + br.sent[1] + 6);
	CHECK_INT(card.bad_frames, 0);
	uint8_t buf[512], want[512];
	CHECK_INT(sd_read(9, buf, 1), 0);
	pattern(9, want);
	CHECK(memcmp(buf, want, 512) == 0);
	br.hw_status = false;
	br.no_events = false;
}

/*
 * The owner's log: 6106 read 00 after CMD0 and after an unanswered CMD8, and the generic probe
 * took CMD8 as answered with 00000000 (-EMEDIUMTYPE, "card unusable -124"). An unanswered command
 * is now a timeout, through the missing 6008 response event, or through the response's first
 * byte when 6008 shows nothing.
 */
static void test_owner_log(void) {
	uint32_t r[4];

	card.present = true;
	br.hw_status = true;
	CHECK_INT(sd_probe(), 0);
	hal_mmci_power_on();
	hal_mmci_cmd(0, 0, HAL_MMCI_RESP_NONE, NULL);
	CHECK_INT(hal_mmci_cmd(8, 0x1AA, HAL_MMCI_RESP_SHORT, r), -ETIMEDOUT);
	CHECK_INT(hal_mmci_cmd(55, 0, HAL_MMCI_RESP_SHORT, r), -ETIMEDOUT);
	br.no_events = true;
	hal_mmci_power_on();
	hal_mmci_cmd(0, 0, HAL_MMCI_RESP_NONE, NULL);
	CHECK_INT(hal_mmci_cmd(8, 0x1AA, HAL_MMCI_RESP_SHORT, r), -ETIMEDOUT);
	CHECK_INT(hal_mmci_cmd(1, 0x00FF8000, HAL_MMCI_RESP_SHORT_NOCRC, r), 0);
	CHECK_INT(r[0] & 0x00FF8000u, 0x00FF8000u);
	br.hw_status = false;
	br.no_events = false;

	probe_as_owner_phone(false);
	probe_as_owner_phone(true);

	/* The generic SD-first probe on the same hardware: CMD8 and CMD55 time out, MMC follows. */
	static struct fw89_board generic;
	const struct fw89_board *s66 = fw89_board();
	generic = *s66;
	generic.card_mmc_only = false;
	fw89_board_set(&generic);
	card.state = IDLE;
	br.hw_status = true;
	memset(br.sent, 0, sizeof(br.sent));
	CHECK_INT(sd_probe(), 0);
	CHECK(br.sent[8] >= 1);
	br.hw_status = false;
	fw89_board_set(s66);
}

/* One kind of card, on the owner's phone's controller or the plain fake: identified, sized, and
 * blocks 9 and 300-302 read back (block addressing for the sector kinds). */
static void probe_kind(enum kind kind, bool hw, const char *type, bool sd_path) {
	struct sd_info info;
	uint8_t *buf = malloc(3 * 512);
	uint8_t want[512];

	card.kind = kind;
	card.present = true;
	card.state = IDLE;
	card.app = false;
	br.hw_status = hw;
	memset(br.sent, 0, sizeof(br.sent));
	CHECK_INT(sd_probe(), 0);
	sd_get_info(&info);
	CHECK(info.present);
	CHECK(strcmp(sd_type_name(&info), type) == 0);
	CHECK_INT(info.csd.blocks, BLOCKS);
	/* The stock's MMC sequence always comes first; SD only after CMD1 went unanswered. */
	CHECK_INT(br.sent[0], sd_path ? 3 : 2);
	CHECK(br.sent[1] >= 1);
	CHECK_INT(br.sent[41] > 0, sd_path);
	CHECK_INT(br.sent[2], 1);
	CHECK_INT(card.bad_frames, 0);
	CHECK_INT(sd_read(9, buf, 1), 0);
	pattern(9, want);
	CHECK(memcmp(buf, want, 512) == 0);
	CHECK_INT(sd_read(300, buf, 3), 0);
	for (unsigned int b = 0; b < 3; b++) {
		pattern(300 + b, want);
		CHECK(memcmp(buf + 512 * b, want, 512) == 0);
	}
	CHECK_INT(br.outside, 0);
	br.hw_status = false;
	card.kind = MMC;
	free(buf);
}

/* The owner's decisions of 2026-12-17: an SD card in an adapter (no CMD1 answer), a sector-mode
 * MMC and an SDHC card, each on both controller models. */
static void test_card_kinds(void) {
	for (int hw = 0; hw < 2; hw++) {
		probe_kind(SDSC, hw, "sdsc", true);
		probe_kind(SDHC, hw, "sdhc", true);
		probe_kind(MMC_SECTOR, hw, "mmchc", false);
		probe_kind(MMC, hw, "mmc", false);
	}
}

int main(void) {
	static struct fw89_board s66;

	s66 = *fw89_board();
	s66.has_card = true;
	s66.card_mmc_only = true;
	fw89_board_set(&s66);
	test_helpers();
	CHECK_INT(sd_init(), 0);
	quiet = true;
	test_no_bridge();
	test_wrong_identity();
	test_no_card();
	test_unclocked();
	quiet = false;
	test_insert_and_read();
	quiet = true;
	test_write();
	test_owner_log();
	test_card_kinds();
	test_remove();
	test_dead_card();
	return check_result("sd_s66");
}
