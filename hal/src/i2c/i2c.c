/* SPDX-License-Identifier: MIT */
/*
 * Polled I2C v2 master after the bsp's validated lib/i2c-v2.c: the controller packs up to four
 * bytes per TXD/RXD word, asks for each word with a request bit in RIS and reports the end of
 * the packet, NACK and errors in PIRQSS/ERRIRQSS.
 *
 * In RAM-boot images every write to the PMIC passes the stock allow-list first (pmic-allow.h):
 * this is the only way to the bus, so nothing above can get around it.
 */
#include <errno.h>
#include <stdbool.h>

#include <hal/i2c.h>
#include "../camera/camera_bus.h"
#include <hal/os.h>
#include <pmb887x.h>

#ifdef FW89_RAMBOOT
#include <board.h>
#include <hal/pmic.h>

#include "../pmic/pmic-allow.h"
#endif

#define TIMEOUT_US 20000u

#define STATUS_CLEAR   0x3F
#define PROTOCOL_CLEAR 0x7F
#define ERROR_CLEAR    0x0F
#define REQUESTS       (I2C_RIS_LSREQ_INT | I2C_RIS_SREQ_INT | I2C_RIS_LBREQ_INT | I2C_RIS_BREQ_INT)

static hal_mutex_t lock;
static bool initialized;
static volatile bool camera_selected; /* the camera has the controller, perhaps in part */

static void status_clear(void) {
	I2C_ICR = STATUS_CLEAR;
	I2C_PIRQSC = PROTOCOL_CLEAR;
	I2C_ERRIRQSC = ERROR_CLEAR;
}

static bool failed(void) {
	return (I2C_PIRQSS & (I2C_PIRQSS_NACK | I2C_PIRQSS_AL)) != 0 || I2C_ERRIRQSS != 0;
}

/*
 * Every wait takes the time before it looks at the controller and gives up only after a look that
 * began past the deadline: a thread held off longer than TIMEOUT_US (by a higher priority or an
 * interrupt) still sees the transfer that finished meanwhile, instead of a false timeout.
 */
static bool late(uint64_t start) {
	return hal_time_us() - start >= TIMEOUT_US;
}

static void abort_transfer(void) {
	uint64_t start = hal_time_us();

	I2C_ENDDCTRL = I2C_ENDDCTRL_SETEND;
	for (;;) {
		bool past = late(start);

		if ((I2C_BUSSTAT & I2C_BUSSTAT_BS) == I2C_BUSSTAT_BS_FREE || past)
			break;
	}
	I2C_RUNCTRL = 0;
	I2C_RUNCTRL = I2C_RUNCTRL_RUN;
	status_clear();
}

/* The pending request bits, 0 on NACK/error, -1 on timeout. */
static int32_t request_wait(void) {
	uint64_t start = hal_time_us();

	for (;;) {
		bool past = late(start);
		uint32_t request = I2C_RIS & REQUESTS;

		if (request != 0)
			return (int32_t)request;
		if (failed())
			return 0;
		if (past)
			return -1;
	}
}

static int end_wait(void) {
	uint64_t start = hal_time_us();

	for (;;) {
		bool past = late(start);
		/* One read for both: a NACK and the end set between two reads looked like success. */
		uint32_t protocol = I2C_PIRQSS;

		if ((protocol & (I2C_PIRQSS_NACK | I2C_PIRQSS_AL)) != 0 || I2C_ERRIRQSS != 0)
			return -EIO;
		if ((protocol & I2C_PIRQSS_TX_END) != 0)
			return 0;
		if (past)
			return -ETIMEDOUT;
	}
}

static int finish(int ret) {
	if (ret == 0)
		status_clear();
	else
		abort_transfer();
	return ret;
}

static void primary_pins(void) {
	GPIO_PIN(GPIO_I2C_SCL) =
	        GPIO_IS_ALT0 | GPIO_OS_ALT0 | GPIO_PPEN_OPENDRAIN | GPIO_PS_ALT | GPIO_DIR_IN;
	GPIO_PIN(GPIO_I2C_SDA) =
	        GPIO_IS_ALT0 | GPIO_OS_ALT0 | GPIO_PPEN_OPENDRAIN | GPIO_PS_ALT | GPIO_DIR_IN;
}

static void primary_controller(void) {
	I2C_CLC = 10u << MOD_CLC_RMC_SHIFT;
	I2C_RUNCTRL = 0;
	I2C_ADDRCFG = I2C_ADDRCFG_MnS | I2C_ADDRCFG_SONA | I2C_ADDRCFG_SOPE;
	I2C_FIFOCFG = I2C_FIFOCFG_RXBS_1_WORD | I2C_FIFOCFG_TXBS_1_WORD | I2C_FIFOCFG_RXFA_1 |
	              I2C_FIFOCFG_RXFC | I2C_FIFOCFG_TXFC;
	I2C_FDIVCFG = (0x0Au << I2C_FDIVCFG_DEC_SHIFT) | (1u << I2C_FDIVCFG_INC_SHIFT);
	I2C_RUNCTRL = I2C_RUNCTRL_RUN;
}

int hal_i2c_init(void) {
	if (initialized)
		return 0;
	hal_mutex_init(&lock);
	primary_pins();
	primary_controller();
	I2C_IMSC = 0;
	status_clear();
	initialized = true;
	return 0;
}

/* The address byte, then prefix (0 or 1 byte), then data. */
static int write_locked(
        uint8_t addr, const uint8_t *prefix, size_t nprefix, const uint8_t *data, size_t n) {
	size_t total = 1 + nprefix + n, sent = 0;

	status_clear();
	I2C_TPSCTRL = total;
	while (sent < total) {
		int32_t request = request_wait();

		if (request <= 0)
			return finish(request == 0 ? -EIO : -ETIMEDOUT);
		uint32_t word = 0;
		for (unsigned int i = 0; i < 4 && sent < total; i++, sent++) {
			uint8_t byte = sent == 0         ? (uint8_t)(addr << 1)
			               : sent <= nprefix ? prefix[sent - 1]
			                                 : data[sent - 1 - nprefix];
			word |= (uint32_t)byte << (i * 8);
		}
		I2C_TXD = word;
		I2C_ICR = (uint32_t)request;
	}
	return finish(end_wait());
}

static int read_locked(uint8_t addr, uint8_t *data, size_t n) {
	size_t got = 0;
	bool receiving = false;
	uint64_t start;

	status_clear();
	I2C_MRPSCTRL = n;
	I2C_TPSCTRL = 1;
	int32_t request = request_wait();
	if (request <= 0)
		return finish(request == 0 ? -EIO : -ETIMEDOUT);
	I2C_TXD = (uint32_t)(addr << 1) | 1;
	I2C_ICR = (uint32_t)request;

	start = hal_time_us();
	for (;;) {
		bool past = late(start);
		uint32_t protocol = I2C_PIRQSS;

		if ((protocol & (I2C_PIRQSS_NACK | I2C_PIRQSS_AL)) != 0 || I2C_ERRIRQSS != 0)
			return finish(-EIO);
		if ((protocol & I2C_PIRQSS_RX) != 0)
			receiving = true;
		uint32_t req = I2C_RIS & REQUESTS;
		if (receiving && req != 0 && (I2C_FFSSTAT & I2C_FFSSTAT_FFS) != 0 && got < n) {
			uint32_t word = I2C_RXD;

			for (unsigned int i = 0; i < 4 && got < n; i++)
				data[got++] = (uint8_t)(word >> (i * 8));
			I2C_ICR = req;
		}
		if (got == n && (protocol & I2C_PIRQSS_TX_END) != 0)
			return finish((I2C_RPSSTAT & I2C_RPSSTAT_RPS) == n ? 0 : -EIO);
		if (past)
			return finish(-ETIMEDOUT);
	}
}

#ifdef FW89_RAMBOOT
/* data[0] is the register; the PMIC increments it for each further byte. */
static int pmic_gate(uint8_t addr, const uint8_t *data, size_t n) {
	if (addr != FW89_BOARD_PMIC_I2C_ADDR)
		return 0;
	if (n > 1 && hal_pmic_type() == HAL_PMIC_TYPE_NONE) {
		hal_log(HAL_LOG_ERR, "pmic: refused 0x%02x (the PMIC's identification wasn't read)",
		        data[0]);
		return -EPERM;
	}
	for (size_t i = 1; i < n; i++) {
		uint8_t reg = (uint8_t)(data[0] + i - 1);

		if (!hal_pmic_allowed(hal_pmic_id(), reg, data[i])) {
			hal_log(HAL_LOG_ERR, "pmic: refused 0x%02x = 0x%02x (not a stock write)", reg, data[i]);
			return -EPERM;
		}
	}
	return 0;
}
#else
static int pmic_gate(uint8_t addr, const uint8_t *data, size_t n) {
	(void)addr;
	(void)data;
	(void)n;
	return 0;
}
#endif

int hal_i2c_write(uint8_t addr, const uint8_t *data, size_t n) {
	if (!initialized)
		return -EINVAL;
	int ret = pmic_gate(addr, data, n);
	if (ret < 0)
		return ret;
	hal_mutex_lock(&lock);
	ret = write_locked(addr, NULL, 0, data, n);
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_i2c_read_reg(uint8_t addr, uint8_t reg, uint8_t *data, size_t n) {
	if (!initialized)
		return -EINVAL;
	hal_mutex_lock(&lock);
	int ret = write_locked(addr, NULL, 0, &reg, 1);
	if (ret == 0 && n != 0)
		ret = read_locked(addr, data, n);
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_i2c_write_reg(uint8_t addr, uint8_t reg, uint8_t value) {
	if (!initialized)
		return -EINVAL;
	const uint8_t data[] = {reg, value};
	int ret = pmic_gate(addr, data, 2);
	if (ret < 0)
		return ret;
	hal_mutex_lock(&lock);
	ret = write_locked(addr, &reg, 1, &value, 1);
	hal_mutex_unlock(&lock);
	return ret;
}

static void select_pin(unsigned pin, uint32_t config) {
	GPIO_PIN(pin) |= 0x8000;
	GPIO_PIN(pin) = config;
}

int hal_i2c_write_reg_panic(uint8_t addr, uint8_t reg, uint8_t value) {
#ifdef FW89_RAMBOOT
	/* Nothing but a register's zero, and only where the gate lets RAM boots write. */
	const uint8_t data[] = {reg, value};
	if (value || pmic_gate(addr, data, 2) < 0)
		return -EPERM;
#endif
	if (!initialized)
		return -EINVAL;
	if ((I2C_BUSSTAT & I2C_BUSSTAT_BS) != I2C_BUSSTAT_BS_FREE)
		abort_transfer();
	if (camera_selected) {
		I2C_RUNCTRL = 0;
		primary_pins();
		select_pin(52, 0x8000);
		select_pin(54, 0x8000);
		primary_controller();
		camera_selected = false;
	}
	return write_locked(addr, &reg, 1, &value, 1);
}

/* A057AC1C and i2c_init A04F956C. Keep the PMIC pair parked only for one register transfer.
 * The two-byte Micron read holds the bus between packets, then needs an explicit STOP. */
int camera_transfer(uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n) {
	if (!initialized || !((addr == 0x30 && n == 1) || (addr == 0x5d && n == 2)))
		return -EINVAL;
	hal_mutex_lock(&lock);
	uint32_t scl = GPIO_PIN(GPIO_I2C_SCL), sda = GPIO_PIN(GPIO_I2C_SDA);
	uint32_t cam_scl = GPIO_PIN(54), cam_sda = GPIO_PIN(52);
	uint32_t clc = I2C_CLC, config = I2C_ADDRCFG, div = I2C_FDIVCFG, fifo = I2C_FIFOCFG;
	bool hold = read && addr == 0x5d;
	camera_selected = true;
	I2C_RUNCTRL = 0;
	select_pin(52, 0x1222);
	select_pin(54, 0x1244);
	select_pin(GPIO_I2C_SCL, 0x8000);
	select_pin(GPIO_I2C_SDA, 0x8000);
	I2C_CLC = 0x400;
	I2C_ADDRCFG = hold ? 0x80000 : 0x280000;
	I2C_FIFOCFG = 0x30022;
	I2C_FDIVCFG = 0x4003d;
	I2C_RUNCTRL = I2C_RUNCTRL_RUN;
	int ret = write_locked(addr, &reg, 1, data, read ? 0 : n);
	if (!ret && read)
		ret = read_locked(addr, data, n);
	if (hold && !ret) {
		I2C_ENDDCTRL = I2C_ENDDCTRL_SETEND;
		uint64_t start = hal_time_us();
		for (;;) {
			bool past = late(start);

			if ((I2C_BUSSTAT & I2C_BUSSTAT_BS) == I2C_BUSSTAT_BS_FREE)
				break;
			if (past) {
				ret = finish(-ETIMEDOUT);
				break;
			}
		}
	}
	I2C_RUNCTRL = 0;
	select_pin(GPIO_I2C_SCL, scl);
	select_pin(GPIO_I2C_SDA, sda);
	select_pin(52, cam_sda);
	select_pin(54, cam_scl);
	I2C_CLC = clc;
	I2C_ADDRCFG = config;
	I2C_FIFOCFG = fifo;
	I2C_FDIVCFG = div;
	I2C_RUNCTRL = I2C_RUNCTRL_RUN;
	camera_selected = false;
	status_clear();
	hal_mutex_unlock(&lock);
	return ret;
}
