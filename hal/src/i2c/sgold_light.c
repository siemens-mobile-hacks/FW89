/* SPDX-License-Identifier: MIT */
/* PMB8875 I2C v1 polling, SGOLD D1094xx. See doc/hw/pmic-stock-writes.md. */
#define FW89_REGS_PMB8875
#include <board.h>
#include <pmb887x.h>
#include <hal/sgold.h>
#include <hal/os.h>
#include <hal/stm.h>

#include "sgold_stop.h"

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

/* S66 PMIC, doc/hw/pmic-stock-writes.md. RTB access advances the
 * transfer. Clearing IRQD alone is not the receive handshake. */
static bool s66_transfer(uint8_t reg, uint8_t *value, bool read) {
	const char *phase = "register";
	if (!begin(ADDRESS, reg))
		goto fail;
	uint32_t status = I2C_SYSCON;
	if ((status & (I2C_SYSCON_CO | I2C_SYSCON_LRB)) != (2u << I2C_SYSCON_CO_SHIFT))
		goto fail;
	I2C_SYSCON &= ~I2C_SYSCON_CI;
	if (read) {
		phase = "read address";
		I2C_WHBSYSCON = I2C_WHBSYSCON_SETRSC;
		I2C_RTB = ADDRESS | 1;
		if (!wait_for(I2C_SYSCON_IRQD))
			goto fail;
		status = I2C_SYSCON;
		if ((status & (I2C_SYSCON_CO | I2C_SYSCON_LRB)) != (1u << I2C_SYSCON_CO_SHIFT))
			goto fail;
		I2C_WHBSYSCON = I2C_WHBSYSCON_CLRTRX;
		I2C_WHBSYSCON = I2C_WHBSYSCON_SETSTP;
		I2C_WHBSYSCON = I2C_WHBSYSCON_SETACKDIS;
		I2C_SYSCON &= ~I2C_SYSCON_CI;
		(void)I2C_RTB;
	} else {
		I2C_RTB = *value;
	}
	phase = read ? "receive" : "transmit";
	if (!wait_for(I2C_SYSCON_IRQD))
		goto fail;
	status = I2C_SYSCON;
	if ((status & I2C_SYSCON_CO) != (1u << I2C_SYSCON_CO_SHIFT) ||
	        (!read && (status & I2C_SYSCON_LRB)))
		goto fail;
	if (read) {
		I2C_SYSCON |= I2C_SYSCON_INT;
		*value = I2C_RTB;
		I2C_SYSCON &= ~I2C_SYSCON_INT;
	}
	phase = "stop";
	if (!s66_stop())
		goto fail;
	I2C_WHBSYSCON = I2C_WHBSYSCON_CLRIRQE;
	I2C_WHBSYSCON = I2C_WHBSYSCON_CLRIRQD;
	return true;
fail:
	status = I2C_SYSCON;
	finish(false);
	hal_log(HAL_LOG_WARN, "S66 PMIC reg=%02x %s failed, SYSCON=%08x", reg, phase, (unsigned)status);
	return false;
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
	            (reg == 0x13 && fw89_board_is(FW89_PHONE_S66) && (value == 0 || value == 0x40)) ||
	            (reg == 0x14 && (value == 0 || value == (sirius ? 0x38 : 0x20)))))
		return false;
	if (fw89_board_is(FW89_PHONE_S66))
		return s66_transfer(reg, &value, false);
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

#if defined(FW89_S66_PULSE) || defined(FW89_S66_RAM_LIGHT)
/* S66 RAM diagnostic only. See doc/hw/pmic-stock-writes.md. */
static bool matches(uint8_t reg, uint8_t expected) {
	uint8_t value;
	if (!s66_transfer(reg, &value, true))
		return false;
	if (value == expected)
		return true;
	hal_log(HAL_LOG_WARN, "S66 light %02x=%02x expected=%02x", reg, value, expected);
	return false;
}

static bool s66_restore(void) {
	/* Even an unacknowledged transfer may have reached the PMIC. Execute
	 * every cleanup step once, regardless of any earlier failure. */
	uint8_t restore = 9;
	bool first = light_write(0x12, 0);
	bool second = light_write(0x13, 0);
	bool off = s66_transfer(7, &restore, false);
	bool verified = matches(7, 9) && matches(0x12, 0) && matches(0x13, 0);
	return first && second && off && verified;
}

static bool s66_enable(void) {
	bool verified = matches(0, 0xfc) && matches(7, 9) &&
	             light_write(0x0c, 6) && light_write(0x12, 0) && light_write(0x13, 0) &&
	             light_write(0x14, 0) && matches(0x0c, 6) && matches(0x12, 0) &&
	             matches(0x13, 0) && matches(0x14, 0) && light_write(0x14, 0x20);
	if (verified) {
		hal_msleep(300);
		verified = matches(0, 0xfc) && matches(7, 9) && matches(0x14, 0x20);
	}
	if (!verified) {
		hal_log(HAL_LOG_WARN, "S66 light skipped, no supply write");
		return false;
	}
#ifdef FW89_S66_PULSE
	hal_log(HAL_LOG_INFO, "S66 pulse ID=fc 07=09 0c=06 12=00 13=00 14=20, 3 seconds");
#endif
	uint8_t enable = 0x0d;
	bool lit = s66_transfer(7, &enable, false) && matches(7, 0x0d) &&
	           light_write(0x12, 0x40) && light_write(0x13, 0x40) &&
	           matches(0x12, 0x40) && matches(0x13, 0x40) && matches(0x14, 0x20);
	if (!lit) {
		bool restored = s66_restore();
		hal_log(HAL_LOG_WARN, "S66 enable failed restored=%d", restored);
	}
	return lit;
}

#ifdef FW89_S66_PULSE
bool hal_s66_light_pulse(void) {
	if (!fw89_board_is(FW89_PHONE_S66))
		return false;
	acquire();
	bool lit = s66_enable();
	if (lit)
		hal_msleep(3000);
	bool clean = lit && s66_restore();
	release();
	hal_log(lit && clean ? HAL_LOG_INFO : HAL_LOG_WARN,
	        "S66 pulse active=%d restored=%d", lit, clean);
	return lit && clean;
}
#else
/* Only a successful initial enable lets the key thread arm idle/wake.
 * Latch a fault to prevent automatic retries after any failed transaction. */
static volatile bool armed;
static bool active, failed, shutting_down;

bool hal_s66_light_armed(void) {
	return armed;
}

static bool s66_set(bool on) {
	if (failed || shutting_down)
		return false;
	if (active == on)
		return true;
	bool ok = on ? s66_enable() : s66_restore();
	if (!ok) {
		failed = true;
		armed = false;
		hal_log(HAL_LOG_WARN, "S66 backlight %s failed", on ? "enable" : "restore");
		return false;
	}
	active = on;
	armed = true;
	hal_log(HAL_LOG_INFO, "S66 backlight %s", on ? "on 07=0d 12=40 13=40" : "off 07=09 12=00 13=00");
	return true;
}
#endif
#endif

bool hal_sgold_light(bool on) {
	acquire();
#ifdef FW89_S66_RAM_LIGHT
	if (fw89_board_is(FW89_PHONE_S66)) {
		bool ok = s66_set(on);
		release();
		return ok;
	}
#endif
	uint8_t id;
	bool m75 = fw89_board_is(FW89_PHONE_M75);
	bool sirius = m75 || fw89_board_is(FW89_PHONE_CX75);
	bool ok;
	if (fw89_board_is(FW89_PHONE_S66)) {
		ok = s66_transfer(0, &id, true);
		if (ok) {
			ok = id == 0xfc;
			hal_log(ok ? HAL_LOG_INFO : HAL_LOG_WARN, "S66 light PMIC ID=%02x expected=fc", id);
		}
	} else {
		ok = read_bytes(ADDRESS, 0, &id, 1) && id == (sirius ? 0x94 : 0xfc);
	}
	if (ok)
		ok = light_write(0x0c, 6);
	if (ok && fw89_board_is(FW89_PHONE_S66)) {
		/* S66 stock starts dark, then enables the master before both PWM channels. */
		ok = light_write(0x12, 0) && light_write(0x13, 0) && light_write(0x14, 0);
		if (ok && on)
			ok = light_write(0x14, 0x20) && light_write(0x12, 0x40) && light_write(0x13, 0x40);
		if (ok && on) {
			uint8_t supply, pwm1, pwm2, control;
			if (s66_transfer(7, &supply, true)) {
				hal_log(HAL_LOG_INFO, "S66 light supply 07=%02x", supply);
				if (s66_transfer(0x12, &pwm1, true) && s66_transfer(0x13, &pwm2, true) &&
				        s66_transfer(0x14, &control, true))
					hal_log(HAL_LOG_INFO, "S66 light read 07=%02x 12=%02x 13=%02x 14=%02x",
					        supply, pwm1, pwm2, control);
			}
		}
	} else if (ok && sirius) {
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

	acquire();
#ifdef FW89_S66_RAM_LIGHT
	/* Serialize the final light restore and POWER write with idle/wake.
	 * A key already waiting on the bus lock must not relight the panel. */
	if (!s66_set(false))
		hal_log(HAL_LOG_WARN, "S66: backlight off unconfirmed");
	shutting_down = true;
	armed = false;
	bool ok = matches(0, 0xfc);
#else
	uint8_t id;
	bool ok = read_bytes(ADDRESS, 0, &id, 1) && id == 0xfc;
#endif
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

/* Fixed mono route. The caller cannot request arbitrary register writes. */
static bool mono_path(bool on, int *failed_reg) {
	static const uint8_t enable[][2] = {{0x5b, 0x72}, {0x5c, 0x72}, {0x5a, 3}, {0x59, 0x30},
	        {0x52, 0x72}, {0x4f, 3}, {0x42, 2}, {0x50, 0x83}};
	static const uint8_t disable[][2] = {{0x50, 0xb9}, {0x42, 0}, {0x52, 0}, {0x4f, 0}};
	const uint8_t (*pairs)[2] = on ? enable : disable;
	unsigned n = on ? sizeof(enable) / sizeof(*enable) : sizeof(disable) / sizeof(*disable);
	bool ok = true;
	for (unsigned i = 0; i < n; ++i) {
		uint8_t value = pairs[i][1];
		if (!s66_transfer(pairs[i][0], &value, false)) {
			if (ok)
				*failed_reg = pairs[i][0];
			ok = false;
			if (on)
				break;
		}
	}
	return ok;
}

static void audio_pins(bool on) {
	for (unsigned pin = 31; pin <= 34; ++pin) {
		uint32_t parked = pin == 32 ? 0x0100 : 0x0500;
		if (on)
			GPIO_PIN(pin) = 0x8000 | parked;
		GPIO_PIN(pin) = on ? (pin == 32 ? 0x2001 : 0x2410) : parked;
	}
}

bool hal_s66_speaker(bool on) {
	if (!fw89_board_is(FW89_PHONE_S66))
		return false;
	acquire();
#ifdef FW89_S66_RAM_LIGHT
	if (shutting_down) {
		release();
		return false;
	}
#endif
	uint8_t id = 0, r50 = 0, r42 = 0;
	int failed_reg = -1, unused = -1;
	bool id_ok = s66_transfer(0, &id, true);
	bool ok = id_ok && id == 0xfc;
	if (ok) {
		if (on)
			audio_pins(true);
		ok = mono_path(on, &failed_reg);
		if (on && !ok)
			mono_path(false, &unused);
	}
	if (!on || !ok)
		audio_pins(false);
	bool read_back = id_ok && s66_transfer(0x50, &r50, true) && s66_transfer(0x42, &r42, true);
	release();
	hal_log(ok ? HAL_LOG_INFO : HAL_LOG_WARN,
	        "S66 speaker %s ok=%d id=%02x/%d failed_reg=%d 50=%02x 42=%02x readback=%d", on ? "on" : "off",
	        ok, id, id_ok, failed_reg, r50, r42, read_back);
	return ok;
}
