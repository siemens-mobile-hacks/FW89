/* SPDX-License-Identifier: MIT */
/*
 * hal/mmci.h on the card controller of the display bridge: the S1D13716 of the S66, S65 and SP65 and
 * the S1D13732 of the CX75 and M75 (doc/hw/sgold-s66-card.md). Every operation makes the stocks'
 * register accesses in their order, tools/re/stock_card_run.py compares them. What the stock does in
 * its bridge interrupt is polled here, and the CPU feeds the FIFO, with the stock's own bursts for it.
 *
 * The bridge belongs to one operation from its start to its end, as in the stock; the panel gets it
 * between operations. A card that is off (hal_mmci_power_off) leaves the bridge asleep.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/gpio.h>
#include <hal/mmci.h>
#include <hal/os.h>
#include <hal/sgold.h>

#include "s1d13716_mmc.h"

#define TICK_US    4615u /* the stock's OS tick */
#define TICKS_MS(n) ((n) * TICK_US / 1000u + 1u)
#define ID_KHZ     390u /* the stock's identification clock (fact 28) */
#define OP_MS      TICKS_MS(216) /* the stock's time-out (fact 58) */
#define RESET_MS   TICKS_MS(500) /* the stock's 500 one-tick polls (fact 18) */
#define SPIN_US    2000u
#define IRQ_PIN    5u /* CIF_INT, high while an enabled card event waits (fact 52) */
#define LINE_TRIES 3u

static bool powered;
static bool verbose;
static uint8_t clock_field;
static bool burst_reads; /* the bridge's revision takes the stock's read burst (fact 4) */
static struct hal_mmci_stats stats;

/* The card's detect, for hal_mmci_cd_poll. */
static bool cd_high = true, cd_changed;
/* Whether the bridge's interrupt line follows its events: without it a sleeping bridge couldn't tell
 * of a card. */
static enum { LINE_UNKNOWN, LINE_WORKS, LINE_DEAD } line;
static unsigned int line_failures;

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

uint16_t s1d_clock_field(uint32_t system_khz, uint32_t khz) {
	uint32_t q = khz ? system_khz / khz : 0xFFFFu;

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

bool s1d_response_matches(unsigned int index, enum hal_mmci_resp type, const uint8_t *bytes) {
	if (type == HAL_MMCI_RESP_SHORT_NOCRC)
		return bytes[0] == 0x3F;
	return type != HAL_MMCI_RESP_SHORT || (bytes[0] & 0x3F) == index;
}

static bool rd(uint16_t reg, uint16_t *value) {
	return hal_s66_bridge_read(reg, value);
}

static bool wr(uint16_t reg, uint16_t value) {
	return hal_s66_bridge_write(reg, value);
}

static bool set_bits(uint16_t reg, uint16_t set, uint16_t clear) {
	uint16_t v;
	return rd(reg, &v) && wr(reg, (uint16_t)((v & ~clear) | set));
}

/* Polls until reg's mask bits are clear. The first polls come at once, later ones each ms. */
static int wait_clear(uint16_t reg, uint16_t mask, uint32_t timeout_ms) {
	uint64_t start = hal_time_us();

	for (;;) {
		uint16_t v;
		if (!rd(reg, &v))
			return -EIO;
		if (!(v & mask))
			return 0;
		uint64_t us = hal_time_us() - start;
		if (us > (uint64_t)timeout_ms * 1000u)
			return -ETIMEDOUT;
		if (us > SPIN_US)
			hal_msleep(1);
	}
}

static bool irq_line(void) {
	return hal_gpio_read(IRQ_PIN);
}

/* Every command raises the line and its acknowledge drops it, if the line works. */
static void check_line(bool high, bool low) {
	if (line != LINE_UNKNOWN)
		return;
	if (high && low) {
		line = LINE_WORKS;
		hal_log(HAL_LOG_INFO, "card: the bridge's interrupt line works");
	} else if (++line_failures >= LINE_TRIES) {
		line = LINE_DEAD;
		hal_log(HAL_LOG_WARN,
		        "card: interrupt line with an event %d, without %d: the bridge stays awake for the "
		        "detect",
		        high, !low);
	}
}

/* The bridge's interrupt is off while an operation makes a step (fact 53). */
static bool irq_on(void) {
	return set_bits(S1D_IRQ_ENABLE, 0x80, 0);
}

static bool irq_off(void) {
	return set_bits(S1D_IRQ_ENABLE, 0, 0x80);
}

/* The stock's interrupt handler (fact 53): acknowledges everything. */
static bool acknowledge(void) {
	return wr(S1D_CARD_IRQ_ACK, 0x01FF) && set_bits(S1D_CLOCK, 0, 0x01) &&
	       set_bits(S1D_IRQ_CLEAR, 0, 0x80) && irq_off();
}

/* A139549C: the end of every operation. */
static bool end_op(void) {
	return wr(S1D_CARD_IRQ_ENABLE, 0x0100) && irq_on();
}

/* Operation 6, A13954D4: what the stock does to an operation that timed out, and once at the init. */
static bool abandon(void) {
	return irq_off() && end_op() && wr(S1D_CARD_IRQ_ACK, 0x01FF) && set_bits(S1D_CLOCK, 0, 0x01) &&
	       set_bits(S1D_IRQ_CLEAR, 0, 0x80) && end_op();
}

/* A card is in while 6004 bit 0 is clear, and the stock launches nothing while it is set (fact 16).
 * -ENODEV without one. */
static int presence(void) {
	uint16_t pins;

	if (!rd(S1D_CARD_PINS, &pins))
		return -EIO;
	return (pins & 1) ? -ENODEV : 0;
}

/* After any failed transfer, a time-out's own operation 6 aside (A096B97C, fact 57): operation 6 and
 * the presence check, operation 7. A pending 6104 stays as it is: the reset is the next begin_op's. */
void hal_mmci_give_up(void) {
	uint16_t pins;

	if (!powered || !hal_s66_bridge_begin())
		return;
	if (abandon() && irq_off() && end_op())
		rd(S1D_CARD_PINS, &pins);
	hal_s66_bridge_end();
}

/* The start of an operation (facts 18, 53): presence, its events enabled, the controller idle. */
static int begin_op(uint16_t events) {
	uint16_t status;

	if (!irq_off())
		return -EIO;
	int ret = presence();
	if (ret == -ENODEV)
		end_op();
	if (ret < 0)
		return ret;
	if (!wr(S1D_CARD_IRQ_ACK, events) || !set_bits(S1D_CARD_IRQ_ENABLE, events, 0) ||
	        !rd(S1D_STATUS, &status))
		return -EIO;
	if ((status & 0x3F) == S1D_IDLE)
		return 0;
	if (!wr(S1D_START, S1D_START_RESET))
		return -EIO;
	return wait_clear(S1D_START, S1D_START_RESET, RESET_MS);
}

/* Mode, length, argument, index and start code in the stock's order (fact 19). */
static bool launch(unsigned int index, uint32_t arg, uint16_t start, bool data) {
	if (!set_bits(S1D_MODE, s1d_mode_bits(index), 6))
		return false;
	if (data && (!wr(S1D_LEN_LO, HAL_MMCI_BLOCK & 0xFF) || !wr(S1D_LEN_HI, HAL_MMCI_BLOCK >> 8)))
		return false;
	for (unsigned int i = 0; i < 4; i++)
		if (!wr((uint16_t)(S1D_ARG + 2 * i), (uint8_t)(arg >> (24 - 8 * i))))
			return false;
	return wr(S1D_INDEX, (uint16_t)index) && wr(S1D_START, start) && irq_on();
}

/*
 * Waits until 6008 shows all of want, then acknowledges as the stock's interrupt does; *events gets
 * what it showed. With done set, a function the controller has finished (6104 reads 0) ends the wait
 * without its events, as the stock's command does (fact 23). -ENODEV: the detect changed, which
 * fails a running operation at once (fact 60).
 */
static int wait_events(uint16_t want, bool done, uint16_t *events) {
	uint64_t start = hal_time_us();
	bool finished = false;

	for (;;) {
		uint16_t v, function = 1;
		if (!rd(S1D_CARD_IRQ_STATUS, &v))
			return -EIO;
		if (v & 0x0100) {
			hal_msleep(TICKS_MS(20));
			cd_changed = true;
			if (!acknowledge() || !end_op())
				return -EIO;
			return -ENODEV;
		}
		if ((v & want) == want || finished) {
			bool high = irq_line();
			if (!acknowledge())
				return -EIO;
			if (v & want)
				check_line(high, !irq_line());
			*events = v;
			return 0;
		}
		if (done && !rd(S1D_START, &function))
			return -EIO;
		finished = !function;
		uint64_t us = hal_time_us() - start;
		if (us > OP_MS * 1000u) {
			*events = v;
			return abandon() ? -ETIMEDOUT : -EIO;
		}
		if (us > SPIN_US && !finished)
			hal_msleep(1);
	}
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

/* Boot is before the display has brought the bridge up: the controller starts with the card's
 * power. */
int hal_mmci_init(void) {
	hal_gpio_config(IRQ_PIN, HAL_GPIO_MANUAL);
	return 0;
}

static bool set_field(uint16_t field) {
	clock_field = (uint8_t)field;
	return set_bits(S1D_CLOCK, field, 0xF0) && wr(S1D_START, S1D_START_CLOCK) &&
	       wait_clear(S1D_START, S1D_START_CLOCK, OP_MS) == 0;
}

static uint32_t system_khz(void) {
	return fw89_board()->card_bridge->clock_khz;
}

static uint32_t field_hz(uint16_t field) {
	static const uint16_t ratio[16] = {[3] = 4, [5] = 62, [9] = 130, [10] = 131, [14] = 255, [15] = 256};

	return system_khz() * 1000u / ratio[field >> 4];
}

uint32_t hal_mmci_set_clock(uint32_t hz) {
	uint16_t field = s1d_clock_field(system_khz(), hz <= 400000u ? ID_KHZ : hz / 1000u);

	if (!powered)
		return 0;
	if (field != clock_field) {
		if (!hal_s66_bridge_begin())
			return 0;
		bool ok = set_field(field);
		hal_s66_bridge_end();
		hal_log(HAL_LOG_INFO, "card: clock %lu Hz asked, 6100 field %x%s", (unsigned long)hz,
		        field >> 4, ok ? "" : " FAILED");
	}
	return field_hz(field);
}

/* A1395AE4: the controller on, reset, and the card's power. */
static bool controller_init(void) {
	return wr(S1D_CARD_CTRL, 0x0001) && wr(S1D_CARD_CTRL, 0x0009) &&
	       set_bits(S1D_START, S1D_START_RESET, 0) &&
	       wait_clear(S1D_START, S1D_START_RESET, OP_MS) == 0 && wr(S1D_CARD_POWER, 0x00E2) &&
	       set_bits(S1D_MODE, 0, 0x40);
}

/* A13956FC (operation 5), then operation 6: the state the stock's first command finds. */
static bool init_clocks(void) {
	bool ok = irq_off() && wr(S1D_START, S1D_START_RESET) && wait_clear(S1D_START, S1D_START_RESET, OP_MS) == 0 &&
	          wr(S1D_START, S1D_START_INIT) && wait_clear(S1D_START, S1D_START_INIT, OP_MS) == 0 &&
	          set_field(s1d_clock_field(system_khz(), ID_KHZ)) && set_bits(S1D_MODE, 1, 0) && end_op();
	return ok && abandon();
}

/* The registers whose values show how far a card start came, in one line for a user's log. */
static void log_start(const char *what) {
	static const uint16_t regs[] = {0x0000, 0x000E, 0x0012, 0x0014, S1D_CARD_CTRL, S1D_CARD_POWER,
	        S1D_CARD_PINS, S1D_CLOCK, S1D_MODE, S1D_STATUS};
	uint16_t v[sizeof(regs) / sizeof(regs[0])] = {0};

	for (unsigned int i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
		rd(regs[i], &v[i]);
	hal_log(HAL_LOG_INFO,
	        "card: %s: 0000=%04x pll %04x/%04x 0014=%04x 6000=%04x 6002=%04x 6004=%04x 6100=%04x "
	        "6102=%04x 6106=%04x line %d",
	        what, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], irq_line());
}

/* The bridge's wake with the controller's init, 50 ticks later the init clocks (facts 6, 11, 28). */
void hal_mmci_power_on(void) {
	static bool said;
	uint16_t pins = 1, id = 0;

	if (powered)
		return;
	if (!hal_s66_bridge_begin()) {
		if (!said)
			hal_log(HAL_LOG_WARN, "card: display bridge not up");
		said = true;
		return;
	}
	if (!hal_bridge_wake(HAL_BRIDGE_CARD)) {
		hal_s66_bridge_end();
		return;
	}
	bool ok = rd(0x0000, &id) && controller_init();
	burst_reads = (id & 3) >= 2;
	/* The panel may draw while the card's supply and the bridge settle: neither needs a register. */
	ok = hal_s66_bridge_yield(TICKS_MS(30)) && ok;
	ok = ok && wr(S1D_CARD_IRQ_ACK, 0xFFFF) && wr(S1D_CARD_IRQ_ENABLE, 0x0100) &&
	     set_bits(S1D_CLOCK, 0, 1) && set_bits(S1D_IRQ_CLEAR, 0, 0x80) && irq_on();
	ok = hal_s66_bridge_yield(TICKS_MS(50)) && ok;
	ok = ok && irq_off() && end_op() && rd(S1D_CARD_PINS, &pins) && init_clocks();
	if (ok)
		cd_high = pins & 1;
	log_start(ok ? "on" : "start FAILED");
	hal_s66_bridge_end();
	powered = ok;
	verbose = true;
	if (!ok)
		hal_mmci_power_off(false);
}

/* bridge_sleep (fact 8); without a working interrupt line only the card's supply goes. */
void hal_mmci_power_off(bool keep_vcc) {
	(void)keep_vcc;
	powered = false;
	if (!hal_bridge_awake() || !hal_s66_bridge_begin())
		return;
	set_bits(S1D_MODE, 0x40, 0);
	wr(S1D_CARD_POWER, 0x00FE);
	if (line != LINE_DEAD)
		hal_bridge_sleep(HAL_BRIDGE_CARD);
	hal_s66_bridge_end();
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

/* No card is a card that doesn't answer (hal/mmci.h). */
static int finish(int ret, bool command) {
	hal_s66_bridge_end();
	if (ret == -ENODEV)
		ret = -ETIMEDOUT;
	return ret < 0 ? fail_count(ret, command) : 0;
}

/* Reads the status once more for the log and ends an operation that failed without a time-out. */
static int fail_op(int ret, uint16_t status) {
	uint16_t function = 0;

	rd(S1D_START, &function);
	stats.failed_status = (uint32_t)function << 16 | status;
	end_op();
	return ret;
}

int hal_mmci_cmd(unsigned int index, uint32_t arg, enum hal_mmci_resp type, uint32_t resp[4]) {
	uint8_t bytes[16] = {0};
	uint32_t r[4] = {0};
	uint16_t start = s1d_start_code(index), events = 0, status = 0, pins;
	bool long_response = type == HAL_MMCI_RESP_LONG;

	if (!powered || !hal_s66_bridge_begin())
		return fail_count(-ETIMEDOUT, true);
	int ret = begin_op(0x0070);
	if (ret == 0)
		ret = launch(index, arg, start, false) ? wait_events(start & 0x0070, true, &events) : -EIO;
	/* The stock looks at DAT0 before it waits for the end of busy (fact 17). */
	if (ret == 0 && (start & S1D_START_BUSY) && !rd(S1D_CARD_PINS, &pins))
		ret = -EIO;
	if (ret == 0) {
		/* 6106 bits 3-0 fail the command: data CRC, no response in 64 clocks, response CRC, time
		   over (facts 23, 44). An R3 has no CRC, and the controller always flags it (fact 46). */
		uint16_t errors = type == HAL_MMCI_RESP_SHORT_NOCRC ? 0x0D : 0x0F;
		if (!rd(S1D_STATUS, &status))
			ret = -EIO;
		else if (type != HAL_MMCI_RESP_NONE && (status & errors))
			ret = fail_op((status & 0x02) && !(status & 0x05) ? -EILSEQ : -ETIMEDOUT, status);
		else if (!end_op())
			ret = -EIO;
	}
	if (ret == 0 && type != HAL_MMCI_RESP_NONE) {
		ret = response(long_response, bytes);
		s1d_unpack(bytes, long_response, r);
		if (ret == 0 && !s1d_response_matches(index, type, bytes))
			ret = -ETIMEDOUT;
	}
	if (resp)
		memcpy(resp, r, long_response ? sizeof(r) : sizeof(r[0]));
	if (verbose || (ret < 0 && ret != -ENODEV && ret != -ETIMEDOUT))
		hal_log(HAL_LOG_INFO, "card: CMD%u %08lx -> %d 6008=%04x 6106=%04x resp %02x %08lx", index,
		        (unsigned long)arg, ret, events, status, bytes[0], (unsigned long)r[0]);
	return finish(ret, true);
}

/* The end of a read or write: the response of its command (fact 25). */
static int data_response(uint32_t *r1) {
	uint8_t bytes[16] = {0};
	uint32_t r[4];
	int ret = response(false, bytes);

	s1d_unpack(bytes, false, r);
	if (r1)
		*r1 = r[0];
	return ret;
}

static void log_data(unsigned int index, uint32_t arg, unsigned int done, unsigned int blocks,
        int ret, uint16_t events, uint16_t status) {
	if (ret < 0) {
		/* What the controller and the card said: a card that refuses the command sends no data. */
		uint8_t bytes[16] = {0};
		uint32_t r[4];
		uint16_t now = 0;

		rd(S1D_STATUS, &now);
		response(false, bytes);
		s1d_unpack(bytes, false, r);
		hal_log(HAL_LOG_WARN,
		        "card: CMD%u %08lx block %u of %u -> %d 6008=%04x 6106=%04x/%04x resp %02x %08lx",
		        index, (unsigned long)arg, done, blocks, ret, events, status, now, bytes[0],
		        (unsigned long)r[0]);
		verbose = true; /* the commands that follow, until a transfer succeeds */
	} else if (verbose) {
		hal_log(HAL_LOG_INFO, "card: CMD%u %08lx block %u of %u -> 0 6008=%04x 6106=%04x", index,
		        (unsigned long)arg, done, blocks, events, status);
		verbose = false;
	}
}

static bool read_fifo(uint8_t *dst) {
	if (burst_reads)
		return hal_s66_bridge_read_bytes(S1D_FIFO, dst, HAL_MMCI_BLOCK);
	for (unsigned int i = 0; i < HAL_MMCI_BLOCK; i++) {
		uint16_t v;
		if (!rd(S1D_FIFO, &v))
			return false;
		dst[i] = (uint8_t)v;
	}
	return true;
}

/* A1395DD4 (fact 54). */
int hal_mmci_read(unsigned int index, uint32_t arg, void *buf, unsigned int blocks, uint32_t *r1) {
	uint8_t *dst = buf;
	uint16_t events = 0, status = 0;
	unsigned int b = 0;

	if (r1)
		*r1 = 0;
	if (!buf || blocks < 1 || blocks > HAL_MMCI_MAX_BLOCKS)
		return -EINVAL;
	if (!powered || !hal_s66_bridge_begin())
		return fail_count(-ETIMEDOUT, true);
	int ret = begin_op(S1D_EVENT_READ);
	if (ret == 0 &&
	        !launch(index, arg, S1D_START_COMMAND | S1D_START_RESPONSE | S1D_START_READ, true))
		ret = -EIO;
	while (ret == 0) {
		ret = wait_events(S1D_EVENT_READ, false, &events);
		if (ret < 0)
			break;
		if (!rd(S1D_STATUS, &status)) {
			ret = -EIO;
			break;
		}
		if ((status & 0x1F) != 0x10) {
			ret = fail_op(status & 0x08 ? -EILSEQ : -EIO, status);
			break;
		}
		if (!read_fifo(dst)) {
			ret = -EIO;
			break;
		}
		dst += HAL_MMCI_BLOCK;
		if (++b == blocks)
			break;
		if (!wr(S1D_START, S1D_START_READ) || !irq_on())
			ret = -EIO;
	}
	if (ret == 0)
		ret = end_op() ? data_response(r1) : -EIO;
	log_data(index, arg, b, blocks, ret, events, status);
	return finish(ret, false);
}

/* Whether the block sent before this is finished, by the last block's rule (fact 55, step 10). */
static bool sent(uint16_t events) {
	uint16_t function, pins;

	return !rd(S1D_START, &function) || !function || (events & S1D_EVENT_BUSY) ||
	       !rd(S1D_CARD_PINS, &pins) || (pins & 0x10);
}

/* A1396034 (fact 55). *done counts the blocks the controller took without an error. */
static int write_blocks(const uint8_t *src, unsigned int blocks, unsigned int *done,
        uint16_t *events, uint16_t *status) {
	int ret = wait_events(S1D_EVENT_RESPONSE, false, events);

	if (ret < 0)
		return ret;
	if (!rd(S1D_STATUS, status))
		return -EIO;
	if (*status & 0x06)
		return fail_op(-ETIMEDOUT, *status);
	for (unsigned int b = 0;; b++) {
		uint16_t function, pending;
		if (!rd(S1D_STATUS, status))
			return -EIO;
		if ((*status & 0x29) != 0x20)
			return fail_op(*status & 0x08 ? -EILSEQ : -EIO, *status);
		*done = b;
		if (!hal_s66_bridge_write_bytes(S1D_FIFO, src, HAL_MMCI_BLOCK))
			return -EIO;
		src += HAL_MMCI_BLOCK;
		if (!rd(S1D_START, &function) || !rd(S1D_CARD_IRQ_STATUS, &pending))
			return -EIO;
		if (((function | pending) & S1D_START_BUSY) &&
		        (ret = irq_on() ? wait_events(S1D_EVENT_BUSY, false, events) : -EIO) < 0)
			return ret;
		if (!wr(S1D_START, S1D_START_BUSY | S1D_START_WRITE) || !irq_on())
			return -EIO;
		if ((ret = wait_events(S1D_EVENT_SENT, false, events)) < 0)
			return ret;
		if (b + 1 == blocks)
			break;
	}
	if (!sent(*events) &&
	        (ret = irq_on() ? wait_events(S1D_EVENT_BUSY, false, events) : -EIO) < 0)
		return ret;
	/* Not in the stock, which never learns of a CRC error in the last block: the check it makes after
	   every other one. */
	if (!rd(S1D_STATUS, status))
		return -EIO;
	if ((*status & 0x29) != 0x20)
		return fail_op(*status & 0x08 ? -EILSEQ : -EIO, *status);
	*done = blocks;
	return end_op() ? 0 : -EIO;
}

int hal_mmci_write(
        unsigned int index, uint32_t arg, const void *buf, unsigned int blocks, uint32_t *r1) {
	uint16_t events = 0, status = 0;
	unsigned int done = 0;

	if (r1)
		*r1 = 0;
	if (!buf || blocks < 1 || blocks > HAL_MMCI_MAX_BLOCKS)
		return -EINVAL;
	if (!powered || !hal_s66_bridge_begin())
		return fail_count(-ETIMEDOUT, true);
	int ret = begin_op(S1D_EVENT_SENT | S1D_EVENT_BUSY | S1D_EVENT_RESPONSE);
	if (ret == 0)
		ret = launch(index, arg, s1d_start_code(index), true)
		              ? write_blocks(buf, blocks, &done, &events, &status)
		              : -EIO;
	if (ret == 0)
		ret = data_response(r1);
	log_data(index, arg, done, blocks, ret, events, status);
	return finish(ret, false);
}

/* 6004 bit 0, high without a card. A sleeping bridge can't be read: the last level. */
bool hal_mmci_cd_level(void) {
	uint16_t pins;

	if (!hal_bridge_awake() || !hal_s66_bridge_begin())
		return cd_high;
	if (rd(S1D_CARD_PINS, &pins))
		cd_high = pins & 1;
	hal_s66_bridge_end();
	return cd_high;
}

/*
 * Awake the detect's own flag and level tell, asleep the bridge's interrupt line, as in the stock
 * (fact 60): idle, only the detect is enabled in 600A. A line that calls although the level never
 * changed isn't trusted again.
 */
bool hal_mmci_cd_poll(void) {
	static bool woke_level;
	static unsigned int false_calls;
	bool changed = cd_changed, was = cd_high;
	uint16_t events = 0;

	if (hal_bridge_awake()) {
		changed |= hal_mmci_cd_level() != was;
		if (hal_s66_bridge_begin()) {
			if (rd(S1D_CARD_IRQ_STATUS, &events) && (events & 0x0100)) {
				changed = true;
				acknowledge();
				irq_on();
			}
			hal_s66_bridge_end();
		}
	} else if (line != LINE_DEAD && irq_line()) {
		changed = true;
		false_calls = cd_high == woke_level ? false_calls + 1 : 0;
		woke_level = cd_high;
		hal_log(HAL_LOG_INFO, "card: detect changed while the bridge slept (%u)", false_calls);
		if (false_calls >= LINE_TRIES) {
			line = LINE_DEAD;
			hal_log(HAL_LOG_WARN, "card: the interrupt line calls without a change: not used");
		}
	}
	cd_changed = false;
	return changed;
}

/* FW89 has no handler for the bridge's interrupt: platform/sd polls hal_mmci_cd_poll. */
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
