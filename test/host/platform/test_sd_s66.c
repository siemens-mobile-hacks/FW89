/* SPDX-License-Identifier: MIT */
/*
 * platform/sd on the display bridge's card host (hal/src/mmci/s1d13716_mmc.c, hal/src/dif/sgold_bridge.c)
 * and a fake bridge with an RS-MMC, for the phone named on the command line. The fake answers in
 * register terms from doc/hw/sgold-s66-card.md: start codes, status, events, response and FIFO
 * registers, the interrupt line, and card registers that are dead without the bridge's clock.
 *
 * test_sequences holds FW89's accesses against the phone's stock's, sgold_card.seq
 * (tools/re/stock_card_run.py). The others cover what FW89 adds and every way a transfer can fail.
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
#include <hal/clk32.h>
#include <hal/gpio.h>
#include <hal/mmci.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/sd.h>

#include "../lib/check.h"
#include "s1d13716_mmc.h"

#define BLOCKS   131072u /* 64 MiB */
#define LOG_MAX  65536u
#define BUSY_US  3000u

/* hal/os.h: one thread; virtual time moves with every look at the clock and every sleep. */
static uint64_t now_us;

uint64_t hal_time_us(void) {
	return now_us += 50;
}

static void log_sleep(uint32_t ms);
static unsigned int locked, open_waits; /* waits in the middle of an access that deep sleep could cut */

static void waited(void) {
	open_waits += locked && !sd_busy();
}

void hal_msleep(uint32_t ms) {
	waited();
	now_us += (uint64_t)ms * 1000u;
	log_sleep(ms);
}

void hal_udelay(uint32_t us) {
	now_us += us;
}

void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}

void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
	locked++;
}

void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
	locked--;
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
	waited();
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
static unsigned int dead_line_logs; /* the driver found the interrupt line useless */

void hal_vlog(enum hal_log_level level, const char *fmt, va_list ap) {
	char line[256];

	(void)level;
	vsnprintf(line, sizeof(line), fmt, ap);
	if (strstr(line, "interrupt line with an event") || strstr(line, "calls without a change"))
		dead_line_logs++;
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
		enum { WRITE, READ, SLEEP } kind;
		uint16_t addr, value; /* SLEEP: ticks in value */
	} log[LOG_MAX];
	unsigned int n_log;
	uint8_t fifo[512];
	unsigned int fifo_pos, fifo_len;
	uint32_t busy_us;    /* a block's programming time */
	uint64_t busy_until; /* its end */
	bool dead; /* every command fails */
	bool hw_status; /* 6106 reads 00 after a command, answered or not */
	bool no_events; /* 6008 reads 0 */
	unsigned int clock_fields[16];
	unsigned int sent[64];     /* commands launched, by index */
	unsigned int armed;        /* command launches preceded by 600C=70 and 600A bits 70 */
	int clk32;                 /* users of the 32 kHz clock */
	bool line_dead;            /* GPIO5 stays low */
	bool line_stuck;           /* GPIO5 stays high */
	bool hang, mute;           /* a block that never ends, no data */
	unsigned int rcrc_block, wcrc_block; /* 1 + blocks to go to one with a bad CRC; 0: none */
	int remove_after;          /* the card leaves when this many more blocks are through; -1: never */
	unsigned int touched_asleep; /* accesses above 0018 without the PLL */
	bool unclocked;            /* the card block without CLKI: its writes dropped, reads 0 */
	unsigned int pll_released; /* sessions ended in power save (0014 bit 0), the PLL starting */
} br;

static void log_access(int kind, uint16_t addr, uint16_t value) {
	if (br.n_log < LOG_MAX) {
		br.log[br.n_log].kind = kind;
		br.log[br.n_log].addr = addr;
		br.log[br.n_log++].value = value;
	}
}

static void log_sleep(uint32_t ms) {
	if (ms * 1000u / 4615u >= 11)
		log_access(SLEEP, 0, (uint16_t)(ms * 1000u / 4615u));
}

/* The card: an RS-MMC in byte mode unless kind says otherwise. */
enum { IDLE, READY, IDENT, STBY, TRAN, DATA, RCV };
enum kind { MMC, MMC_SECTOR, SDSC, SDHC };
static struct {
	enum kind kind;
	bool present, app, ext_csd;
	bool silent; /* over 2 GB and not offered sector mode: no answer until its power goes */
	unsigned int state, busy, multi_lba, write_left;
	uint32_t rca, cmd3_flags, cmd13_flags;
	struct {
		uint32_t lba;
		uint8_t data[512];
	} store[64];
	unsigned int n_store, cmd1_count, bad_frames;
	unsigned int cmd1_busy; /* CMD1 tries before the card is ready */
	uint8_t cid;
} card = {.cmd1_busy = 4, .cid = 0x15};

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

	if (!card.present || br.dead || card.silent)
		return false;
	if (is_sd()) {
		int done = sd_command(index, arg);
		if (done >= 0)
			return done;
	}
	switch (index) {
		case 0:
			card.state = IDLE;
			card.busy = card.cmd1_busy;
			card.app = false;
			return true;
		case 1:
			if (card.state != IDLE && card.state != READY)
				return false;
			card.cmd1_count++;
			uint32_t access = card.kind == MMC_SECTOR ? 1u << 30 : 0;
			if (arg && card.busy && (!access || (arg & access))) {
				card.busy--;
				short_response(0x3F, 0x00FF8000u | access);
			} else if (arg) {
				/* A sector-mode card is ready only for a host that sets the sector-mode bit. */
				if (access && !(arg & (1u << 30))) {
					card.silent = true;
					return false;
				}
				card.state = READY;
				short_response(0x3F, 0x80FF8000u | access);
			} else {
				short_response(0x3F, 0x00FF8000u | access);
			}
			return true;
		case 2:
			if (card.state != READY)
				return false;
			set_bits128(r, 120, 8, card.cid);
			set_bits128(r, 0, 1, 1);
			put_response(r, 16);
			card.state = IDENT;
			return true;
		case 3:
			if (card.state != IDENT)
				return false;
			card.rca = arg >> 16;
			short_response(3, r1(IDENT) | card.cmd3_flags);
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
			short_response(13, r1(card.state) | card.cmd13_flags);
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

/* A card put in or taken out: the detect's event, which the bridge takes also while it sleeps. */
static void slot(bool present) {
	if (card.present != present && (br.reg[0x600A] & 0x100))
		br.reg[0x6008] |= 0x100;
	card.present = present;
	card.state = IDLE;
}

static void block_through(void) {
	if (br.remove_after >= 0 && br.remove_after-- == 0)
		slot(false);
}

static void next_block(void) {
	if (br.mute || !card.present)
		return;
	card_block(card.multi_lba++, br.fifo);
	br.fifo_pos = 0;
	br.fifo_len = 512;
	br.reg[S1D_STATUS] = br.rcrc_block == 1 ? 0x18 : 0x10;
	br.reg[0x6008] |= S1D_EVENT_READ;
	br.rcrc_block -= br.rcrc_block > 0;
	block_through();
}

static void settle(void) {
	if (br.busy_until && now_us >= br.busy_until) {
		br.busy_until = 0;
		br.reg[S1D_START] = 0;
		br.reg[0x6008] |= S1D_EVENT_BUSY;
	}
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
		if (br.hang || !card.present)
			return;
		bool bad = br.wcrc_block == 1;
		br.wcrc_block -= br.wcrc_block > 0;
		if (!bad)
			card_put(card.multi_lba, br.fifo);
		card.multi_lba++;
		if (!--card.write_left)
			card.state = TRAN;
		br.fifo_len = 0;
		br.reg[S1D_STATUS] = bad ? 0x28 : 0x20;
		br.reg[0x6008] |= S1D_EVENT_SENT;
		br.reg[S1D_START] = S1D_START_BUSY;
		br.busy_until = now_us + br.busy_us;
		block_through();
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
		br.reg[0x6008] |= br.hw_status ? 0 : v & 0x20;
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
		br.reg[S1D_STATUS] = 0x10;
		br.reg[0x6008] |= S1D_EVENT_READ;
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
	br.reg[0x0014] &= (uint16_t)~0x1000;
	return true;
}

void hal_s66_bridge_end(void) {
	if (!br.in_session)
		br.outside++;
	br.reg[0x0014] |= 0x1000;
	br.in_session = false;
}

bool hal_s66_bridge_yield(uint32_t ms) {
	hal_s66_bridge_end();
	if (ms)
		hal_msleep(ms);
	return hal_s66_bridge_begin();
}

void hal_clk32_request(void) {
	br.clk32++;
}

void hal_clk32_release(void) {
	br.clk32--;
}

void hal_gpio_config(unsigned int pin, uint32_t config) {
	CHECK_INT(pin, 5);
	CHECK_INT(config, HAL_GPIO_MANUAL);
}

/* GPIO5, the bridge's interrupt line. */
bool hal_gpio_read(unsigned int pin) {
	CHECK_INT(pin, 5);
	settle();
	return br.line_stuck ||
	       (!br.line_dead && (br.reg[0x0A02] & 0x80) && (br.reg[0x6008] & br.reg[0x600A]));
}

static bool clocked(void) {
	return br.clk32 > 0 && !(br.reg[0x0012] & 1) && !(br.reg[0x0014] & 1);
}

bool hal_s66_bridge_read(uint16_t addr, uint16_t *value) {
	if (!br.in_session)
		br.outside++;
	if (addr >= 0x6000 && !clocked())
		br.touched_asleep++;
	settle();
	if (br.unclocked && addr >= 0x6000) {
		*value = 0;
	} else if (addr == S1D_CARD_PINS) {
		/* 6002 bit 0 set (its reset value FF) read MMC_CD low on the owner's S66 (fact 43). */
		*value = (uint16_t)(((br.reg[0x6002] & 1) || card.present ? 0 : 1) |
		                    (br.busy_until ? 0 : 0x10));
	} else if (addr == 0x6008) {
		*value = br.no_events ? 0 : br.reg[addr];
	} else if (addr == S1D_FIFO) {
		*value = br.fifo_pos < br.fifo_len ? br.fifo[br.fifo_pos++] : 0;
		if (br.fifo_pos == br.fifo_len)
			br.reg[S1D_STATUS] = 0x20;
	} else {
		*value = br.reg[addr];
	}
	if (addr == S1D_FIFO || addr == S1D_CARD_PINS || addr == S1D_STATUS || addr >= S1D_RESP)
		log_access(READ, addr, 0);
	return true;
}

bool hal_s66_bridge_write(uint16_t addr, uint16_t value) {
	if (!br.in_session)
		br.outside++;
	if (addr >= 0x6000 && !clocked())
		br.touched_asleep++;
	log_access(WRITE, addr, value);
	if (br.unclocked && addr >= 0x6000)
		return true;
	if (addr == S1D_FIFO) {
		if (br.fifo_len < 512)
			br.fifo[br.fifo_len++] = (uint8_t)value;
		return true;
	}
	if (addr == S1D_CARD_POWER && value == 0x00FE)
		card.silent = false;
	if (addr == 0x600C)
		br.reg[0x6008] &= (uint16_t)~value;
	br.reg[addr] = value;
	if (addr == S1D_START)
		start(value);
	return true;
}

bool hal_s66_bridge_write_bytes(uint16_t addr, const uint8_t *bytes, unsigned int n) {
	bool ok = true;

	for (unsigned int i = 0; i < n; i++)
		ok &= hal_s66_bridge_write(addr, bytes[i]);
	return ok;
}

bool hal_s66_bridge_read_bytes(uint16_t addr, uint8_t *bytes, unsigned int n) {
	bool ok = true;
	uint16_t v = 0;

	CHECK((br.reg[0x0000] & 3) >= 2);
	for (unsigned int i = 0; i < n; i++) {
		ok &= hal_s66_bridge_read(addr, &v);
		bytes[i] = (uint8_t)v;
	}
	return ok;
}

/* Index of the first logged write of (addr, value) at or after from; -1 if none. */
static int find(unsigned int from, uint16_t addr, uint16_t value) {
	for (unsigned int i = from; i < br.n_log; i++)
		if (br.log[i].kind == WRITE && br.log[i].addr == addr && br.log[i].value == value)
			return (int)i;
	return -1;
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
	CHECK_INT(s1d_clock_field(52000, 20000), 0x30);
	CHECK_INT(s1d_clock_field(52000, 10401), 0x30);
	CHECK_INT(s1d_clock_field(52000, 10400), 0x50);
	CHECK_INT(s1d_clock_field(52000, 839), 0x50);
	CHECK_INT(s1d_clock_field(52000, 825), 0x90);
	CHECK_INT(s1d_clock_field(52000, 400), 0x90);
	CHECK_INT(s1d_clock_field(52000, 396), 0xA0);
	CHECK_INT(s1d_clock_field(52000, 390), 0xE0);
	CHECK_INT(s1d_clock_field(52000, 204), 0xE0);
	CHECK_INT(s1d_clock_field(52000, 203), 0xF0);
	CHECK_INT(s1d_clock_field(52000, 0), 0xF0);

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

/* The bridge as the display leaves it. */
static void bridge_reset(void) {
	hal_mmci_power_off(false);
	CHECK(!hal_bridge_awake());
	memset(&br, 0, sizeof(br));
	br.up = true;
	br.remove_after = -1;
	br.reg[0x0000] = 0x706B;
	br.reg[0x0012] = 1;
	br.reg[0x0014] = fw89_board()->card_bridge->first_config ? 0x1600 : 0x1211;
	br.reg[0x6002] = 0x00FF;
	br.reg[S1D_CLOCK] = 0x31;
	br.reg[S1D_MODE] = 0x41;
	br.reg[S1D_STATUS] = 0x20;
	br.busy_us = BUSY_US;
}

static void healthy(void) {
	CHECK_INT(br.outside, 0);
	CHECK_INT(br.touched_asleep, 0);
	CHECK_INT(open_waits, 0);
	CHECK_INT(locked, 0);
	CHECK(!br.in_session);
	CHECK_INT(card.bad_frames, 0);
	CHECK_INT(br.clk32, hal_bridge_awake());
}

/* The display hasn't brought the bridge up: no card, no register touched. */
static void test_no_bridge(void) {
	br.up = false;
	CHECK_INT(sd_probe(), -ENODEV);
	CHECK_INT(br.n_log, 0);
	CHECK(sd_cd_level());
}

/* Another chip: the stock's identity check fails, nothing but 0180 bit 11 is written. */
static void test_wrong_identity(void) {
	bridge_reset();
	br.reg[0x0000] = 0x0000;
	CHECK_INT(sd_probe(), -ENODEV);
	CHECK_INT(br.n_log, 1);
	CHECK_INT(br.log[0].addr, 0x0180);
	CHECK_INT(br.clk32, 0);
}

static void test_no_card(void) {
	bridge_reset();
	card.present = false;
	uint64_t t0 = now_us;
	CHECK_INT(sd_probe(), -ENODEV);
	CHECK(now_us - t0 < 2000000u);
	/* As in the stock, MMC_CD high stops every command (fact 16) and the bridge sleeps again. */
	CHECK(find(0, S1D_START, 0x40) < 0);
	CHECK(!hal_bridge_awake());
	healthy();
}

/* The owner's first logs: a card block without its clock drops writes and reads 0. Nothing hangs. */
static void test_unclocked(void) {
	bridge_reset();
	br.unclocked = true;
	card.present = true;
	uint64_t t0 = now_us;
	CHECK_INT(sd_probe(), -ENODEV);
	CHECK(now_us - t0 < 5000000u);
	CHECK(!br.in_session);
	br.unclocked = false;
	card.present = false;
	CHECK_INT(sd_probe(), -ENODEV);
}

/* --- Against the stock ----------------------------------------------------------------------- */

static const char *phone;

/*
 * Holds the log from 'from' on against the section "[phone what]" of sgold_card.seq: writes, sleeps
 * of 11 ticks and more and FIFO blocks must be the same; reads the stock decides by must be there, and
 * FW89 may read more. Afterwards FW89 may go on only with rest set, its own recovery.
 */
static void same_as_stock(const char *what, unsigned int from, bool rest) {
	FILE *f = fopen(SEQUENCES, "r");
	char line[80], section[40], want[24], got[24] = "";
	unsigned int i = from, enable = 2;
	bool in = false, seen = false, ok = true;

	snprintf(section, sizeof(section), "[%s %s]", phone, what);
	CHECK(f != NULL);
	for (;;) {
		bool more = f && fgets(line, sizeof(line), f);
		if (more && line[0] == '[') {
			in = strncmp(line, section, strlen(section)) == 0;
			seen |= in;
			continue;
		}
		if (more && (!in || line[0] == '\n' || line[0] == '#'))
			continue;
		snprintf(want, sizeof(want), "%.*s", more ? (int)strcspn(line, "\n") : 0, line);
		if (!more && rest)
			break;
		for (;; i++) {
			got[0] = 0;
			if (i >= br.n_log)
				break;
			uint16_t a = br.log[i].addr, v = br.log[i].value;
			if (br.log[i].kind == SLEEP) {
				snprintf(got, sizeof(got), "T %u", v);
			} else if (a == S1D_FIFO) {
				snprintf(got, sizeof(got), "F");
			} else if (br.log[i].kind == READ) {
				if (a >= S1D_RESP)
					continue;
				snprintf(got, sizeof(got), "R %04X", a);
				if (strcmp(got, want) != 0)
					continue;
			} else {
				if (a == 0x0A02 && v == enable)
					continue;
				enable = a == 0x0A02 ? v : enable;
				snprintf(got, sizeof(got), "W %04X %04X", a, v);
			}
			break;
		}
		if (strcmp(got, want) != 0) {
			fprintf(stderr, "%s %s: FW89 %s, the stock %s, at access %u\n", phone, what,
			        got[0] ? got : "ends", want[0] ? want : "ends", i - from);
			ok = false;
			break;
		}
		if (!more)
			break;
		i += want[0] == 'F' ? HAL_MMCI_BLOCK : 1;
	}
	if (f)
		fclose(f);
	CHECK(seen);
	CHECK(ok);
}

static void transfer_as_stock(const char *what, bool write, unsigned int blocks, bool fails) {
	static uint8_t buf[3 * 512];

	br.reg[0x0A02] = 0x80;
	br.n_log = 0;
	int ret = write ? sd_write(0x1000, buf, blocks) : sd_read(0x1000, buf, blocks);
	CHECK_INT(ret < 0, fails);
	same_as_stock(what, 0, true);
}

static void test_sequences(void) {
	bridge_reset();
	card.present = true;
	card.cmd1_busy = 2;
	br.busy_us = 0;
	hal_mmci_power_off(false);
	/* The first wake after the reset differs from the later ones; the tests before had it. */
	CHECK_INT(sd_probe(), 0);
	same_as_stock("wake2", 0, true);
	/* The init comes with the first access, after the wake's last wait. */
	unsigned int i = 0;
	for (unsigned int k = 0; k < br.n_log; k++)
		if (br.log[k].kind == SLEEP && br.log[k].value == 50)
			i = k + 1;
	CHECK(i > 0);
	same_as_stock("init", i, true);

	transfer_as_stock("read1", false, 1, false);
	transfer_as_stock("read3", false, 3, false);
	transfer_as_stock("write1", true, 1, false);
	transfer_as_stock("write3", true, 3, false);
	br.n_log = 0;
	hal_mmci_power_off(false);
	same_as_stock("sleep", 0, false);

	/* After a failure the stock ends the operation, looks for the card and gives up; FW89 then stops
	 * the card and tries again. */
	CHECK_INT(sd_probe(), 0);
	br.mute = true;
	transfer_as_stock("read-mute", false, 1, true);
	br.mute = false;
	CHECK_INT(sd_probe(), 0);
	br.hang = true;
	transfer_as_stock("write-hang", true, 1, true);
	br.hang = false;
	CHECK_INT(sd_probe(), 0);
	br.wcrc_block = 1;
	transfer_as_stock("write-crc", true, 3, false);
	CHECK_INT(sd_probe(), 0);
	br.rcrc_block = 2;
	transfer_as_stock("read-crc", false, 3, false);
	br.dead = true;
	transfer_as_stock("silent", true, 1, true);
	br.dead = false;
	CHECK_INT(sd_probe(), 0);
	card.present = false;
	transfer_as_stock("removed", true, 1, true);
	card.cmd1_busy = 4;
	br.busy_us = BUSY_US;
	healthy();
}

/* --- FW89's own ------------------------------------------------------------------------------- */

/* storaged's wait: a change of the slot or a card lost in a transfer. */
static bool slot_event(int timeout_ms) {
	bool event = sd_wait_event(timeout_ms);

	sd_take_lost();
	return event;
}

static void test_insert_and_read(void) {
	uint8_t *buf = malloc(40 * 512);
	uint8_t want[512];
	struct sd_info info;

	bridge_reset();
	card.present = false;
	CHECK_INT(sd_probe(), -ENODEV);
	slot_event(500);
	CHECK(!slot_event(1000));
	slot(true);
	CHECK(slot_event(2000));
	CHECK_INT(sd_probe(), 0);
	sd_get_info(&info);
	CHECK(info.present && info.mmc && !info.high_capacity);
	CHECK_INT(info.rca, 1);
	CHECK_INT(info.csd.blocks, BLOCKS);
	/* 20 MHz cards take the divider's fastest setting (fact 30). */
	CHECK_INT(info.clock_hz, fw89_board()->card_bridge->clock_khz * 250u);
	CHECK_INT(br.clock_fields[3], 1);
	CHECK(card.cmd1_count >= 5);

	CHECK_INT(sd_read(7, buf, 1), 0);
	pattern(7, want);
	CHECK(memcmp(buf, want, 512) == 0);
	CHECK_INT(sd_read(100, buf, 40), 0);
	for (unsigned int b = 0; b < 40; b++) {
		pattern(100 + b, want);
		CHECK(memcmp(buf + 512 * b, want, 512) == 0);
	}
	healthy();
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

/* Every block of a write that reported success is on the card, whatever went wrong on the way. */
static void check_written(uint32_t lba, const uint8_t *buf, unsigned int blocks) {
	uint8_t back[512];

	for (unsigned int b = 0; b < blocks; b++) {
		card_block(lba + b, back);
		CHECK(memcmp(back, buf + 512 * b, 512) == 0);
	}
}

/* A CRC error in any block, the last too, which the stock doesn't look at: written again. */
static void test_write_errors(void) {
	static uint8_t buf[8 * 512];

	for (unsigned int n = 1; n <= 8; n++) {
		for (unsigned int bad = 0; bad < n; bad++) {
			for (unsigned int i = 0; i < sizeof(buf); i++)
				buf[i] = (uint8_t)(i * 13 + n * 8 + bad);
			card.n_store = 0;
			br.wcrc_block = bad + 1;
			CHECK_INT(sd_write(400, buf, n), 0);
			check_written(400, buf, n);
		}
	}
	/* A block that never ends: the write fails, within the tries' time-outs. */
	uint64_t t0 = now_us;
	br.hang = true;
	CHECK(sd_write(500, buf, 2) < 0);
	CHECK(now_us - t0 < 20000000u);
	br.hang = false;
	CHECK_INT(sd_probe(), 0);
	healthy();
}

/* The card leaves after any block of a write or a read: an error, never a success, and the loss is
 * an event for storaged. */
static void test_remove_in_transfer(void) {
	static uint8_t buf[8 * 512];

	for (unsigned int write = 0; write < 2; write++) {
		for (int after = 0; after < 7; after++) {
			slot(true);
			CHECK_INT(sd_probe(), 0);
			card.n_store = 0;
			br.remove_after = after;
			CHECK((write ? sd_write(600, buf, 8) : sd_read(600, buf, 8)) < 0);
			CHECK_INT(card.n_store, write ? after + 1 : 0);
			CHECK(slot_event(2000));
			CHECK(!sd_alive());
			CHECK(sd_write(600, buf, 1) < 0);
			CHECK_INT(card.n_store, write ? after + 1 : 0);
			br.remove_after = -1;
		}
	}
	slot(true);
	CHECK_INT(sd_probe(), 0);
	healthy();
}

static void test_remove(void) {
	uint8_t buf[512];

	slot(false);
	CHECK(slot_event(2000));
	CHECK(!sd_alive());
	CHECK(sd_read(0, buf, 1) < 0);
	sd_release();
	healthy();
}

/* Unused for 5 s the bridge sleeps; the next access starts the card again, and only the same card. */
static void test_sleep(void) {
	uint8_t buf[512], want[512];
	struct sd_info before, after;

	bridge_reset();
	slot(true);
	slot_event(500);
	CHECK_INT(sd_probe(), 0);
	sd_get_info(&before);
	CHECK(!slot_event(3000));
	CHECK(hal_bridge_awake());
	CHECK(!slot_event(4000));
	CHECK(!hal_bridge_awake());
	healthy();
	CHECK_INT(sd_read(5, buf, 1), 0);
	pattern(5, want);
	CHECK(memcmp(buf, want, 512) == 0);
	sd_get_info(&after);
	CHECK_INT(after.generation, before.generation);
	CHECK(!slot_event(1000));

	/* Taken out asleep: the interrupt line tells, and nothing is sent to an empty slot. */
	CHECK(!slot_event(6000));
	slot(false);
	CHECK(slot_event(2000));
	CHECK(!sd_alive());
	CHECK(sd_write(5, buf, 1) < 0);
	CHECK_INT(sd_probe(), -ENODEV);
	slot(true);
	CHECK(slot_event(2000));
	CHECK_INT(sd_probe(), 0);

	/* Out and in again within the sleep: maybe changed in a computer, so not written to. */
	CHECK(!slot_event(6000));
	slot(false);
	slot(true);
	card.n_store = 0;
	CHECK(sd_write(5, buf, 1) < 0);
	CHECK_INT(card.n_store, 0);
	CHECK(slot_event(2000));
	CHECK_INT(sd_probe(), 0);

	/* Another card although the line said nothing. */
	CHECK(!slot_event(6000));
	card.cid = 0x33;
	CHECK(sd_write(5, buf, 1) < 0);
	CHECK_INT(card.n_store, 0);
	card.cid = 0x15;
	CHECK_INT(sd_probe(), 0);
	healthy();
}

/* The bridge stays awake and the detect is polled. */
static void check_polled(void) {
	uint8_t buf[512];

	CHECK(!slot_event(7000));
	CHECK(hal_bridge_awake());
	CHECK(!hal_mmci_powered());
	CHECK_INT(sd_read(5, buf, 1), 0);
	CHECK(!slot_event(7000));
	slot(false);
	CHECK(slot_event(2000));
	CHECK(!sd_alive());
	CHECK_INT(sd_probe(), -ENODEV);
	slot(true);
	CHECK(slot_event(2000));
	CHECK_INT(sd_probe(), 0);
	healthy();
}

/* A phone whose interrupt line does nothing: found with the first commands. */
static void test_dead_line(void) {
	bridge_reset();
	br.line_dead = true;
	slot(true);
	dead_line_logs = 0;
	CHECK_INT(sd_probe(), 0);
	CHECK_INT(dead_line_logs, 1);
	check_polled();
}

/* One that calls a sleeping bridge without a change: not believed for ever. */
static void test_stuck_line(void) {
	unsigned int calls = 0;

	bridge_reset();
	slot(true);
	slot_event(500);
	CHECK_INT(sd_probe(), 0);
	dead_line_logs = 0;
	br.line_stuck = true;
	while (calls < 10 && slot_event(7000)) {
		calls++;
		CHECK_INT(sd_probe(), 0);
	}
	CHECK(calls >= 2 && calls <= 4);
	CHECK_INT(dead_line_logs, 1);
	check_polled();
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

static void probe_as_owner_phone(void) {
	struct sd_info info;

	card.present = true;
	card.state = IDLE;
	br.hw_status = true;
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
	card.cmd3_flags = 0x00800000; /* S66 RS-MMC CMD3 reply 00800500 */
	unsigned before = br.sent[13];
	CHECK_INT(sd_probe(), 0);
	CHECK(br.sent[13] >= before + 2); /* extra confirmation before reading the CSD */
	card.cmd13_flags = card.cmd3_flags;
	CHECK_INT(sd_probe(), -EIO);
	card.cmd13_flags = 0;
	card.cmd3_flags |= 1u << 22;
	CHECK_INT(sd_probe(), -EIO);
	card.cmd3_flags = 0;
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

	probe_as_owner_phone();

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
	/* The stock's MMC sequence always comes first, then again for sector mode, SD last. */
	CHECK_INT(br.sent[0], sd_path ? 5 : kind == MMC_SECTOR ? 4 : 2);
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

int main(int argc, char **argv) {
	phone = argc > 1 ? argv[1] : "s66";
	for (unsigned int i = 0; i < FW89_IMAGE_BOARDS; i++)
		if (strcmp(fw89_boards[i].name, phone) == 0)
			fw89_board_set(&fw89_boards[i]);
	CHECK(fw89_board() && fw89_board()->card_bridge);
	test_helpers();
	CHECK_INT(sd_init(), 0);
	quiet = true;
	if (argc > 2) {
		test_dead_line();
		return check_result("sd_s66 dead line");
	}
	test_no_bridge();
	test_wrong_identity();
	br.n_log = 0;
	test_no_card();
	same_as_stock("wake1", 0, true);
	test_unclocked();
	test_sequences();
	test_insert_and_read();
	test_write();
	test_write_errors();
	test_remove_in_transfer();
	test_owner_log();
	test_card_kinds();
	test_sleep();
	test_stuck_line();
	test_remove();
	test_dead_card();
	return check_result("sd_s66");
}
