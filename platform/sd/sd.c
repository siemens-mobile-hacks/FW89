/* SPDX-License-Identifier: MIT */
/*
 * The SD and MMC protocols on hal/mmci (doc/hw/mmci.md, "Sequence"): identification at 200 kHz
 * with the stock's 2.8-3.0 V window, SD plus CMD8 and SDHC, MMC as the stock does it plus sector
 * mode; the 1-bit bus at up to 24 MHz for SD and 12 MHz for MMC; up to HAL_MMCI_MAX_BLOCKS
 * per command, three attempts per transfer, and presence by probing (D25).
 */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <hal/mmci.h>
#include <hal/os.h>
#include <platform/sd.h>

#define ID_HZ        200000u     /* the stock's identification clock (fact 6) */
#define DIVIDED_HZ   (HAL_MMCI_MCLK_HZ / 2u) /* stock transfer clock */
#define OCR_WINDOW   0x00030000u /* 2.8-3.0 V, as the stock asks (fact 15) */
#define OCR_HCS      (1u << 30)  /* SD: high capacity; MMC: sector mode (access mode 10b) */
#define OCR_ACCESS   (3u << 29)
#define OCR_BUSY     (1u << 31)
#define MMC_RCA      1u     /* the stock's (doc/hw/mmci.md fact 22) */
#define CMD8_ARG     0x1AAu /* 2.7-3.6 V, check pattern 0xAA */
#define S66_OCR      0x00FF8000u /* 2.7-3.6 V (doc/hw/sgold-s66-card.md fact 32) */
#define S66_CMD1_MAX 50u
#define S66_CMD1_MS  10u
/* The stock's (doc/hw/mmci.md fact 28): to leave the idle state, and to program a write. */
#define INIT_MS      5000u
#define BUSY_MS      5000u
#define STATE_MS     1000u /* in another state than TRAN without programming */
#define SPIN_MS      5u    /* polls without a pause */
#define DEBOUNCE_MS  100u
#define DEBOUNCE_MAX 20u
#define CD_POLL_MS   500u
#define SLEEP_MS     4998u /* the SGOLD stocks' 1083 ticks without an access (sgold-s66-card.md fact 61) */
#define ATTEMPTS     3u
#define OFF_MS       10u
#define IDLE_MS      100u
#define LOG_WINDOW_S 10u /* error lines: at most LOG_BURST per window, then a count */
#define LOG_BURST    8u

#define R1_OUT_OF_RANGE (1u << 31)
#define R1_READY        (1u << 8)
#define R1_COM_CRC_ERROR (1u << 23)
#define R1_STATE(r)     (((r) >> 9) & 0xFu)
#define STATE_IDENT 2u
#define STATE_STBY  3u
#define STATE_TRAN  4u
#define STATE_PRG   7u
/* OUT_OF_RANGE, ADDRESS_ERROR, BLOCK_LEN_ERROR, WP_VIOLATION, LOCK_UNLOCK_FAILED, CARD_ECC_FAILED,
 * CC_ERROR, ERROR: errors of the command just answered. */
#define R1_ERRORS 0xE5380000u
/* An MMC-only slot takes the stock's test: any of the top 16 bits (sgold-s66-card.md fact 56). */
#define R1_ERRORS_MMC 0xFFFF0000u

#define KEEP_VCC (fw89_board()->has_card && fw89_board()->card_cd_needs_power)

static hal_mutex_t lock;
static hal_sem_t cd_sem;
static bool initialized;
static uint8_t *bounce;
static struct sd_info info;
static bool refuse_writes;
static struct sd_stats stats;
static volatile uint32_t cd_edges;
/* A host without a detect interrupt (hal_mmci_cd_attach: -ENOSYS) is polled. */
static bool cd_polled;
/* The card stopped answering during a transfer: an event for sd_wait_event (sd_take_lost). */
static volatile bool lost;
/* sd_inject_silence: commands of a transfer or CMD13 that time out without reaching the card. */
static volatile unsigned int silence;
static uint64_t log_window_us;
static unsigned int log_lines, log_dropped;

/* One console line per error, at most LOG_BURST per LOG_WINDOW_S seconds. */
__attribute__((format(printf, 1, 2))) static void sd_warn(const char *fmt, ...) {
	uint64_t now = hal_time_us();
	va_list ap;

	if (now - log_window_us >= LOG_WINDOW_S * 1000000ull) {
		if (log_dropped)
			hal_log(HAL_LOG_WARN, "sd: %u more error lines in %u s not shown", log_dropped,
			        LOG_WINDOW_S);
		log_window_us = now;
		log_lines = log_dropped = 0;
	}
	if (log_lines >= LOG_BURST) {
		log_dropped++;
		return;
	}
	log_lines++;
	va_start(ap, fmt);
	hal_vlog(HAL_LOG_WARN, fmt, ap);
	va_end(ap);
}

static uint32_t r1_errors(void) {
	return fw89_board()->card_mmc_only ? R1_ERRORS_MMC : R1_ERRORS;
}

#ifdef FW89_SGOLD_FULL
/*
 * The bridge's card controller has no clock to stop between operations. After SLEEP_MS without an
 * access the card's power goes and the bridge sleeps, as in the stock; the next access starts both
 * again and identifies the card anew (wake_card).
 */
static uint64_t last_use_us;
static bool changed; /* the detect changed: the card that slept is not trusted */

static volatile bool bus_in_use;

static void bus_init(void) {
}

static void bus_take(void) {
	hal_mutex_lock(&lock);
	bus_in_use = true;
}

static void bus_give(void) {
	last_use_us = hal_time_us();
	bus_in_use = false;
	hal_mutex_unlock(&lock);
}

static void sleep_when_idle(void) {
	hal_mutex_lock(&lock);
	if (hal_mmci_powered() && hal_time_us() - last_use_us >= SLEEP_MS * 1000u)
		hal_mmci_power_off(false);
	hal_mutex_unlock(&lock);
}

bool sd_busy(void) {
	return bus_in_use;
}
#else
static void sleep_when_idle(void) {
}

/* The controller's clocks stop IDLE_MS after the last operation. The stock stops them after each
 * command (doc/hw/mmci.md fact 1); the delay spares that during a file copy. */
static hal_timer_t idle_timer;
static bool bus_in_use, bus_stopped;

static void bus_idle(void *arg) {
	(void)arg;
	hal_irqstate_t s = hal_irq_save();
	if (!bus_in_use && !bus_stopped) {
		hal_mmci_run(false);
		bus_stopped = true;
	}
	hal_irq_restore(s);
}

static void bus_init(void) {
	hal_timer_init(&idle_timer, bus_idle, NULL);
}

/* The lock, with the controller running. */
static void bus_take(void) {
	hal_mutex_lock(&lock);
	hal_irqstate_t s = hal_irq_save();
	bus_in_use = true;
	hal_timer_stop(&idle_timer);
	bool start = bus_stopped;
	bus_stopped = false;
	hal_irq_restore(s);
	if (start)
		hal_mmci_run(true);
}

static void bus_give(void) {
	hal_irqstate_t s = hal_irq_save();
	bus_in_use = false;
	hal_irq_restore(s);
	if (hal_mmci_powered())
		hal_timer_start(&idle_timer, IDLE_MS);
	hal_mutex_unlock(&lock);
}
#endif

static void cd_isr(void *arg) {
	(void)arg;
	cd_edges++;
	hal_sem_post(&cd_sem);
}

int sd_init(void) {
	if (initialized)
		return 0;
	if (!fw89_board()->has_card)
		return -ENODEV; /* no slot (the S68): every probe finds no card */
	int ret = hal_mmci_init();
	if (ret < 0)
		return ret;
	if (!bounce) {
		bounce = hal_dma_alloc(HAL_MMCI_MAX_BLOCKS * HAL_MMCI_BLOCK);
		if (!bounce)
			return -ENOMEM;
		hal_mutex_init(&lock);
		hal_sem_init(&cd_sem, 0);
		bus_init();
	}
	ret = hal_mmci_cd_attach(cd_isr, NULL);
	cd_polled = ret == -ENOSYS;
	if (ret < 0 && !cd_polled)
		return ret;
	hal_mmci_cd_enable(true);
	initialized = true;
	return 0;
}

static int app_cmd(unsigned int index, uint32_t arg, enum hal_mmci_resp type, uint32_t r[4]) {
	int ret = hal_mmci_cmd(55, (uint32_t)info.rca << 16, HAL_MMCI_RESP_SHORT, r);

	return ret < 0 ? ret : hal_mmci_cmd(index, arg, type, r);
}

/* After CMD9: selects the card and moves the bus to the card's speed, at most DIVIDED_HZ. */
static int select_card(void) {
	uint32_t r[4];
	int ret = hal_mmci_cmd(7, (uint32_t)info.rca << 16, HAL_MMCI_RESP_SHORT, r);

	if (ret < 0)
		return ret;
	uint32_t hz = info.csd.tran_speed ? info.csd.tran_speed : ID_HZ;
	info.clock_hz = hal_mmci_set_clock(hz < DIVIDED_HZ ? hz : DIVIDED_HZ);
	return 0;
}

/* A card in sector mode: its capacity from EXT_CSD (CMD8, one 512-byte block), which exists from
 * MMC 4.2 on. */
static int mmc_sector_blocks(void) {
	if (info.csd.spec_vers < 4)
		return -EMEDIUMTYPE;
	uint32_t r1 = 0;
	int ret = hal_mmci_read(8, 0, bounce, 1, &r1);
	if (ret == 0 && (r1 & r1_errors()))
		ret = -EIO;
	if (ret < 0)
		return ret;
	info.csd.blocks = mmc_ext_csd_blocks(bounce);
	return info.csd.blocks ? 0 : -EMEDIUMTYPE;
}

/*
 * MMC, RS-MMC and MMCmobile (doc/hw/mmci.md facts 21-27): the stock's CMD0, CMD1 inquiry, CMD1
 * with the 2.8-3.0 V window until ready, CMD2, CMD3 with RCA 1, CMD9, CMD7. FW89 adds the
 * sector-mode bit to CMD1 and, for a card in sector mode, reads EXT_CSD for its capacity. No
 * CMD6: the bus stays 1-bit at the default timing.
 */
static int identify_mmc(void) {
	uint32_t r[4], raw[4];
	int ret;

	hal_mmci_cmd(0, 0, HAL_MMCI_RESP_NONE, NULL);
	ret = hal_mmci_cmd(1, 0, HAL_MMCI_RESP_SHORT_NOCRC, r);
	if (ret < 0)
		return ret == -ETIMEDOUT ? -ENODEV : ret;
	if ((r[0] & OCR_WINDOW) == 0)
		return -EMEDIUMTYPE;

	uint64_t start = hal_time_us();
	for (;;) {
		ret = hal_mmci_cmd(1, OCR_WINDOW | OCR_HCS, HAL_MMCI_RESP_SHORT_NOCRC, r);
		if (ret < 0)
			return ret;
		if (r[0] & OCR_BUSY)
			break;
		if (hal_time_us() - start > INIT_MS * 1000u)
			return -ETIMEDOUT;
		hal_msleep(10);
	}
	info.mmc = true;
	info.ocr = r[0];
	info.high_capacity = (info.ocr & OCR_ACCESS) == OCR_HCS;

	if ((ret = hal_mmci_cmd(2, 0, HAL_MMCI_RESP_LONG, raw)) < 0)
		return ret;
	mmc_parse_cid(raw, &info.cid);
	if ((ret = hal_mmci_cmd(3, MMC_RCA << 16, HAL_MMCI_RESP_SHORT, r)) < 0)
		return ret;
	if ((r[0] & r1_errors()) || R1_STATE(r[0]) != STATE_IDENT)
		return -EIO;
	info.rca = MMC_RCA;
	if ((ret = hal_mmci_cmd(9, (uint32_t)info.rca << 16, HAL_MMCI_RESP_LONG, raw)) < 0)
		return ret;
	if ((ret = mmc_parse_csd(raw, &info.csd)) < 0)
		return ret;
	if ((ret = select_card()) < 0)
		return ret;

	if (!info.high_capacity)
		return hal_mmci_cmd(16, SD_BLOCK, HAL_MMCI_RESP_SHORT, r);
	return mmc_sector_blocks();
}

static int r1_in(unsigned int index, uint32_t arg, unsigned int state) {
	uint32_t r[4];
	int ret = hal_mmci_cmd(index, arg, HAL_MMCI_RESP_SHORT, r);

	if (ret < 0)
		return ret;
	/* Some RS-MMCs report a latched CRC error on CMD3 (S66: 00800500).
	 * Confirm the assignment with a clean standby response at the new RCA. */
	if (index == 3 && R1_STATE(r[0]) == STATE_IDENT && (r[0] & r1_errors()) == R1_COM_CRC_ERROR) {
		hal_log(HAL_LOG_INFO, "sd: CMD3 CRC flag, checking RCA with CMD13");
		ret = hal_mmci_cmd(13, arg, HAL_MMCI_RESP_SHORT, r);
		if (ret < 0)
			return ret;
		state = STATE_STBY;
	}
	return (r[0] & r1_errors()) || R1_STATE(r[0]) != state ? -EIO : 0;
}

/*
 * A slot that takes MMC only, in the stock's order (doc/hw/sgold-s66-card.md fact 32): CMD0
 * twice, CMD1 with 2.7-3.6 V until ready, CMD2, CMD3 with RCA 1, CMD9 and the CSD's clock, CMD13
 * in standby, CMD7, CMD16. No CMD8 and no CMD55: an MMC card doesn't answer them. Not in the
 * stock: FW89 pauses between the CMD1 tries (D109), and a card that
 * reports sector mode in its OCR gets the sector-mode bit in the following CMD1s and block
 * addressing, its capacity from EXT_CSD. sector: that bit from the first CMD1 on. -ENODEV: CMD1 was
 * never answered.
 */
static int identify_stock_mmc(bool sector) {
	uint32_t r[4], raw[4];
	uint32_t arg = S66_OCR | (sector ? OCR_HCS : 0);
	unsigned int tries = 0;
	int ret;

	hal_mmci_cmd(0, 0, HAL_MMCI_RESP_NONE, NULL);
	hal_mmci_cmd(0, 0, HAL_MMCI_RESP_NONE, NULL);
	for (;;) {
		ret = hal_mmci_cmd(1, arg, HAL_MMCI_RESP_SHORT_NOCRC, r);
		if (ret == -ETIMEDOUT && tries == 0)
			return -ENODEV;
		if (ret < 0)
			return ret;
		if (r[0] & OCR_BUSY)
			break;
		if ((r[0] & OCR_ACCESS) == OCR_HCS)
			arg = S66_OCR | OCR_HCS;
		if (++tries >= S66_CMD1_MAX)
			return -ETIMEDOUT;
		hal_msleep(S66_CMD1_MS);
	}
	info.mmc = true;
	info.ocr = r[0];
	info.high_capacity = (info.ocr & OCR_ACCESS) == OCR_HCS;

	if ((ret = hal_mmci_cmd(2, 0, HAL_MMCI_RESP_LONG, raw)) < 0)
		return ret;
	mmc_parse_cid(raw, &info.cid);
	if ((ret = r1_in(3, MMC_RCA << 16, STATE_IDENT)) < 0)
		return ret;
	info.rca = MMC_RCA;
	if ((ret = hal_mmci_cmd(9, MMC_RCA << 16, HAL_MMCI_RESP_LONG, raw)) < 0)
		return ret;
	if ((ret = mmc_parse_csd(raw, &info.csd)) < 0)
		return ret;
	/* The card's own rate: the bridge's divider takes its nearest one (fact 30). */
	info.clock_hz = hal_mmci_set_clock(info.csd.tran_speed ? info.csd.tran_speed : ID_HZ);
	if ((ret = r1_in(13, MMC_RCA << 16, STATE_STBY)) < 0)
		return ret;
	if ((ret = r1_in(7, MMC_RCA << 16, STATE_STBY)) < 0)
		return ret;
	if ((ret = r1_in(16, SD_BLOCK, STATE_TRAN)) < 0)
		return ret;
	return info.high_capacity ? mmc_sector_blocks() : 0;
}

/* SD first; a card that answers neither CMD8 nor CMD55 is tried as MMC if with_mmc. */
static int identify_sd(bool with_mmc) {
	uint32_t r[4], raw[4];
	int ret;

	hal_mmci_cmd(0, 0, HAL_MMCI_RESP_NONE, NULL);

	ret = hal_mmci_cmd(8, CMD8_ARG, HAL_MMCI_RESP_SHORT, r);
	if (ret == 0) {
		if ((r[0] & 0xFFFu) != CMD8_ARG)
			return -EMEDIUMTYPE;
		info.v2 = true;
	} else if (ret != -ETIMEDOUT) {
		return -EIO;
	}

	uint64_t start = hal_time_us();
	for (;;) {
		ret = app_cmd(41, OCR_WINDOW | (info.v2 ? OCR_HCS : 0), HAL_MMCI_RESP_SHORT_NOCRC, r);
		/* An MMC card doesn't know CMD55 (nor CMD8); the stock takes that as "MMC" too. */
		if (ret == -ETIMEDOUT && !info.v2)
			return with_mmc ? identify_mmc() : -ENODEV;
		if (ret < 0)
			return ret == -ETIMEDOUT ? -ENODEV : ret;
		if (r[0] & OCR_BUSY)
			break;
		if (hal_time_us() - start > INIT_MS * 1000u)
			return -ETIMEDOUT;
		hal_msleep(10);
	}
	info.ocr = r[0];
	if ((info.ocr & OCR_WINDOW) == 0)
		return -EMEDIUMTYPE;
	info.high_capacity = info.v2 && (info.ocr & OCR_HCS);

	if ((ret = hal_mmci_cmd(2, 0, HAL_MMCI_RESP_LONG, raw)) < 0)
		return ret;
	sd_parse_cid(raw, &info.cid);
	if ((ret = hal_mmci_cmd(3, 0, HAL_MMCI_RESP_SHORT, r)) < 0)
		return ret;
	info.rca = (uint16_t)(r[0] >> 16);
	if ((ret = hal_mmci_cmd(9, (uint32_t)info.rca << 16, HAL_MMCI_RESP_LONG, raw)) < 0)
		return ret;
	if ((ret = sd_parse_csd(raw, &info.csd)) < 0)
		return ret;
	if ((info.csd.structure == 1) != info.high_capacity)
		return -EMEDIUMTYPE;
	if ((ret = select_card()) < 0)
		return ret;
	if (!info.high_capacity && (ret = hal_mmci_cmd(16, SD_BLOCK, HAL_MMCI_RESP_SHORT, r)) < 0)
		return ret;
	return 0;
}

/*
 * An MMC-only slot runs the stock's MMC sequence. Not in the stock (doc/hw/sgold-s66-card.md, FW89
 * driver): a card over 2 GB may fall silent at a CMD1 without the sector-mode bit until its power goes
 * (JESD84), so one that never answers is started again with the bit; after that an SD card (in an
 * adapter) is tried. sector: the card is known to need the bit.
 */
static int identify(bool sector) {
	memset(&info, 0, sizeof(info));
	hal_mmci_set_clock(ID_HZ);
	if (!fw89_board()->card_mmc_only)
		return identify_sd(true);
	int ret = identify_stock_mmc(sector);
	if (ret != -ENODEV || !hal_mmci_powered() || hal_mmci_cd_level())
		return ret;
	if (!sector) {
		hal_log(HAL_LOG_INFO, "sd: no answer to CMD1, again for a card over 2 GB");
		hal_mmci_power_off(false);
		hal_msleep(OFF_MS);
		hal_mmci_power_on();
		ret = identify_stock_mmc(true);
	}
	if (ret != -ENODEV)
		return ret;
	hal_log(HAL_LOG_INFO, "sd: no answer to CMD1, trying SD");
	memset(&info, 0, sizeof(info));
	return identify_sd(false);
}

static int transfer(bool write, bool quiet, uint32_t lba, uint8_t *buf, unsigned int n);

/* Compare sector zero at both clocks before allowing writes at MCLK (doc/hw/mmci.md). */
static int try_fast_clock(void) {
	int ret = transfer(false, false, 0, bounce, 1);
	if (ret < 0)
		return ret;

	info.clock_hz = hal_mmci_set_clock(HAL_MMCI_MCLK_HZ);
	ret = transfer(false, false, 0, bounce + SD_BLOCK, 1);
	if (ret == 0 && memcmp(bounce, bounce + SD_BLOCK, SD_BLOCK) != 0)
		info.clock_hz = hal_mmci_set_clock(DIVIDED_HZ);
	return ret;
}

int sd_probe(void) {
	if (!initialized)
		return -ENODEV;
	bus_take();
#ifdef FW89_SGOLD_FULL
	changed = false;
#endif
	/* On boards whose detect follows the card's power our own power cycle makes edges. */
	hal_mmci_cd_enable(false);
	if (hal_mmci_powered()) {
		hal_mmci_power_off(false);
		hal_msleep(OFF_MS);
	}
	hal_mmci_power_on();
	uint32_t generation = info.generation;
	int ret = identify(false);
	if (ret == 0 && !info.mmc && info.csd.tran_speed >= HAL_MMCI_MCLK_HZ)
		ret = try_fast_clock();
	stats.probes++;
	if (ret == 0) {
		info.present = true;
		info.generation = generation + 1;
	} else {
		info.present = false;
		info.generation = generation;
		hal_mmci_power_off(KEEP_VCC);
	}
	hal_mmci_cd_enable(true);
	bus_give();
	return ret;
}

#ifdef FW89_SGOLD_FULL
static void card_lost(void) {
	info.present = false;
	stats.errors++;
	lost = true;
	hal_sem_post(&cd_sem);
}

/* The lock is held. Starts a card that sleep_when_idle put to sleep; -ENODEV when another card, or
 * none, is in the slot now: what the file system knows of the old one no longer holds. */
static int wake_card(void) {
	struct sd_info was = info;

	if (hal_mmci_powered())
		return 0;
	int ret = changed || hal_mmci_cd_poll() ? -ENODEV : 0;
	if (ret == 0) {
		hal_mmci_power_on();
		ret = identify(was.mmc && was.high_capacity);
	}
	if (ret == 0 && (info.mmc != was.mmc || info.csd.blocks != was.csd.blocks ||
	                        memcmp(&info.cid, &was.cid, sizeof(info.cid)) != 0))
		ret = -ENODEV;
	info.generation = was.generation;
	if (ret < 0) {
		hal_log(HAL_LOG_WARN, "sd: the card is gone or another one after a sleep (%d)", ret);
		hal_mmci_power_off(false);
		card_lost();
		return -ENODEV;
	}
	info.present = true;
	return 0;
}
#else
static int wake_card(void) {
	return 0;
}
#endif

static int status(uint32_t *r1) {
	uint32_t r[4];

	if (silence) {
		silence--;
		*r1 = 0;
		return -ETIMEDOUT;
	}
	int ret = hal_mmci_cmd(13, (uint32_t)info.rca << 16, HAL_MMCI_RESP_SHORT, r);

	if (ret == -EILSEQ)
		ret = hal_mmci_cmd(13, (uint32_t)info.rca << 16, HAL_MMCI_RESP_SHORT, r);
	*r1 = ret == 0 ? r[0] : 0;
	return ret;
}

static int transfer_status(uint32_t r1) {
	if (r1 & R1_OUT_OF_RANGE)
		return -ERANGE;
	return (r1 & r1_errors()) ? -EIO : 0;
}

/* What the SGOLD stocks do after any failed transfer, before FW89 stops the card and tries again. */
static int stock_gives_up(int ret) {
#ifdef FW89_BOARD_CPU_PMB8875
	if (ret < 0)
		hal_mmci_give_up();
#endif
	return ret;
}

/* An error can clear on the first CMD13, before the card is ready for another command. -EBUSY: the
 * card is still programming after BUSY_MS and takes no other data command. */
static int wait_ready(void) {
	uint64_t start = hal_time_us();
	unsigned int silent = 0;
	uint32_t r1;
	int error = 0;

	for (;;) {
		int ret = stock_gives_up(status(&r1));
		if (ret == 0 && !error)
			error = transfer_status(r1);
		if (ret == 0 && (r1 & R1_READY) && R1_STATE(r1) == STATE_TRAN)
			return error;
		silent = ret == -ETIMEDOUT ? silent + 1 : 0;
		if (silent >= 3)
			return -ENODEV;
		uint64_t us = hal_time_us() - start;
		bool programming = ret == 0 && R1_STATE(r1) == STATE_PRG;
		if (us > (programming ? BUSY_MS : STATE_MS) * 1000u)
			return programming ? -EBUSY : -ETIMEDOUT;
		if (us > SPIN_MS * 1000u)
			hal_msleep(1);
	}
}

bool sd_alive(void) {
	uint32_t r1 = 0;

	if (!initialized)
		return false;
	bus_take();
	bool alive = info.present && wake_card() == 0 && status(&r1) == 0 && R1_STATE(r1) >= 3 &&
	             R1_STATE(r1) <= 7;
#ifdef FW89_SGOLD_FULL
	if (alive)
		changed = false;
#endif
	bus_give();
	return alive;
}

void sd_release(void) {
	if (!initialized)
		return;
	bus_take();
	hal_mmci_cd_enable(false);
	info.present = false;
	if (hal_mmci_powered())
		hal_mmci_power_off(KEEP_VCC);
	hal_mmci_cd_enable(true);
	bus_give();
}

/* Recover and retry at the stock rate, keeping it until the next probe. The SGOLD bridge runs at the
 * stock's rate already, and its divider has nothing between that and 1 MHz. */
static void recover_clock(void) {
	if (!fw89_board()->card_mmc_only && info.clock_hz > DIVIDED_HZ) {
		uint32_t was = info.clock_hz;
		info.clock_hz = hal_mmci_set_clock(DIVIDED_HZ);
		sd_warn("sd: clock %lu -> %lu Hz after an error", (unsigned long)was,
		        (unsigned long)info.clock_hz);
	}
}

static int transfer(bool write, bool quiet, uint32_t lba, uint8_t *buf, unsigned int n) {
	uint32_t addr = info.high_capacity ? lba : lba * SD_BLOCK;
	uint32_t r[4], r1 = 0;
	int ret = -EIO;

	for (unsigned int attempt = 0; attempt < ATTEMPTS; attempt++) {
		if (attempt) {
			stats.retries++;
			if (!quiet) {
				struct hal_mmci_stats mmci;

				hal_mmci_get_stats(&mmci);
				sd_warn("sd: %s %lu+%u failed (%d), retrying, status=%lx left=%lu",
				        write ? "write" : "read", (unsigned long)lba, n, ret,
				        (unsigned long)mmci.failed_status, (unsigned long)mmci.failed_left);
			}
		}
		/* The SGOLD stocks look at the card's state before every transfer and after every read
		 * (sgold-s66-card.md fact 56). */
		ret = 0;
		if (fw89_board()->card_mmc_only && attempt == 0)
			ret = wait_ready();
		if (ret < 0) {
			/* taken as a failed transfer below */
		} else if (silence) {
			silence--;
			ret = -ETIMEDOUT;
		} else if (write) {
			ret = hal_mmci_write(n > 1 ? 25 : 24, addr, buf, n, &r1);
		} else {
			ret = hal_mmci_read(n > 1 ? 18 : 17, addr, buf, n, &r1);
		}
		if (ret == 0)
			ret = transfer_status(r1);
		if (stock_gives_up(ret) < 0)
			recover_clock();
		if (n > 1 || ret < 0) {
			int stop = hal_mmci_cmd(12, 0, HAL_MMCI_RESP_SHORT, r);
			/* SD specification 4.3.3: a correct CMD18 up to the card's last block may set it. */
			if (stop == 0 && !write && n > 1 && n == info.csd.blocks - lba)
				r[0] &= ~R1_OUT_OF_RANGE;
			if (ret == 0)
				ret = stock_gives_up(stop < 0 ? stop : transfer_status(r[0]));
		}
		if (write || ret < 0 || fw89_board()->card_mmc_only) {
			int ready = wait_ready();
			if (ready == -ENODEV) {
				/* Every later access fails at once: storaged hears of it (sd_take_lost). */
				info.present = false;
				stats.errors++;
				hal_log(HAL_LOG_WARN,
				        "sd: card stopped answering after %s %lu+%u (%d, then 3 CMD13 "
				        "timeouts): lost",
				        write ? "write" : "read", (unsigned long)lba, n, ret);
				lost = true;
				hal_sem_post(&cd_sem);
				return -ENODEV;
			}
			if (ready == -EBUSY) {
				stats.errors++;
				sd_warn("sd: %s %lu+%u: the card is still busy after %u ms",
				        write ? "write" : "read", (unsigned long)lba, n, BUSY_MS);
				return -EIO;
			}
			if (ret == 0)
				ret = stock_gives_up(ready);
		}
		if (ret < 0)
			recover_clock();
		if (ret == 0 || ret == -ERANGE)
			return ret;
	}
	stats.errors++;
	sd_warn("sd: %s %lu+%u failed after %u tries (%d)", write ? "write" : "read",
	        (unsigned long)lba, n, ATTEMPTS, ret);
	return ret;
}

static int sd_access(bool write, bool quiet, uint32_t lba, uint8_t *buf, uint32_t count) {
	if (!initialized || count == 0)
		return initialized ? 0 : -ENODEV;
	if (count > UINT32_MAX / SD_BLOCK)
		return -ERANGE;
	if (!hal_dma_reachable(buf, count * SD_BLOCK)) {
		/* Paged memory (read-only): copied before the lock, so a page fault never waits for
		   the card while this driver holds it (hal/os.h). */
		if (!write)
			return -EFAULT;
		uint8_t *copy = malloc(count * SD_BLOCK);
		if (!copy)
			return -ENOMEM;
		memcpy(copy, buf, count * SD_BLOCK);
		int ret = sd_access(true, quiet, lba, copy, count);
		free(copy);
		return ret;
	}
	bus_take();
	uint64_t start = hal_time_us();
	int ret = 0;
	if (!info.present || wake_card() < 0)
		ret = -ENODEV;
	else if (lba >= info.csd.blocks || count > info.csd.blocks - lba)
		ret = -ERANGE;
	while (ret == 0 && count > 0) {
		unsigned int n = count < HAL_MMCI_MAX_BLOCKS ? count : HAL_MMCI_MAX_BLOCKS;
		bool direct = ((uintptr_t)buf % HAL_DCACHE_LINE) == 0;
		uint8_t *p = direct ? buf : bounce;
		if (write && !direct)
			memcpy(bounce, buf, n * SD_BLOCK);
		ret = transfer(write, quiet, lba, p, n);
		if (ret == 0 && !write && !direct)
			memcpy(buf, bounce, n * SD_BLOCK);
		if (ret == 0) {
			if (write)
				stats.blocks_written += n;
			else
				stats.blocks_read += n;
		}
		lba += n;
		buf += n * SD_BLOCK;
		count -= n;
	}
	uint64_t us = hal_time_us() - start;
	if (write)
		stats.write_us += us;
	else
		stats.read_us += us;
	bus_give();
	return ret;
}

int sd_read(uint32_t lba, void *buf, uint32_t count) {
	return sd_access(false, false, lba, buf, count);
}

int sd_read_quiet(uint32_t lba, void *buf, uint32_t count) {
	return sd_access(false, true, lba, buf, count);
}

void sd_refuse_writes(void) {
	refuse_writes = true;
}

int sd_write(uint32_t lba, const void *buf, uint32_t count) {
	if (refuse_writes)
		return -EROFS;
	return sd_access(true, false, lba, (uint8_t *)(uintptr_t)buf, count);
}

#ifdef FW89_SGOLD_FULL
/* The bridge's card controller doesn't run from the clock USB takes. */
void sd_usb_clock(bool on) {
	(void)on;
}
#else
void sd_usb_clock(bool on) {
	static uint32_t generation, previous;
	bool locked = initialized;
	if (locked)
		bus_take();
	if (on) {
		generation = info.generation;
		previous = info.clock_hz;
	}
	/* A replacement card has only been tested at the USB clock. */
	uint32_t hz = !on && generation == info.generation ? previous : info.clock_hz;
	info.clock_hz = hal_mmci_usb_clock(on, info.present ? hz : 0);
	if (locked)
		bus_give();
}
#endif

void sd_get_info(struct sd_info *out) {
	if (!initialized) {
		memset(out, 0, sizeof(*out));
		return;
	}
	hal_mutex_lock(&lock);
	*out = info;
	hal_mutex_unlock(&lock);
	out->write_protected = out->csd.write_protected || refuse_writes;
}

void sd_get_stats(struct sd_stats *out) {
	if (!initialized) {
		memset(out, 0, sizeof(*out));
		return;
	}
	hal_mutex_lock(&lock);
	*out = stats;
	out->cd_events = cd_edges;
	hal_mutex_unlock(&lock);
}

bool sd_cd_level(void) {
	return fw89_board()->has_card && hal_mmci_cd_level();
}

void sd_inject_silence(unsigned int commands) {
	silence = commands;
}

bool sd_take_lost(void) {
	bool was = lost;
	lost = false;
	return was;
}

/* A host without a detect interrupt; a lost card is an event. */
static bool poll_event(int timeout_ms) {
	uint64_t start = hal_time_us();

	for (;;) {
		if (lost)
			return true;
		hal_msleep(CD_POLL_MS);
		sleep_when_idle();
		hal_mutex_lock(&lock);
		bool edge = hal_mmci_cd_poll();
#ifdef FW89_SGOLD_FULL
		changed |= edge;
#endif
		hal_mutex_unlock(&lock);
		if (edge) {
			cd_edges++;
			hal_msleep(DEBOUNCE_MS);
			return true;
		}
		if (timeout_ms >= 0 && hal_time_us() - start >= (uint64_t)timeout_ms * 1000u)
			return false;
	}
}

bool sd_wait_event(int timeout_ms) {
	if (!fw89_board()->has_card || !initialized) {
		if (timeout_ms >= 0) {
			hal_msleep((uint32_t)timeout_ms);
			return false;
		}
		for (;;)
			hal_msleep(3600000u);
	}
	if (lost)
		return true;
	if (cd_polled)
		return poll_event(timeout_ms);
	if (timeout_ms < 0)
		hal_sem_wait(&cd_sem);
	else if (!hal_sem_timedwait(&cd_sem, (uint32_t)timeout_ms))
		return false;
	if (lost)
		return true;
	for (unsigned int i = 0; i < DEBOUNCE_MAX; i++) {
		hal_msleep(DEBOUNCE_MS);
		bool more = false;
		while (hal_sem_timedwait(&cd_sem, 0))
			more = true;
		if (!more)
			break;
	}
	return true;
}
