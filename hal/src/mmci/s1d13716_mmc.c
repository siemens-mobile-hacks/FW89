/* SPDX-License-Identifier: MIT */
/*
 * hal/mmci.h on the S66's card controller in the S1D13716 bridge (doc/hw/sgold-s66-card.md).
 * Registers are reached by bridge accesses on the serial DIF (hal/sgold.h). The stock's
 * command, read and write sequences are polled here; its bridge interrupt isn't used. FIFO bytes
 * move one register access each, with no DMA. Every wait is bounded. Between polls of a long
 * wait the bridge goes back to the display.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <hal/mmci.h>
#include <hal/os.h>
#include <hal/sgold.h>

#include "s1d13716_mmc.h"

#define TICK_US     4615u /* the stock's OS tick */
#define ID_KHZ      390u  /* the stock's identification clock (fact 28) */
#define CMD_MS      1000u
#define RESET_MS    (500u * TICK_US / 1000u) /* the stock's 500 one-tick polls (fact 18) */
#define DATA_MS     1000u
#define HOLD_US     1000u /* keep the bridge this long before giving the display a turn */
#define BRIDGE_ID   0x68u /* register 0000 & FC (fact 7) */
#define STATUS_IDLE 0x20u
#define SETTLE_MS   10u /* MMC_CD and SDCMD after a pull-down change (fact 43) */

static bool initialized;
static bool powered;
static bool verbose;
static bool events_work; /* 6008 has shown a response event since power-on */
static struct hal_mmci_stats stats;

uint16_t s1d_start_code(unsigned int index) {
	switch (index) {
		case 0:
			return S1D_START_COMMAND;
		case 7:
		case 12:
		case 38:
			return S1D_START_COMMAND | S1D_START_RESPONSE | S1D_START_BUSY;
		case 17:
		case 18:
			return S1D_START_COMMAND | S1D_START_RESPONSE | S1D_START_READ;
		default:
			return S1D_START_COMMAND | S1D_START_RESPONSE;
	}
}

uint16_t s1d_mode_bits(unsigned int index) {
	if (index == 2 || index == 9 || index == 10)
		return 4;
	return index == 18 || index == 25 ? 2 : 0;
}

uint16_t s1d_clock_field(uint32_t khz) {
	uint32_t q = khz ? 52000u / khz : 0xFFFFu;

	if (q < 5)
		return 0x30;
	if (q < 63)
		return 0x50;
	if (q < 131)
		return 0x90;
	if (q < 132)
		return 0xA0;
	return q < 256 ? 0xE0 : 0xF0;
}

void s1d_unpack(const uint8_t *bytes, bool long_response, uint32_t resp[4]) {
	if (!long_response) {
		resp[0] = (uint32_t)bytes[1] << 24 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 8 |
		          bytes[4];
		return;
	}
	for (unsigned int i = 0; i < 4; i++)
		resp[i] = (uint32_t)bytes[4 * i] << 24 | (uint32_t)bytes[4 * i + 1] << 16 |
		          (uint32_t)bytes[4 * i + 2] << 8 | bytes[4 * i + 3];
}

bool s1d_response_seen(unsigned int index, enum hal_mmci_resp type, uint16_t events,
        const uint8_t *bytes, bool events_reported) {
	if (type == HAL_MMCI_RESP_NONE)
		return true;
	if (events & 0x20)
		return true;
	if (events_reported)
		return false;
	if (type == HAL_MMCI_RESP_SHORT_NOCRC)
		return bytes[0] == 0x3F;
	if (type == HAL_MMCI_RESP_SHORT)
		return (bytes[0] & 0x3F) == index;
	for (unsigned int i = 0; i < 16; i++)
		if (bytes[i])
			return true;
	return false;
}

/* The set-up up to the identification clock: every write is read back and logged. */
static bool tracing;

/* Register accesses inside a session; a failure is a stuck DIF. */
static bool rd(uint16_t reg, uint16_t *value) {
	return hal_s66_bridge_read(reg, value);
}

static bool wr(uint16_t reg, uint16_t value) {
	if (!hal_s66_bridge_write(reg, value))
		return false;
	if (tracing) {
		uint16_t back = 0;
		bool ok = rd(reg, &back);
		hal_log(HAL_LOG_INFO, "s66 card: %04x <- %04x, reads %04x%s", reg, value, back,
		        ok ? "" : " (DIF timeout)");
	}
	return true;
}

static bool set_bits(uint16_t reg, uint16_t set, uint16_t clear) {
	uint16_t v;
	return rd(reg, &v) && wr(reg, (uint16_t)((v & ~clear) | set));
}

/* Polls reg until (value & mask) == want, inside a session. */
static int wait_reg(uint16_t reg, uint16_t mask, uint16_t want, uint32_t timeout_ms) {
	uint64_t start = hal_time_us();
	uint64_t held = start;

	for (;;) {
		uint16_t v;
		if (!rd(reg, &v))
			return -EIO;
		uint64_t now = hal_time_us();
		bool done = (v & mask) == want;
		if (done || now - start > (uint64_t)timeout_ms * 1000u) {
			if (tracing)
				hal_log(HAL_LOG_INFO,
				        "s66 card: wait %04x & %04x == %04x: %s after %lu us, reads %04x", reg,
				        mask, want, done ? "done" : "TIMEOUT", (unsigned long)(now - start), v);
			return done ? 0 : -ETIMEDOUT;
		}
		if (now - held > HOLD_US) {
			if (!hal_s66_bridge_yield(1))
				return -EIO;
			held = hal_time_us();
		}
	}
}

static bool cd_reported; /* since the last power-on */
static bool cd_ignored;  /* hal_mmci_ignore_cd */

void hal_mmci_ignore_cd(bool on) {
	cd_ignored = on;
}

/*
 * A1395320: a card is in while 6004 bit 0 is clear, and the stock launches nothing while it is
 * set (fact 16): -ETIMEDOUT at once, logged once per power-on. hal_mmci_ignore_cd sends the
 * command anyway, for a detect that might be wrong. -EIO for a stuck DIF.
 */
static int presence(unsigned int index) {
	uint16_t pins;

	if (!rd(S1D_CARD_PINS, &pins))
		return -EIO;
	if (!(pins & 1))
		return 0;
	if (!cd_reported) {
		cd_reported = true;
		hal_log(HAL_LOG_INFO, "s66 card: no card (detect high, 6004=%04x): CMD%u %s", pins, index,
		        cd_ignored ? "and the rest sent anyway (forced probe)" : "and the rest not sent");
	}
	return cd_ignored ? 0 : -ETIMEDOUT;
}

/* The controller back to idle unless it is (fact 18). */
static int idle(void) {
	uint16_t status;

	if (!rd(S1D_STATUS, &status))
		return -EIO;
	if ((status & 0x3F) == STATUS_IDLE)
		return 0;
	if (!wr(S1D_START, S1D_START_RESET))
		return -EIO;
	return wait_reg(S1D_START, S1D_START_RESET, 0, RESET_MS);
}

/* Mode, length, argument, index and start code in the stock's order (fact 19). */
static int launch(unsigned int index, uint32_t arg, uint16_t start, bool data) {
	int ret = idle();
	if (ret < 0)
		return ret;
	if (!set_bits(S1D_MODE, s1d_mode_bits(index), 6))
		return -EIO;
	if (data && (!wr(S1D_LEN_LO, HAL_MMCI_BLOCK & 0xFF) || !wr(S1D_LEN_HI, HAL_MMCI_BLOCK >> 8)))
		return -EIO;
	for (unsigned int i = 0; i < 4; i++)
		if (!wr((uint16_t)(S1D_ARG + 2 * i), (uint8_t)(arg >> (24 - 8 * i))))
			return -EIO;
	if (!wr(S1D_INDEX, (uint16_t)index) || !wr(S1D_START, start))
		return -EIO;
	return 0;
}

static int response(bool long_response, uint8_t bytes[16]) {
	unsigned int n = long_response ? 16 : 6;
	uint16_t first = (uint16_t)(S1D_RESP + 2 * (16 - n));

	for (unsigned int i = 0; i < n; i++) {
		uint16_t v;
		if (!rd((uint16_t)(first + 2 * i), &v))
			return -EIO;
		bytes[i] = (uint8_t)v;
	}
	return 0;
}

/* Raw registers after a command, for the owner's log. */
struct raw {
	uint16_t start, status, events, pins;
	uint8_t first;
};

static void log_cmd(unsigned int index, uint32_t arg, int ret, const struct raw *raw, uint32_t r0) {
	if (verbose || (ret < 0 && ret != -ETIMEDOUT))
		hal_log(ret < 0 ? HAL_LOG_WARN : HAL_LOG_INFO,
		        "s66 card: CMD%u %08lx -> %d 6104=%04x 6106=%04x 6008=%04x 6004=%04x "
		        "resp %02x %08lx",
		        index, (unsigned long)arg, ret, raw->start, raw->status, raw->events, raw->pins,
		        raw->first, (unsigned long)r0);
}

/* The live path acknowledges and enables an operation's events before it (fact 14). */
static bool arm_events(uint16_t mask) {
	return wr(S1D_CARD_IRQ_ACK, mask) && set_bits(S1D_CARD_IRQ_ENABLE, mask, 0);
}

/*
 * The polled stock (fact 23) waits for 6104 to read 0. The live one also collects the 6008
 * events (fact 23); *events gets them, for the response check and the log.
 */
static int wait_done(uint16_t *events) {
	int ret = wait_reg(S1D_START, 0xFFFF, 0, CMD_MS);

	if (ret == 0 && !rd(S1D_CARD_IRQ_STATUS, events))
		ret = -EIO;
	return ret;
}

/* Registers whose reads show whether the clocked part of the bridge answers (fact 41). */
static void log_regs(const char *when, const uint16_t *regs, unsigned int n) {
	char line[128];
	size_t len = 0;

	for (unsigned int i = 0; i < n && len + 12 < sizeof(line); i++) {
		uint16_t v = 0;
		bool ok = rd(regs[i], &v);
		static const char hex[] = "0123456789abcdef";
		line[len++] = ' ';
		for (int s = 12; s >= 0; s -= 4)
			line[len++] = hex[(regs[i] >> s) & 15];
		line[len++] = '=';
		for (int s = 12; s >= 0; s -= 4)
			line[len++] = ok ? hex[(v >> s) & 15] : '?';
	}
	line[len] = 0;
	hal_log(HAL_LOG_INFO, "s66 card: %s:%s", when, line);
}

/*
 * Not in the stock: whether MMC_VCC is up (fact 43). With 6002 bit 3 set, SDCMD's pull-down
 * (60 k typical) works against its 10 k pull-up to MMC_VCC, so it reads high only with the card
 * supply on. Done before the init clocks, while SDCMD is an input; 6002 goes back to 00E2.
 */
static bool vcc_probe(void) {
	uint16_t pins = 0;

	if (!hal_s66_bridge_write(S1D_CARD_POWER, 0x00EA))
		return false;
	if (!hal_s66_bridge_yield(SETTLE_MS))
		return false;
	bool ok = rd(S1D_CARD_PINS, &pins);
	hal_s66_bridge_write(S1D_CARD_POWER, 0x00E2);
	const char *what = pins & 8 ? "high: MMC_VCC up" : "low: MMC_VCC off";
	hal_log(HAL_LOG_INFO, "s66 card: MMC_VCC probe, 6002=00EA: 6004=%04x, SDCMD %s", pins,
	        ok ? what : "unread");
	return true;
}

/*
 * Whether writes to the card block stick (fact 41): 600A, which the stock rewrites before every
 * operation (fact 14) and which reaches nothing while 0A02 bit 7 is clear, gets two of the
 * stock's values, each read back.
 */
static void write_self_test(void) {
	static const uint16_t values[2] = {0x0070, 0x0100};
	uint16_t back[2] = {0, 0};
	bool stick = true;

	for (unsigned int i = 0; i < 2; i++) {
		if (!hal_s66_bridge_write(S1D_CARD_IRQ_ENABLE, values[i]) ||
		        !rd(S1D_CARD_IRQ_ENABLE, &back[i]))
			back[i] = 0xFFFF;
		stick = stick && back[i] == values[i];
	}
	hal_log(stick ? HAL_LOG_INFO : HAL_LOG_WARN,
	        "s66 card: self-test 600A <- 0070 reads %04x, <- 0100 reads %04x: writes %s", back[0],
	        back[1], stick ? "stick" : "DROPPED (card block not clocked?)");
}

/*
 * The stock's bridge wake (A12E522C, fact 6), then its controller init (A1395AE4, fact 11) up
 * to its card power-on, which hal_mmci_power_on does. First the bridge's CLKI, the PMB's 32 kHz
 * output (A1257B08, fact 39): the bridge's PLL, its system clock and with it everything but
 * 0000-0018 and 0300-030E need it (fact 41). The PLL starts in power save, with the bridge held
 * for the stock's longer wait (fact 6), since the S1D13719 may take 100 ms (fact 41). The bridge
 * memory test is left out (fact 4), and so is the PMB-facing interrupt enable (fact 14).
 */
static int controller_init(void) {
	static const uint16_t clocks[] = {0x0000, 0x000C, 0x000E, 0x0010, 0x0012, 0x0014, 0x0018};
	uint32_t con2 = 0, pin = 0;
	uint16_t id;

	hal_s66_bridge_clk32(&con2, &pin);
	hal_log(HAL_LOG_INFO, "s66 card: CLK32K on: CGU_CON2 %08lx (bit 24 %s), GPIO61 %08lx",
	        (unsigned long)con2, con2 & (1u << 24) ? "set" : "CLEAR", (unsigned long)pin);
	if (!rd(S1D_ID, &id))
		return -EIO;
	hal_log(HAL_LOG_INFO, "s66 card: bridge register 0000 = %04x", id);
	if ((id & 0xFC) != BRIDGE_ID)
		return -ENODEV;
	/* 0002 and 0004 are the S1D13719's configuration pins and SD enable; the stock writes
	   neither (fact 41). */
	static const uint16_t config[] = {0x0002, 0x0004, 0x0006, 0x0180, 0x0300, 0x030C};
	log_regs("config", config, sizeof(config) / sizeof(config[0]));
	log_regs("before", clocks, sizeof(clocks) / sizeof(clocks[0]));
	static const struct {
		uint16_t reg, value;
	} wake[] = {{0x0014, 0x0600}, {0x000C, 0x1027}, {0x000E, 0x2840}, {0x0010, 0x0103},
	        {0x0018, 0x0000}};
	if (!set_bits(0x0180, 0x0800, 0))
		return -EIO;
	for (unsigned int i = 0; i < sizeof(wake) / sizeof(wake[0]); i++)
		if (!wr(wake[i].reg, wake[i].value))
			return -EIO;
	if (!set_bits(0x0014, 0x0001, 0) || !wr(0x0012, 0x0000))
		return -EIO;
	hal_msleep(25u * TICK_US / 1000u + 1u);
	if (!set_bits(0x0014, 0, 0x0001))
		return -EIO;
	log_regs("PLL", clocks, sizeof(clocks) / sizeof(clocks[0]));
	if (!set_bits(0x030C, 0, 1) || !set_bits(0x030C, 2, 0) || !wr(0x0300, 0x0003) ||
	        !set_bits(0x0110, 0, 1) || !wr(0x0114, 0x0001) || !wr(0x0100, 0x0001) ||
	        !wr(0x0110, 0x0409))
		return -EIO;
	static const uint16_t block[] = {0x6000, 0x6002, 0x6004, 0x6008, 0x600A, 0x6100, 0x6106};
	log_regs("card block", block, sizeof(block) / sizeof(block[0]));
	if (!wr(S1D_CARD_CTRL, 0x0001) || !wr(S1D_CARD_CTRL, 0x0009) ||
	        !set_bits(S1D_START, S1D_START_RESET, 0))
		return -EIO;
	return wait_reg(S1D_START, S1D_START_RESET, 0, RESET_MS);
}

/* sd_init runs at boot, before the display has brought the bridge up: nothing to do yet. */
int hal_mmci_init(void) {
	return 0;
}

/* Once, at the first power-on; again at the next one if it failed. */
static bool controller_up(void) {
	static unsigned int tries;

	if (initialized)
		return true;
	if (!hal_s66_bridge_begin()) {
		if (!tries++)
			hal_log(HAL_LOG_WARN, "s66 card: display bridge not up");
		return false;
	}
	tries++;
	tracing = true;
	int ret = controller_init();
	if (ret == 0 && (!wr(S1D_CARD_IRQ_ACK, 0xFFFF) || !wr(S1D_CARD_IRQ_ENABLE, 0x0100) ||
	                        !set_bits(S1D_CLOCK, 0, 1)))
		ret = -EIO;
	/* 6002 resets to 00FF, which reads every card pin low (fact 43). The stock reads the detect
	   only with 00E2 (on) or 00FE (off); FE is its state while the card is off. MMC_CD's 10 nF
	   and 220 k take about 2.2 ms per time constant to rise once the pull-down lets go: the
	   fourth owner log read it low right after the write and high 10 ms later. */
	if (ret == 0 && !wr(S1D_CARD_POWER, 0x00FE))
		ret = -EIO;
	hal_s66_bridge_end();
	uint16_t pins = 0xFFFF;
	if (ret == 0) {
		hal_msleep(SETTLE_MS);
		if (!hal_s66_bridge_begin()) {
			ret = -EIO;
		} else {
			if (!rd(S1D_CARD_PINS, &pins))
				ret = -EIO;
			hal_s66_bridge_end();
		}
	}
	if (ret < 0) {
		tracing = false;
		hal_log(HAL_LOG_WARN, "s66 card: controller init %d%s", ret,
		        ret == -ENODEV ? ": not the S1D13716's identity" : "");
		return false;
	}
	/* MMC_CD has a pull-up and the slot pulls it low (facts 13, 16). */
	hal_log(HAL_LOG_INFO, "s66 card: controller up, pins %04x with 6002=00FE (MMC_CD %s)", pins,
	        pins & 1 ? "high: no card" : "low: card in");
	initialized = true;
	return true;
}

uint32_t hal_mmci_set_clock(uint32_t hz) {
	uint32_t khz = hz <= 400000u ? ID_KHZ : hz / 1000u;
	uint16_t field = s1d_clock_field(khz);

	if (!initialized || !hal_s66_bridge_begin())
		return 0;
	if (set_bits(S1D_CLOCK, field, 0xF0) && wr(S1D_START, S1D_START_CLOCK))
		wait_reg(S1D_START, S1D_START_CLOCK, 0, CMD_MS);
	hal_s66_bridge_end();
	if (verbose)
		hal_log(HAL_LOG_INFO, "s66 card: clock %lu kHz, field %x", (unsigned long)khz,
		        field >> 4);
	return khz * 1000u;
}

/* A1395A90 then the controller's init clocks (A13956FC, facts 12 and 28). */
void hal_mmci_power_on(void) {
	if (!controller_up() || !hal_s66_bridge_begin())
		return;
	write_self_test();
	tracing = true;
	static const uint16_t pin_regs[] = {
	        S1D_CARD_POWER, S1D_CARD_PINS, S1D_CARD_IRQ_STATUS, S1D_MODE, S1D_STATUS};
	log_regs("pins, card off", pin_regs, sizeof(pin_regs) / sizeof(pin_regs[0]));
	bool ok = wr(S1D_CARD_POWER, 0x00E2) && set_bits(S1D_MODE, 0, 0x40);
	log_regs("pins, card on", pin_regs, sizeof(pin_regs) / sizeof(pin_regs[0]));
	if (!hal_s66_bridge_yield(30u * TICK_US / 1000u + 1u)) {
		hal_s66_bridge_end();
		tracing = false;
		return;
	}
	log_regs("pins, 30 ticks on", pin_regs, sizeof(pin_regs) / sizeof(pin_regs[0]));
	ok = vcc_probe() && ok;
	ok = ok && wr(S1D_START, S1D_START_RESET) &&
	     wait_reg(S1D_START, S1D_START_RESET, 0, RESET_MS) == 0 &&
	     wr(S1D_START, S1D_START_INIT) && wait_reg(S1D_START, S1D_START_INIT, 0, CMD_MS) == 0;
	hal_s66_bridge_end();
	hal_mmci_set_clock(ID_KHZ * 1000u);
	uint16_t v[6] = {0};
	if (hal_s66_bridge_begin()) {
		static const uint16_t regs[6] = {S1D_CARD_CTRL, S1D_CARD_POWER, S1D_CARD_PINS, S1D_CLOCK,
		                                 S1D_MODE, S1D_STATUS};
		ok = ok && set_bits(S1D_MODE, 1, 0);
		for (unsigned int i = 0; i < 6; i++)
			rd(regs[i], &v[i]);
		hal_s66_bridge_end();
	}
	/* Written: 6000=9, 6002=E2, 6100 field E, 6102 bit 0. Zeros here mean the block's reads
	   don't work. */
	hal_log(HAL_LOG_INFO, "s66 card: 6000=%04x 6002=%04x 6004=%04x 6100=%04x 6102=%04x 6106=%04x",
	        v[0], v[1], v[2], v[3], v[4], v[5]);
	tracing = false;
	powered = true;
	events_work = false;
	cd_reported = false;
	verbose = true;
	hal_log(HAL_LOG_INFO, "s66 card: power on %s", ok ? "done" : "FAILED");
}

void hal_mmci_power_off(bool keep_vcc) {
	(void)keep_vcc;
	if (!initialized || !hal_s66_bridge_begin())
		return;
	tracing = true;
	set_bits(S1D_MODE, 0x40, 0);
	wr(S1D_CARD_POWER, 0x00FE);
	tracing = false;
	hal_s66_bridge_end();
	powered = false;
	hal_log(HAL_LOG_INFO, "s66 card: power off");
}

bool hal_mmci_powered(void) {
	return powered;
}

void hal_mmci_run(bool on) {
	(void)on;
}

static int fail_count(int ret, bool command) {
	if (ret == -ETIMEDOUT && command)
		stats.cmd_timeouts++;
	else if (ret == -ETIMEDOUT)
		stats.data_timeouts++;
	else if (!command)
		stats.data_errors++;
	return ret;
}

int hal_mmci_cmd(unsigned int index, uint32_t arg, enum hal_mmci_resp type, uint32_t resp[4]) {
	uint8_t bytes[16] = {0};
	struct raw raw = {0};
	bool long_response = type == HAL_MMCI_RESP_LONG;
	uint16_t start = s1d_start_code(index);

	if (!powered || !hal_s66_bridge_begin())
		return fail_count(-ETIMEDOUT, true);
	int ret = presence(index);
	if (ret == -ETIMEDOUT) {
		/* Not sent: the line above says so once. */
		hal_s66_bridge_end();
		return fail_count(ret, true);
	}
	if (ret == 0 && !arm_events(0x70))
		ret = -EIO;
	if (ret == 0)
		ret = launch(index, arg, start, false);
	if (ret == 0)
		ret = wait_done(&raw.events);
	if (ret != -EIO && (!rd(S1D_START, &raw.start) || !rd(S1D_STATUS, &raw.status) ||
	                    !rd(S1D_CARD_PINS, &raw.pins)))
		ret = -EIO;
	/* Any of 6106 bits 3-0 fails the command (A1395B98): on the S1D13719 data CRC, no response
	   in 64 clocks, response CRC, time over (fact 44). All are reported as no response, except
	   the response CRC of an R3, which has none: the owner's card answered CMD1 with 6106=0022
	   and the stock's CMD1 state checks only the response (fact 46). */
	uint16_t errors = type == HAL_MMCI_RESP_SHORT_NOCRC ? 0x0D : 0x0F;
	if (ret == 0 && (raw.status & errors))
		ret = -ETIMEDOUT;
	if (ret == 0 && type != HAL_MMCI_RESP_NONE && response(long_response, bytes) < 0)
		ret = -EIO;
	wr(S1D_CARD_IRQ_ACK, 0x1FF);
	hal_s66_bridge_end();
	raw.first = bytes[0];
	uint32_t r[4] = {0};
	if (ret == 0 && type != HAL_MMCI_RESP_NONE) {
		s1d_unpack(bytes, long_response, r);
		if (!s1d_response_seen(index, type, raw.events, bytes, events_work))
			ret = -ETIMEDOUT;
	}
	if (raw.events & 0x20)
		events_work = true;
	if (resp)
		memcpy(resp, r, long_response ? sizeof(r) : sizeof(r[0]));
	log_cmd(index, arg, ret, &raw, r[0]);
	return ret < 0 ? fail_count(ret, true) : 0;
}

/* After the command or the previous block: START clear, then (A1394E18) status 10 of 1F. */
static int read_block(uint8_t *dst) {
	uint16_t status;
	int ret = wait_reg(S1D_START, 0xFFFF, 0, DATA_MS);

	if (ret < 0)
		return ret;
	if (!rd(S1D_STATUS, &status))
		return -EIO;
	if ((status & 0x1F) != 0x10) {
		hal_log(HAL_LOG_WARN, "s66 card: read status %02x", status);
		return status & 6 ? -ETIMEDOUT : -EIO;
	}
	for (unsigned int i = 0; i < HAL_MMCI_BLOCK; i++) {
		uint16_t v;
		if (!rd(S1D_FIFO, &v))
			return -EIO;
		dst[i] = (uint8_t)v;
	}
	return 0;
}

int hal_mmci_read(unsigned int index, uint32_t arg, void *buf, unsigned int blocks, uint32_t *r1) {
	uint8_t bytes[16] = {0};

	if (r1)
		*r1 = 0;
	if (!buf || blocks < 1 || blocks > HAL_MMCI_MAX_BLOCKS)
		return -EINVAL;
	if (!powered || !hal_s66_bridge_begin())
		return fail_count(-ETIMEDOUT, true);
	int ret = presence(index);
	if (ret == 0 && !arm_events(S1D_START_READ))
		ret = -EIO;
	if (ret == 0)
		ret = launch(index, arg, S1D_START_COMMAND | S1D_START_RESPONSE | S1D_START_READ, true);
	for (unsigned int b = 0; ret == 0 && b < blocks; b++) {
		if (b && !wr(S1D_START, S1D_START_READ))
			ret = -EIO;
		if (ret == 0)
			ret = read_block((uint8_t *)buf + b * HAL_MMCI_BLOCK);
		if (ret == 0 && b == 0 && response(false, bytes) < 0)
			ret = -EIO;
		/* Each block in a session of its own, so the display gets the bridge between them. */
		if (!ret && !hal_s66_bridge_yield(0))
			ret = -EIO;
	}
	hal_s66_bridge_end();
	uint32_t r[4] = {0};
	s1d_unpack(bytes, false, r);
	if (r1)
		*r1 = r[0];
	if (ret < 0 || verbose)
		hal_log(ret < 0 ? HAL_LOG_WARN : HAL_LOG_INFO,
		        "s66 card: CMD%u %08lx x%u -> %d resp %08lx", index, (unsigned long)arg, blocks,
		        ret, (unsigned long)r[0]);
	if (ret == 0)
		verbose = false;
	return ret < 0 ? fail_count(ret, false) : 0;
}

/* A1395084 per block, with the live path's check before the FIFO (A1396034, fact 27). */
static int write_block(const uint8_t *src) {
	uint16_t status;

	if (!rd(S1D_STATUS, &status))
		return -EIO;
	if ((status & 0x29) != 0x20) {
		hal_log(HAL_LOG_WARN, "s66 card: write next status %02x", status);
		return -EIO;
	}
	for (unsigned int i = 0; i < HAL_MMCI_BLOCK; i++)
		if (!wr(S1D_FIFO, src[i]))
			return -EIO;
	int ret = wait_reg(S1D_START, S1D_START_BUSY, 0, DATA_MS);
	if (ret == 0 && !wr(S1D_START, S1D_START_BUSY | S1D_START_WRITE))
		ret = -EIO;
	if (ret == 0)
		ret = wait_reg(S1D_START, S1D_START_WRITE, 0, DATA_MS);
	if (ret == 0 && !rd(S1D_STATUS, &status))
		ret = -EIO;
	if (ret == 0 && (status & 9)) {
		hal_log(HAL_LOG_WARN, "s66 card: write status %02x", status);
		ret = -EIO;
	}
	return ret;
}

int hal_mmci_write(
        unsigned int index, uint32_t arg, const void *buf, unsigned int blocks, uint32_t *r1) {
	uint8_t bytes[16] = {0};
	uint16_t status = 0;

	if (r1)
		*r1 = 0;
	if (!buf || blocks < 1 || blocks > HAL_MMCI_MAX_BLOCKS)
		return -EINVAL;
	if (!powered || !hal_s66_bridge_begin())
		return fail_count(-ETIMEDOUT, true);
	int ret = presence(index);
	if (ret == 0 && !arm_events(0x34))
		ret = -EIO;
	if (ret == 0)
		ret = launch(index, arg, s1d_start_code(index), true);
	if (ret == 0)
		ret = wait_reg(S1D_START, 0xFFFF, 0, CMD_MS);
	if (ret == 0 && !rd(S1D_STATUS, &status))
		ret = -EIO;
	if (ret == 0 && (status & 6))
		ret = -ETIMEDOUT;
	if (ret == 0 && response(false, bytes) < 0)
		ret = -EIO;
	for (unsigned int b = 0; ret == 0 && b < blocks; b++) {
		ret = write_block((const uint8_t *)buf + b * HAL_MMCI_BLOCK);
		if (!ret && !hal_s66_bridge_yield(0))
			ret = -EIO;
	}
	/* The last block's programming. */
	if (ret == 0)
		ret = wait_reg(S1D_START, 0xFFFF, 0, DATA_MS);
	hal_s66_bridge_end();
	uint32_t r[4] = {0};
	s1d_unpack(bytes, false, r);
	if (r1)
		*r1 = r[0];
	if (ret < 0)
		hal_log(HAL_LOG_WARN, "s66 card: CMD%u %08lx x%u -> %d status %02x", index,
		        (unsigned long)arg, blocks, ret, status);
	return ret < 0 ? fail_count(ret, false) : 0;
}

/* 6004 bit 0, high without a card. Thread-safe: one bridge session. */
bool hal_mmci_cd_level(void) {
	uint16_t pins = 1;

	if (!initialized || !hal_s66_bridge_begin())
		return true;
	if (!rd(S1D_CARD_PINS, &pins))
		pins = 1;
	hal_s66_bridge_end();
	return pins & 1;
}

/* 6002, 6004, 6008, 6102 and 6106; then 600C=0100, so 6008 bit 8 shows a detect change since
   the previous call (fact 44). */
unsigned int hal_mmci_pins(uint16_t *regs, uint16_t *values, unsigned int max) {
	static const uint16_t pins[] = {
	        S1D_CARD_POWER, S1D_CARD_PINS, S1D_CARD_IRQ_STATUS, S1D_MODE, S1D_STATUS};
	unsigned int n = 0;

	if (!initialized || !hal_s66_bridge_begin())
		return 0;
	for (; n < max && n < sizeof(pins) / sizeof(pins[0]); n++) {
		regs[n] = pins[n];
		if (!rd(pins[n], &values[n]))
			break;
	}
	wr(S1D_CARD_IRQ_ACK, 0x0100);
	hal_s66_bridge_end();
	return n;
}

/* No interrupt from the bridge reaches FW89: platform/sd polls hal_mmci_cd_level instead. */
int hal_mmci_cd_attach(hal_mmci_cd_handler_t handler, void *arg) {
	(void)handler;
	(void)arg;
	return -ENOSYS;
}

void hal_mmci_cd_enable(bool on) {
	(void)on;
}

void hal_mmci_get_stats(struct hal_mmci_stats *out) {
	*out = stats;
}
