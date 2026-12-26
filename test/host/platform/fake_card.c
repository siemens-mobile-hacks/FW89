/* SPDX-License-Identifier: MIT */
/* The scripted card of fake_card.h, implementing hal/mmci.h and the hal/os.h calls of platform/sd.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <hal/mmci.h>
#include <hal/os.h>

#include "fake_card.h"

struct fc_state fc;

enum {
	IDLE,
	READY,
	IDENT,
	STBY,
	TRAN,
	DATA,
	RCV,
	PRG,
	DIS,
	INA = 15
};

#define R1_OUT_OF_RANGE (1u << 31)
#define R1_ADDRESS      (1u << 30)
#define R1_BLOCK_LEN    (1u << 29)
#define R1_READY        (1u << 8)
#define R1_APP          (1u << 5)
#define OCR_BUSY        (1u << 31)
#define OCR_HCS         (1u << 30)
#define SD_RCA          0x4567u
#define ID_MAX_HZ       400000u

static uint64_t now_us;

static struct {
	unsigned int state;
	bool app;
	unsigned int busy_left;
	uint64_t ready_us;   /* the end of init_ms */
	uint64_t program_us; /* the end of program_ms */
	uint16_t rca;
	uint32_t blocklen;
	bool program_error;
	bool multi_open; /* CMD18 or CMD25 waiting for CMD12 */
	bool read_to_end; /* the open transfer is a CMD18 up to the last block */
	bool powered;
	bool running; /* the controller's clocks */
	uint32_t clock_hz;
} card;

static struct stored {
	uint32_t lba;
	uint8_t data[512];
} *store;
static size_t n_store;

static void violation(const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	fprintf(stderr, "fake_card: host violation: ");
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
	fc.violations++;
}

void fc_insert(const struct fc_spec *spec) {
	free(store);
	store = NULL;
	n_store = 0;
	memset(&card, 0, sizeof(card));
	fc.present = spec != NULL;
	if (spec)
		fc.spec = *spec;
	fc_clear_log();
}

void fc_clear_log(void) {
	fc.n_log = 0;
	fc.violations = 0;
	fc.max_data_clock = 0;
	fc.max_id_clock = 0;
	fc.blocks_written = 0;
}

void fc_pattern(uint32_t lba, uint8_t out[512]) {
	for (unsigned int i = 0; i < 512; i++)
		out[i] = (uint8_t)((lba * 2654435761u + i * 40503u) >> 13);
}

void fc_block(uint32_t lba, uint8_t out[512]) {
	for (size_t i = 0; i < n_store; i++) {
		if (store[i].lba == lba) {
			memcpy(out, store[i].data, 512);
			return;
		}
	}
	fc_pattern(lba, out);
}

static void put_block(uint32_t lba, const uint8_t *data) {
	for (size_t i = 0; i < n_store; i++) {
		if (store[i].lba == lba) {
			memcpy(store[i].data, data, 512);
			return;
		}
	}
	store = realloc(store, (n_store + 1) * sizeof(*store));
	store[n_store].lba = lba;
	memcpy(store[n_store].data, data, 512);
	n_store++;
}

unsigned int fc_count(unsigned int index, bool app) {
	unsigned int n = 0;

	for (unsigned int i = 0; i < fc.n_log; i++)
		n += fc.log[i].index == index && fc.log[i].app == app;
	return n;
}

uint32_t fc_arg(unsigned int index, bool app) {
	for (unsigned int i = 0; i < fc.n_log; i++)
		if (fc.log[i].index == index && fc.log[i].app == app)
			return fc.log[i].arg;
	return 0xDEADBEEFu;
}

static void set(uint32_t r[4], unsigned int lsb, unsigned int width, uint32_t v) {
	for (unsigned int i = 0; i < width; i++) {
		unsigned int b = lsb + i;
		uint32_t m = 1u << (b % 32);
		r[3 - b / 32] = (v >> i) & 1u ? r[3 - b / 32] | m : r[3 - b / 32] & ~m;
	}
}

static void cid(uint32_t r[4]) {
	memset(r, 0, 16);
	if (fc.spec.kind == FC_MMC) {
		static const char pnm[] = "RSMMC1";
		set(r, 120, 8, 0x15);
		set(r, 104, 8, 0x01);
		for (unsigned int i = 0; i < 6; i++)
			set(r, 96 - 8 * i, 8, (uint8_t)pnm[i]);
		set(r, 48, 8, 0x10);
		set(r, 16, 32, 0xCAFE0001u);
		set(r, 12, 4, 7);
		set(r, 8, 4, 9); /* 2006 */
	} else {
		static const char pnm[] = "SD01G";
		set(r, 120, 8, 0x03);
		set(r, 112, 8, 'S');
		set(r, 104, 8, 'D');
		for (unsigned int i = 0; i < 5; i++)
			set(r, 96 - 8 * i, 8, (uint8_t)pnm[i]);
	}
	set(r, 0, 1, 1);
}

static void csd(uint32_t r[4]) {
	const struct fc_spec *s = &fc.spec;

	memset(r, 0, 16);
	set(r, 126, 2, s->structure);
	set(r, 96, 8, s->tran_speed);
	set(r, 84, 12, 0x5B5);
	if (s->kind == FC_SDHC) {
		set(r, 80, 4, 9);
		set(r, 48, 22, s->blocks / 1024u - 1u);
	} else if (s->kind == FC_MMC && s->sector) {
		set(r, 122, 4, s->spec_vers);
		set(r, 80, 4, 9);
		set(r, 62, 12, 0xFFF);
		set(r, 47, 3, 7);
	} else {
		if (s->kind == FC_MMC)
			set(r, 122, 4, s->spec_vers);
		unsigned int rbl = s->read_bl_len ? s->read_bl_len : 9;
		set(r, 80, 4, rbl);
		set(r, 62, 12, (s->blocks >> (7 + 2 + rbl - 9)) - 1u);
		set(r, 47, 3, 7);
	}
	set(r, 12, 1, s->tmp_write_protect);
	set(r, 0, 1, 1);
}

static uint32_t r1(unsigned int state) {
	return (uint32_t)state << 9 | R1_READY | (card.app ? R1_APP : 0);
}

static void log_cmd(unsigned int index, uint32_t arg) {
	if (!card.running)
		violation("CMD%u with the clocks stopped", index);
	if (fc.n_log < FC_LOG_MAX)
		fc.log[fc.n_log++] = (struct fc_cmd){(uint8_t)index, card.app, arg, card.clock_hz};
	if (card.state == TRAN || card.state == DATA || card.state == RCV) {
		if (card.clock_hz > fc.max_data_clock)
			fc.max_data_clock = card.clock_hz;
	} else if (card.clock_hz > fc.max_id_clock) {
		fc.max_id_clock = card.clock_hz;
	}
	if (index == 6)
		violation("CMD6 (switch) sent");
	if (card.multi_open && index != 12)
		violation("CMD%u while a multiple-block transfer is open", index);
	if (card.state != TRAN && card.state != DATA && card.state != RCV && card.clock_hz > ID_MAX_HZ)
		violation("CMD%u at %lu Hz before the card was selected", index,
		        (unsigned long)card.clock_hz);
}

static bool rca_ok(uint32_t arg) {
	return (arg >> 16) == card.rca && card.rca != 0;
}

static void go_idle(void) {
	card.state = IDLE;
	card.app = false;
	card.rca = 0;
	card.multi_open = false;
	card.busy_left = fc.spec.busy;
	card.ready_us = now_us + fc.spec.init_ms * 1000u;
	card.program_us = 0;
	card.blocklen = fc.spec.sector ? 512u : 1u << (fc.spec.read_bl_len ? fc.spec.read_bl_len : 9);
}

static uint32_t ocr_ready(void) {
	return fc.spec.voltage | OCR_BUSY | (fc.spec.sector ? OCR_HCS : 0);
}

/* The response, or -ETIMEDOUT for none (an illegal command, a card that isn't there). */
static int command(unsigned int index, uint32_t arg, uint32_t r[4]) {
	bool app = card.app;
	bool mmc = fc.spec.kind == FC_MMC;

	log_cmd(index, arg);
	card.app = false;
	if (!fc.present || !card.powered || card.state == INA)
		return -ETIMEDOUT;
	if (index == 0) {
		go_idle();
		return 0;
	}
	if (app && index == 41 && !mmc) {
		if (card.state != IDLE && card.state != READY)
			return -ETIMEDOUT;
		r[0] = fc.spec.voltage;
		if ((arg & 0x00FFFF00u) == 0)
			return 0; /* inquiry */
		if ((arg & fc.spec.voltage) == 0) {
			card.state = INA;
			return -ETIMEDOUT;
		}
		bool hcs_missing = fc.spec.kind == FC_SDHC && !(arg & OCR_HCS);
		if (fc.spec.never_ready || hcs_missing || card.busy_left || now_us < card.ready_us) {
			if (card.busy_left)
				card.busy_left--;
			return 0;
		}
		r[0] = ocr_ready();
		card.state = READY;
		return 0;
	}
	switch (index) {
		case 1:
			if (!mmc || (card.state != IDLE && card.state != READY))
				return -ETIMEDOUT;
			r[0] = fc.spec.voltage;
			if (arg == 0)
				return 0;
			if ((arg & fc.spec.voltage) == 0) {
				card.state = INA;
				return -ETIMEDOUT;
			}
			if (fc.spec.never_ready || card.busy_left || now_us < card.ready_us) {
				if (card.busy_left)
					card.busy_left--;
				return 0;
			}
			r[0] = ocr_ready();
			card.state = READY;
			return 0;
		case 2:
			if (card.state != READY)
				return -ETIMEDOUT;
			cid(r);
			card.state = IDENT;
			return 0;
		case 3:
			if (card.state != IDENT && card.state != STBY)
				return -ETIMEDOUT;
			if (mmc) {
				if ((arg >> 16) == 0) {
					violation("MMC CMD3 with RCA 0");
					return -ETIMEDOUT;
				}
				r[0] = r1(card.state);
				card.rca = (uint16_t)(arg >> 16);
			} else {
				card.rca = SD_RCA;
				r[0] = (uint32_t)SD_RCA << 16 | (uint32_t)card.state << 9 | R1_READY;
			}
			card.state = STBY;
			return 0;
		case 7:
			if (!rca_ok(arg)) {
				if (card.state == TRAN)
					card.state = STBY;
				return -ETIMEDOUT;
			}
			if (card.state != STBY)
				return -ETIMEDOUT;
			r[0] = r1(card.state);
			card.state = TRAN;
			return 0;
		case 8:
			if (mmc) {
				/* SEND_EXT_CSD, illegal (and ignored) in the idle state: the host's SD 2.0 probe */
				if (card.state != IDLE)
					violation("CMD8 to an MMC card in state %u without a data phase", card.state);
				return -ETIMEDOUT;
			}
			if (fc.spec.kind != FC_SDHC || card.state != IDLE)
				return -ETIMEDOUT;
			r[0] = arg & 0xFFFu;
			return 0;
		case 9:
			if (card.state != STBY || !rca_ok(arg))
				return -ETIMEDOUT;
			csd(r);
			return 0;
		case 12:
			if (!card.multi_open)
				return -ETIMEDOUT;
			card.multi_open = false;
			card.state = TRAN;
			r[0] = r1(DATA) | fc.spec.stop_errors;
			if (card.read_to_end && fc.spec.stop_out_of_range)
				r[0] |= R1_OUT_OF_RANGE;
			card.read_to_end = false;
			if (card.program_error) {
				r[0] |= 1u << 19;
				card.program_error = false;
			}
			return 0;
		case 13:
			if (!rca_ok(arg))
				return -ETIMEDOUT;
			r[0] = r1(card.state);
			if (now_us < card.program_us)
				r[0] = PRG << 9;
			if (card.program_error) {
				/* ERROR is cleared by this status read, before READY_FOR_DATA. */
				r[0] = (PRG << 9) | (1u << 19);
				card.program_error = false;
			}
			return 0;
		case 16:
			if (card.state != TRAN)
				return -ETIMEDOUT;
			r[0] = r1(card.state) | (arg != 512 ? R1_BLOCK_LEN : 0);
			if (arg == 512)
				card.blocklen = 512;
			return 0;
		case 55:
			if (mmc)
				return -ETIMEDOUT;
			r[0] = r1(card.state) | R1_APP;
			card.app = true;
			return 0;
		default:
			return -ETIMEDOUT;
	}
}

/* Checks a data command's address; returns the first block or sets *status's error bits. */
static uint32_t data_lba(uint32_t arg, unsigned int blocks, uint32_t *status) {
	uint32_t lba = arg;

	if (!fc.spec.sector) {
		if (card.blocklen != 512)
			*status |= R1_BLOCK_LEN;
		if (arg % 512u)
			*status |= R1_ADDRESS;
		lba = arg / 512u;
	}
	if (lba >= fc.spec.blocks || blocks > fc.spec.blocks - lba)
		*status |= R1_OUT_OF_RANGE;
	return lba;
}

static int data_cmd(
        bool write, unsigned int index, uint32_t arg, unsigned int blocks, uint32_t *status) {
	log_cmd(index, arg);
	card.app = false;
	if (!fc.present || !card.powered || card.state != TRAN)
		return -ETIMEDOUT;
	if (now_us < card.program_us) {
		violation("CMD%u while the card programs", index);
		return -ETIMEDOUT;
	}
	*status = r1(card.state);
	if (blocks < 1 || blocks > HAL_MMCI_MAX_BLOCKS) {
		violation("CMD%u with %u blocks", index, blocks);
		return -EINVAL;
	}
	if ((index == 17 || index == 24) && blocks != 1)
		violation("CMD%u with %u blocks", index, blocks);
	if (write ? (index != 24 && index != 25) : (index != 17 && index != 18 && index != 8))
		violation("data command CMD%u in the %s direction", index, write ? "write" : "read");
	return 0;
}

void hal_mmci_run(bool on) {
	if (card.powered)
		card.running = on;
}

bool fc_running(void) {
	return card.running;
}

void hal_mmci_power_on(void) {
	card.running = true;
	card.powered = true;
	card.clock_hz = HAL_MMCI_MCLK_HZ / (2u * (0x77u + 1u));
	card.state = IDLE;
	go_idle();
}

void hal_mmci_power_off(bool keep_vcc) {
	(void)keep_vcc;
	if (!card.running)
		violation("power off with the clocks stopped");
	card.powered = card.running = false;
	card.clock_hz = 0;
	card.state = IDLE;
}

bool hal_mmci_powered(void) {
	return card.powered;
}

int hal_mmci_init(void) {
	return 0;
}

static uint32_t mclk_hz = HAL_MMCI_MCLK_HZ;

uint32_t hal_mmci_usb_clock(bool on, uint32_t hz) {
	mclk_hz = on ? HAL_MMCI_MCLK_HZ / 2 : HAL_MMCI_MCLK_HZ;
	return hz ? hal_mmci_set_clock(hz) : 0;
}

uint32_t hal_mmci_set_clock(uint32_t hz) {
	if (!card.running)
		violation("clock set with the clocks stopped");
	if (hz >= mclk_hz) {
		card.clock_hz = mclk_hz;
		return card.clock_hz;
	}
	if (hz == 0)
		hz = 1;
	uint32_t div = (mclk_hz + 2u * hz - 1u) / (2u * hz);
	div = div == 0 ? 0 : div - 1u;
	if (div > 0xFFu)
		div = 0xFFu;
	card.clock_hz = mclk_hz / (2u * (div + 1u));
	return card.clock_hz;
}

int hal_mmci_cmd(unsigned int index, uint32_t arg, enum hal_mmci_resp type, uint32_t resp[4]) {
	uint32_t r[4] = {0};
	int ret = command(index, arg, r);

	if (index >= 17 && index <= 25 && index != 23)
		violation("data command CMD%u through hal_mmci_cmd", index);
	if (resp)
		memcpy(resp, r, type == HAL_MMCI_RESP_LONG ? 16 : 4);
	return ret;
}

int hal_mmci_read(unsigned int index, uint32_t arg, void *buf, unsigned int blocks, uint32_t *r1p) {
	uint32_t status = 0;
	int ret = data_cmd(false, index, arg, blocks, &status);

	if (r1p)
		*r1p = status;
	if (ret < 0)
		return ret;
	if (index == 8) {
		if (fc.spec.kind != FC_MMC || fc.spec.spec_vers < 4) {
			violation("EXT_CSD read from a card without one");
			return -ETIMEDOUT;
		}
		uint8_t *ext = buf;
		memset(ext, 0, 512);
		ext[192] = 5; /* EXT_CSD_REV 1.5, MMC 4.41 */
		ext[196] = 0x03;
		uint32_t sec = fc.spec.sector ? fc.spec.blocks : 0;
		for (unsigned int i = 0; i < 4; i++)
			ext[212 + i] = (uint8_t)(sec >> (8 * i));
		return 0;
	}
	uint32_t lba = data_lba(arg, blocks, &status);
	if (r1p)
		*r1p = status;
	if (status & (R1_OUT_OF_RANGE | R1_ADDRESS | R1_BLOCK_LEN))
		return -ETIMEDOUT; /* no data comes */
	for (unsigned int i = 0; i < blocks; i++)
		fc_block(lba + i, (uint8_t *)buf + 512u * i);
	card.multi_open = index == 18;
	card.read_to_end = index == 18 && lba + blocks == fc.spec.blocks;
	if (card.clock_hz == mclk_hz) {
		if (fc.spec.fail_fast_read)
			return -EILSEQ;
		if (fc.spec.corrupt_fast_read)
			((uint8_t *)buf)[511] ^= 1;
	}
	return 0;
}

int hal_mmci_write(
        unsigned int index, uint32_t arg, const void *buf, unsigned int blocks, uint32_t *r1p) {
	if (!hal_dma_reachable(buf, blocks * HAL_MMCI_BLOCK))
		violation("DMA from paged memory");
	uint32_t status = 0;
	int ret = data_cmd(true, index, arg, blocks, &status);

	if (r1p)
		*r1p = status;
	if (ret < 0)
		return ret;
	uint32_t lba = data_lba(arg, blocks, &status);
	if (r1p)
		*r1p = status;
	if (status & (R1_OUT_OF_RANGE | R1_ADDRESS | R1_BLOCK_LEN))
		return -ETIMEDOUT;
	card.multi_open = index == 25;
	if (fc.spec.fail_program) {
		card.program_error = true;
		return 0;
	}
	if (fc.spec.tmp_write_protect)
		violation("write to a write-protected card");
	for (unsigned int i = 0; i < blocks; i++)
		put_block(lba + i, (const uint8_t *)buf + 512u * i);
	fc.blocks_written += blocks;
	card.program_us = now_us + fc.spec.program_ms * 1000u;
	return 0;
}

bool hal_mmci_cd_level(void) {
	return !fc.present;
}

void hal_mmci_ignore_cd(bool on) {
	(void)on;
}

unsigned int hal_mmci_pins(uint16_t *regs, uint16_t *values, unsigned int max) {
	(void)regs;
	(void)values;
	(void)max;
	return 0;
}

int hal_mmci_cd_attach(hal_mmci_cd_handler_t handler, void *arg) {
	(void)handler;
	(void)arg;
	return 0;
}

void hal_mmci_cd_enable(bool on) {
	(void)on;
}

void hal_mmci_get_stats(struct hal_mmci_stats *stats) {
	memset(stats, 0, sizeof(*stats));
}

/* hal/os.h: one thread, virtual time that moves with every look at the clock and every sleep. */
uint64_t hal_time_us(void) {
	return now_us += 50;
}

void hal_msleep(uint32_t ms) {
	now_us += (uint64_t)ms * 1000u;
}

void hal_udelay(uint32_t us) {
	now_us += us;
}

static struct {
	void (*fn)(void *arg);
	void *arg;
	uint64_t due_us;
	bool set;
} timer;

void hal_timer_init(hal_timer_t *t, void (*fn)(void *arg), void *arg) {
	(void)t;
	timer.fn = fn;
	timer.arg = arg;
}

void hal_timer_start(hal_timer_t *t, uint32_t ms) {
	(void)t;
	timer.due_us = now_us + (uint64_t)ms * 1000u;
	timer.set = true;
}

void hal_timer_stop(hal_timer_t *t) {
	(void)t;
	timer.set = false;
}

bool fc_timer(void) {
	if (!timer.set)
		return false;
	if (now_us >= timer.due_us) {
		timer.set = false;
		timer.fn(timer.arg);
	}
	return true;
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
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

/* Tests mark a buffer as paged memory (hal_dma_reachable, D89) by putting it here. */
const void *fake_paged_start;
size_t fake_paged_len;

bool hal_dma_reachable(const void *addr, size_t len) {
	uintptr_t p = (uintptr_t)addr, s = (uintptr_t)fake_paged_start;

	return !s || p + len <= s || p >= s + fake_paged_len;
}

char fc_log_text[4096];

void hal_vlog(enum hal_log_level level, const char *fmt, va_list ap) {
	char line[256];
	size_t n = strlen(fc_log_text);

	(void)level;
	vsnprintf(line, sizeof(line), fmt, ap);
	fprintf(stderr, "%s\n", line);
	if (n + strlen(line) + 2 < sizeof(fc_log_text))
		snprintf(fc_log_text + n, sizeof(fc_log_text) - n, "%s\n", line);
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	hal_vlog(level, fmt, ap);
	va_end(ap);
}
