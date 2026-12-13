/* SPDX-License-Identifier: MIT */
/* PMB8875 I2C v1 polling, SGOLD D1094xx. See doc/hw/pmic-stock-writes.md. */
#define FW89_REGS_PMB8875
#include <board.h>
#include <pmb887x.h>
#include <hal/sgold.h>
#include <hal/os.h>
#include <hal/stm.h>

#define ADDRESS (FW89_BOARD_PMIC_I2C_ADDR << 1)
#define TX      (I2C_SYSCON_MOD_MASTER | I2C_SYSCON_TRX)

static bool wait_for(uint32_t bit) {
	uint32_t start = hal_stm_us();
	do {
		uint32_t state = I2C_SYSCON;
		if (state & (I2C_SYSCON_AL | I2C_SYSCON_IRQP))
			return false;
		if (state & bit)
			return true;
	} while (hal_stm_us() - start < 3000);
	return false;
}

static bool begin(uint8_t address, uint8_t reg) {
	I2C_SYSCON = TX;
	I2C_RTB = address | (reg << 8);
	I2C_SYSCON = TX | I2C_SYSCON_CI_2;
	I2C_WHBSYSCON = I2C_WHBSYSCON_SETBUM;
	return wait_for(I2C_SYSCON_IRQD);
}

static bool finish(bool ok) {
	I2C_WHBSYSCON = I2C_WHBSYSCON_CLRBUM;
	I2C_WHBSYSCON = I2C_WHBSYSCON_CLRIRQE | I2C_WHBSYSCON_CLRIRQD |
	                I2C_WHBSYSCON_CLRIRQP | I2C_WHBSYSCON_CLRAL;
	return ok;
}

static bool read_bytes(uint8_t address, uint8_t reg, uint8_t *dst, unsigned n) {
	if (!begin(address, reg))
		return finish(false);
	I2C_SYSCON &= ~I2C_SYSCON_CI;
	I2C_WHBSYSCON = I2C_WHBSYSCON_SETRSC;
	I2C_RTB = address | 1;
	if (!wait_for(I2C_SYSCON_IRQD))
		return finish(false);
	I2C_WHBSYSCON = I2C_WHBSYSCON_CLRTRX;
	for (unsigned i = 0; i < n; i++) {
		if (i + 1 == n) {
			I2C_WHBSYSCON = I2C_WHBSYSCON_SETSTP;
			I2C_WHBSYSCON = I2C_WHBSYSCON_SETACKDIS;
		}
		I2C_WHBSYSCON = I2C_WHBSYSCON_CLRIRQD;
		if (!wait_for(I2C_SYSCON_IRQD))
			return finish(false);
		dst[i] = I2C_RTB;
	}
	return finish(true);
}

static bool light_write(uint8_t reg, uint8_t value) {
	bool m75 = fw89_board_is(FW89_PHONE_M75);
	bool sirius = m75 || fw89_board_is(FW89_PHONE_CX75);
	if (!((reg == 0x0c && value == 6) ||
	            (reg == 0x12 && (value == 0 || value == (m75 ? 0x20 : 0x40))) ||
	            (reg == 0x13 && sirius && value == 0) ||
	            (reg == 0x14 && (value == 0 || value == (sirius ? 0x38 : 0x20)))))
		return false;
	if (!begin(ADDRESS, reg))
		return finish(false);
	I2C_SYSCON &= ~I2C_SYSCON_CI;
	I2C_RTB = value;
	return finish(wait_for(I2C_SYSCON_IRQD));
}

static hal_mutex_t bus_lock;
static bool ready;

static void acquire(void) {
	hal_irqstate_t state = hal_irq_save();
	if (!ready) {
		hal_mutex_init(&bus_lock);
		ready = true;
	}
	hal_irq_restore(state);
	hal_mutex_lock(&bus_lock);
	GPIO_PIN(28) = 0x1011;
	GPIO_PIN(29) = 0x1011;
	I2C_CLC = 0x100;
	I2C_BUSCON = 0xa0007e11;
}

static void release(void) {
	I2C_SYSCON = I2C_SYSCON_MOD_MASTER;
	I2C_BUSCON = 0;
	I2C_CLC = 1;
	hal_mutex_unlock(&bus_lock);
}

bool hal_sgold_light(bool on) {
	acquire();
	uint8_t id;
	bool m75 = fw89_board_is(FW89_PHONE_M75);
	bool sirius = m75 || fw89_board_is(FW89_PHONE_CX75);
	bool ok = read_bytes(ADDRESS, 0, &id, 1) && id == (sirius ? 0x94 : 0xfc) &&
	          light_write(0x0c, 6);
	if (ok && sirius) {
		ok = light_write(0x12, 0) && light_write(0x13, 0) && light_write(0x14, 0);
		if (ok && on)
			ok = light_write(0x14, 0x38) && light_write(0x12, m75 ? 0x20 : 0x40);
	} else if (ok) {
		ok = light_write(0x12, on ? 0x40 : 0) && light_write(0x14, on ? 0x20 : 0);
	}
	release();
	return ok;
}

/* Stock S66 polling transfer, doc/hw/pmic-stock-writes.md. */
bool hal_s66_power_off(void) {
	if (!fw89_board_is(FW89_PHONE_S66))
		return false;

	uint8_t id;
	acquire();
	bool ok = read_bytes(ADDRESS, 0, &id, 1) && id == 0xfc;
	if (ok) {
		I2C_SYSCON = TX;
		I2C_RTB = ADDRESS | (0x0eu << 8) | (0x14u << 16);
		I2C_SYSCON = TX | I2C_SYSCON_CI_3;
		I2C_WHBSYSCON = I2C_WHBSYSCON_SETBUM;
		ok = wait_for(I2C_SYSCON_IRQD) &&
		     ((I2C_SYSCON & I2C_SYSCON_CO) >> I2C_SYSCON_CO_SHIFT) == 3;
		I2C_WHBSYSCON = I2C_WHBSYSCON_CLRBUM;
		ok = ok && wait_for(I2C_SYSCON_IRQE);
		I2C_WHBSYSCON = I2C_WHBSYSCON_CLRIRQD;
		I2C_WHBSYSCON = I2C_WHBSYSCON_CLRIRQE;
	}
	release();
	return ok;
}

#ifdef FW89_SK65
/* SK65 COP8 expander. Caller polls the active-low event line from the
 * input thread. Neither the IRQ path nor the display waits in this loop. */
bool hal_sk65_init(void) {
	GPIO_PIN(3) = 3;
	GPIO_PIN(5) = 3;
	GPIO_PIN(7) = 3;
	GPIO_PIN(40) = 0x500;
	hal_udelay(1);
	GPIO_PIN(40) = 0x700;
	hal_msleep(21);
	uint8_t status;
	acquire();
	bool ok = read_bytes(0xa2, 0xd0, &status, 1);
	release();
	return ok;
}

bool hal_sk65_read(uint8_t events[16]) {
	if (GPIO_PIN(7) & GPIO_DATA) {
		events[0] = 0;
		return true;
	}
	acquire();
	bool ok = read_bytes(0xa2, 0x20, events, 16);
	release();
	return ok;
}
#endif
