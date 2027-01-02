/* SPDX-License-Identifier: MIT */
/* PMB8875 I2C v1 polling, SGOLD D1094xx. See doc/hw/pmic-stock-writes.md. */
#define FW89_REGS_PMB8875
#include <errno.h>
#include <board.h>
#include <pmb887x.h>
#include <hal/sgold.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/ringin.h>
#include <hal/vibra.h>
#include <hal/stm.h>

#include "sgold_stop.h"

#define ADDRESS (FW89_BOARD_PMIC_I2C_ADDR << 1)
#define TX      (I2C_SYSCON_MOD_MASTER | I2C_SYSCON_TRX)

static bool wait_for(uint32_t bit) {
	uint32_t start = hal_stm_us();
	for (;;) {
		bool late = hal_stm_us() - start >= 3000;
		uint32_t state = I2C_SYSCON;
		if (state & (I2C_SYSCON_AL | I2C_SYSCON_IRQP))
			return false;
		if (state & bit)
			return true;
		if (late)
			return false;
	}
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

/* The audio registers as last written; start_image() writes them all first. */
#define AUDIO_FIRST 0x40u
static uint8_t audio_shadow[HAL_SGOLD_AUDIO_REGS];

/* S66 PMIC, doc/hw/pmic-stock-writes.md. RTB access advances the
 * transfer. Clearing IRQD alone is not the receive handshake. */
static bool quiet; /* a panic: the log may be held */

static bool s66_transfer(uint8_t reg, uint8_t *value, bool read) {
	static int said = -1; /* the register whose failure was logged: once until it works again */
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
	if (said == reg)
		said = -1;
	if (!read && reg >= AUDIO_FIRST && reg < AUDIO_FIRST + sizeof(audio_shadow))
		audio_shadow[reg - AUDIO_FIRST] = *value;
	return true;
fail:
	status = I2C_SYSCON;
	finish(false);
	if (said != reg && !quiet) {
		hal_log(HAL_LOG_WARN, "S66 PMIC reg=%02x %s failed, SYSCON=%08x", reg, phase,
		        (unsigned)status);
		said = reg;
	}
	return false;
}

#ifdef FW89_SK65
/* The COP8 uses the controller's four-byte receive buffer (doc/hw/sgold-sk65.md fact 10). */
static bool read_bytes(uint8_t address, uint8_t reg, uint8_t *dst, unsigned n) {
	if (!begin(address, reg))
		return finish(false);
	if ((I2C_SYSCON & (I2C_SYSCON_CO | I2C_SYSCON_LRB)) != (2u << I2C_SYSCON_CO_SHIFT))
		return finish(false);
	I2C_SYSCON &= ~I2C_SYSCON_CI;
	I2C_WHBSYSCON = I2C_WHBSYSCON_SETRSC;
	I2C_RTB = address | 1;
	if (!wait_for(I2C_SYSCON_IRQD))
		return finish(false);
	if ((I2C_SYSCON & (I2C_SYSCON_CO | I2C_SYSCON_LRB)) != (1u << I2C_SYSCON_CO_SHIFT))
		return finish(false);
	while (n) {
		unsigned count = n < 4 ? n : 4;
		I2C_WHBSYSCON = I2C_WHBSYSCON_CLRTRX;
		if (count == n) {
			I2C_WHBSYSCON = I2C_WHBSYSCON_SETSTP;
			I2C_WHBSYSCON = I2C_WHBSYSCON_SETACKDIS;
		}
		I2C_SYSCON = (I2C_SYSCON & ~I2C_SYSCON_CI) | ((count - 1) << I2C_SYSCON_CI_SHIFT);
		(void)I2C_RTB;
		if (!wait_for(I2C_SYSCON_IRQD))
			return finish(false);
		if ((I2C_SYSCON & I2C_SYSCON_CO) != (count << I2C_SYSCON_CO_SHIFT))
			return finish(false);
		I2C_SYSCON |= I2C_SYSCON_INT;
		uint32_t bytes = I2C_RTB;
		I2C_SYSCON &= ~I2C_SYSCON_INT;
		for (unsigned i = 0; i < count; i++) {
			*dst++ = (uint8_t)bytes;
			bytes >>= 8;
		}
		n -= count;
	}
	if (!s66_stop())
		return finish(false);
	I2C_WHBSYSCON = I2C_WHBSYSCON_CLRIRQE;
	I2C_WHBSYSCON = I2C_WHBSYSCON_CLRIRQD;
	return true;
}
#endif

/* The light block as every SGOLD stock drives it (doc/hw/backlight.md facts 3-5): the PMIC's own
 * step-up (SUPPLY_ENABLE_2 VBOOST_EN) for the LED anodes, LIGHT_CONTROL's master value by the
 * identification's revision (doc/hw/pmic.md fact 32), both PWM sinks at the same level. */
#define SUPPLY2       0x07
#define SUPPLY2_IDLE  0x09
#define SUPPLY2_BOOST 0x0D
#define SUPPLY2_USB   0x02 /* USBHS1_EN, while a PC is looked for */
#define MICBIAS       0x10 /* while the microphone is on, where the PMIC has it here */
#define SUPPLY2_KEPT  (SUPPLY2_USB | MICBIAS) /* with either value, each its own owner's */
#define ENABLE        0x0c
#define ENABLE_SGOLD  0x06
#define PWM1          0x12
#define PWM2          0x13
#define CONTROL       0x14

static uint8_t master;

/* A D1094 of type 0 (doc/hw/pmic.md fact 16), the only one any SGOLD stock was seen with. */
static bool identify(uint8_t id) {
	if ((id & 0x87) != 0x84)
		return false;
	unsigned revision = (id >> 3) & 0xF;
	master = revision == 9 || revision == 15 ? 0x20 : 0x38;
	return true;
}

static bool light_write(uint8_t reg, uint8_t value) {
	if (!((reg == ENABLE && value == ENABLE_SGOLD) ||
	            ((reg == PWM1 || reg == PWM2) && value <= HAL_SGOLD_LIGHT_PWM_MAX) ||
	            (reg == CONTROL && (value == 0 || (master && value == master))) ||
	            (reg == SUPPLY2 && (value == SUPPLY2_IDLE || value == SUPPLY2_BOOST))))
		return false;
	if (reg == SUPPLY2) {
		uint8_t now;
		if (!s66_transfer(SUPPLY2, &now, true))
			return false;
		value |= now & SUPPLY2_KEPT;
	}
	return s66_transfer(reg, &value, false);
}

/* The stocks restart the phone when a transfer to the PMIC fails (pasic_i2c_completion, S66 v34);
 * FW89 tries again. */
static bool persist(uint8_t reg, uint8_t value) {
	for (unsigned i = 0; i < 3; i++)
		if (s66_transfer(reg, &value, false))
			return true;
	return false;
}

/* The radio's supply registers with VRF1 and VRF2 off: VRF3's setting is the phone's own
 * (doc/hw/gsm-l1-sgold.md "Supplies"). */
#define RF_ENABLE      0x08
#define RF_VOLTAGE     0x0B
#define VRF3_2700MV    0x10
#define VRF3_BY_ENABLE 0x20
#define VRF1_2700MV    0x01
#define VRF1_2850MV    0x02
#define VRF2_2850MV    0x08

static uint8_t vrf3_voltage(void) {
	return fw89_board()->pmic_vrf3_pin ? VRF3_2700MV : 0;
}

static uint8_t rf_enable(void) {
	return fw89_board()->pmic_vrf3_pin ? 0 : VRF3_BY_ENABLE;
}

/* The PMIC keeps its registers over a restart. Every stock writes its whole image at every start
 * (pasic_init, S66 v34 A1006A90; doc/hw/sgold-board-facts.md fact 42): the light's and the
 * microphone's supply off and the audio part idle, whatever ran before. */
static void start_image(void) {
	static const uint8_t audio[] = {0x39, 0x39, 0, 0, 0x79, 0x39, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x39,
	        0x39, 0, 0x39, 0x39, 0, 0, 0, 2, 0, 3, 0, 0}; /* 40 to 5C */
	uint8_t was = 0;
	(void)s66_transfer(SUPPLY2, &was, true);
	int failed_reg = persist(SUPPLY2, SUPPLY2_IDLE) ? -1 : SUPPLY2;

	/* VRF3 as the phone has it, the radio's supplies off. */
	if (failed_reg < 0 && !persist(RF_VOLTAGE, vrf3_voltage() | VRF1_2700MV))
		failed_reg = RF_VOLTAGE;
	if (failed_reg < 0 && !persist(RF_ENABLE, rf_enable()))
		failed_reg = RF_ENABLE;
	for (unsigned i = 0; i < sizeof(audio) && failed_reg < 0; i++)
		if (!persist((uint8_t)(0x40 + i), audio[i]))
			failed_reg = 0x40 + (int)i;
	hal_log(failed_reg < 0 ? HAL_LOG_INFO : HAL_LOG_WARN, "PMIC start: 07 was %02x, failed_reg=%d", was,
	        failed_reg);
}

static hal_mutex_t bus_lock;
static bool ready, started;
static uint8_t start_id, start_turnoff;
static bool start_turnoff_read;

static void bus_on(void) {
	GPIO_PIN(28) = 0x1011;
	GPIO_PIN(29) = 0x1011;
	I2C_CLC = 0x100;
	I2C_BUSCON = 0xa0007e11;
}

static void acquire(void) {
	hal_irqstate_t state = hal_irq_save();
	if (!ready) {
		hal_mutex_init(&bus_lock);
		ready = true;
	}
	hal_irq_restore(state);
	hal_mutex_lock(&bus_lock);
	bus_on();
	if (!started) {
		started = true;
		/* Before the first write, so that none can change what the last run left. */
		(void)s66_transfer(0, &start_id, true);
		start_turnoff_read = s66_transfer(HAL_SGOLD_PMIC_TURNOFF, &start_turnoff, true);
		start_image();
	}
}

static void release(void) {
	I2C_SYSCON = I2C_SYSCON_MOD_MASTER;
	I2C_BUSCON = 0;
	I2C_CLC = 1;
	hal_mutex_unlock(&bus_lock);
}

static bool read_id(void) {
	uint8_t id = 0;
	bool ok = s66_transfer(0, &id, true) && identify(id);
	hal_log(ok ? HAL_LOG_INFO : HAL_LOG_WARN, "light: PMIC ID=%02x master=%02x", id, master);
	return ok;
}

bool hal_sgold_pmic_start(uint8_t *id, uint8_t *turnoff, bool *turnoff_read) {
	acquire();
	*id = start_id;
	*turnoff = start_turnoff;
	*turnoff_read = start_turnoff_read;
	bool known = identify(start_id);
	release();
	return known;
}

bool hal_sgold_pmic_read(uint8_t reg, uint8_t *value) {
	acquire();
	bool ok = s66_transfer(reg, value, true);
	release();
	return ok;
}

/* SUPPLY_ENABLE_2 holds the stock's idle or boost value, the USB pull-up and the microphone's supply
 * aside, so writing either changes nothing else. */
static bool supply_known(void) {
	uint8_t value;
	if (!s66_transfer(SUPPLY2, &value, true))
		return false;
	value &= (uint8_t)~SUPPLY2_KEPT;
	return value == SUPPLY2_IDLE || value == SUPPLY2_BOOST;
}

int hal_pmic_usb(bool attach) {
	uint8_t before = 0, value = 0, now = 0;
	acquire();
	bool ok = supply_known() && s66_transfer(SUPPLY2, &before, true);
	if (ok) {
		value = attach ? before | SUPPLY2_USB : before & (uint8_t)~SUPPLY2_USB;
		if (value != before)
			ok = s66_transfer(SUPPLY2, &value, false);
		ok = s66_transfer(SUPPLY2, &now, true) && ok && now == value;
	}
	release();
	if (!ok)
		hal_log(HAL_LOG_WARN, "usb: supply 07=%02x, wanted %02x, now %02x", before, value, now);
	return ok ? 0 : -EIO;
}

static volatile bool motor_on;

bool hal_sgold_motor_on(void) {
	return motor_on;
}

bool hal_vibra_write(uint8_t code) {
	if (code > 84)
		return false;
	acquire();
	bool ok = s66_transfer(0x47, &code, false);
	motor_on = ok ? code != 0 : motor_on || code != 0;
	release();
	return ok;
}

void hal_vibra_panic_off(void) {
	uint8_t zero = 0;
	GPIO_PIN(28) = 0x1011;
	GPIO_PIN(29) = 0x1011;
	I2C_CLC = 0x100;
	I2C_BUSCON = 0xa0007e11;
	quiet = true;
	/* The first try may end a transfer that the crash cut off. */
	if (!s66_transfer(0x47, &zero, false))
		(void)s66_transfer(0x47, &zero, false);
	quiet = false; /* a hang report can return */
}

bool hal_vibra_init(void) {
	uint8_t zero = 0, supply;
	acquire();
	bool ok = s66_transfer(0x47, &zero, false) && s66_transfer(SUPPLY2, &supply, true);
	release();
	return ok && (supply & 1);
}

static bool boost(bool on) {
	if (fw89_board()->light_boost != FW89_LIGHT_BOOST_VBOOST || !supply_known())
		return false;
	uint8_t value = on ? SUPPLY2_BOOST : SUPPLY2_IDLE;
	return light_write(SUPPLY2, value);
}

#if defined(FW89_S66_PULSE) || defined(FW89_S66_RAM_LIGHT)
/* RAM diagnostic only. See doc/hw/pmic-stock-writes.md. */
static bool matches(uint8_t reg, uint8_t expected) {
	uint8_t value;
	if (!s66_transfer(reg, &value, true))
		return false;
	if (reg == SUPPLY2)
		value &= (uint8_t)~SUPPLY2_KEPT;
	if (value == expected)
		return true;
	hal_log(HAL_LOG_WARN, "light: %02x=%02x expected=%02x", reg, value, expected);
	return false;
}

static bool s66_restore(void) {
	/* Even an unacknowledged transfer may have reached the PMIC. Execute
	 * every cleanup step once, regardless of any earlier failure. */
	bool first = light_write(PWM1, 0);
	bool second = light_write(PWM2, 0);
	bool off = light_write(SUPPLY2, SUPPLY2_IDLE);
	bool verified = matches(SUPPLY2, SUPPLY2_IDLE) && matches(PWM1, 0) && matches(PWM2, 0);
	return first && second && off && verified;
}

static bool s66_enable(void) {
	uint8_t level = fw89_board()->light_level;
	bool verified = read_id() && matches(SUPPLY2, SUPPLY2_IDLE) &&
	             light_write(ENABLE, ENABLE_SGOLD) && light_write(PWM1, 0) &&
	             light_write(PWM2, 0) && light_write(CONTROL, 0) &&
	             matches(ENABLE, ENABLE_SGOLD) && matches(PWM1, 0) && matches(PWM2, 0) &&
	             matches(CONTROL, 0) && light_write(CONTROL, master);
	if (verified) {
		hal_msleep(300);
		verified = read_id() && matches(SUPPLY2, SUPPLY2_IDLE) && matches(CONTROL, master);
	}
	if (!verified) {
		hal_log(HAL_LOG_WARN, "light: skipped, no supply write");
		return false;
	}
#ifdef FW89_S66_PULSE
	hal_log(HAL_LOG_INFO, "light: pulse 07=09 0c=06 12=00 13=00 14=%02x, 3 seconds", master);
#endif
	/* SUPPLY_ENABLE_2 was just read back as 09: no second read before the write. */
	bool lit = fw89_board()->light_boost == FW89_LIGHT_BOOST_VBOOST &&
	           light_write(SUPPLY2, SUPPLY2_BOOST) && matches(SUPPLY2, SUPPLY2_BOOST) &&
	           light_write(PWM1, level) && light_write(PWM2, level) &&
	           matches(PWM1, level) && matches(PWM2, level) && matches(CONTROL, master);
	if (!lit) {
		bool restored = s66_restore();
		hal_log(HAL_LOG_WARN, "light: enable failed restored=%d", restored);
	}
	return lit;
}

#ifdef FW89_S66_PULSE
bool hal_s66_light_pulse(void) {
	acquire();
	bool lit = s66_enable();
	if (lit)
		hal_msleep(3000);
	bool clean = lit && s66_restore();
	release();
	hal_log(lit && clean ? HAL_LOG_INFO : HAL_LOG_WARN,
	        "light: pulse active=%d restored=%d", lit, clean);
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
		hal_log(HAL_LOG_WARN, "light: %s failed", on ? "enable" : "restore");
		return false;
	}
	active = on;
	armed = true;
	if (on)
		hal_log(HAL_LOG_INFO, "light: on 07=0d 12=%02x 13=%02x 14=%02x", fw89_board()->light_level,
		        fw89_board()->light_level, master);
	else
		hal_log(HAL_LOG_INFO, "light: off 07=09 12=00 13=00");
	return true;
}
#endif
#endif

#ifndef FW89_S66_RAM_LIGHT
static bool lit, keypad_off;
static uint8_t keypad_level;

static bool write_sinks(uint8_t display, uint8_t keypad) {
	keypad_level = keypad;
	return light_write(PWM1, display) && light_write(PWM2, keypad_off ? 0 : keypad);
}

static void log_readback(void) {
	uint8_t supply, pwm1, pwm2, control;
	if (s66_transfer(SUPPLY2, &supply, true) && s66_transfer(PWM1, &pwm1, true) &&
	        s66_transfer(PWM2, &pwm2, true) && s66_transfer(CONTROL, &control, true))
		hal_log(HAL_LOG_INFO, "light: read 07=%02x 12=%02x 13=%02x 14=%02x", supply, pwm1, pwm2,
		        control);
}
#endif

bool hal_sgold_keypad_lit(void) {
#ifdef FW89_S66_RAM_LIGHT
	return false;
#else
	return lit && keypad_level && !keypad_off;
#endif
}

bool hal_sgold_light_levels(unsigned pwm, unsigned keypad) {
	if (pwm > HAL_SGOLD_LIGHT_PWM_MAX || keypad > HAL_SGOLD_LIGHT_PWM_MAX)
		return false;
	acquire();
#ifdef FW89_S66_RAM_LIGHT
	bool ok = s66_set(pwm != 0);
#else
	bool ok;
	if (pwm && lit) {
		ok = write_sinks((uint8_t)pwm, (uint8_t)keypad);
	} else {
		ok = read_id() && light_write(ENABLE, ENABLE_SGOLD);
		if (ok && pwm) {
			/* The stock's order: the master once, the step-up, then both sinks. */
			ok = light_write(CONTROL, master) && boost(true) &&
			     write_sinks((uint8_t)pwm, (uint8_t)keypad);
		} else if (ok) {
			/* Off as the stock's fade ends: the sinks, then the step-up. */
			ok = light_write(PWM1, 0) && light_write(PWM2, 0);
			ok = boost(false) && ok;
		}
		if (ok && pwm)
			log_readback();
	}
	/* After a failure the light's state is unknown: the next level runs the whole sequence. */
	lit = ok && pwm;
#endif
	release();
	return ok;
}

bool hal_sgold_light_pwm(unsigned pwm) {
	return hal_sgold_light_levels(pwm, pwm);
}

bool hal_sgold_light_keypad(bool follow) {
	bool ok = true;
#ifdef FW89_S66_RAM_LIGHT
	(void)follow;
#else
	acquire();
	if (keypad_off == follow) {
		keypad_off = !follow;
		if (lit)
			lit = ok = light_write(PWM2, follow ? keypad_level : 0);
	}
	release();
#endif
	return ok;
}

bool hal_sgold_light(bool on) {
	return hal_sgold_light_pwm(on ? fw89_board()->light_level : 0);
}

/* The stocks' switch-off, the same routine in all of them
 * (doc/hw/pmic-stock-writes.md "SGOLD user-requested switch-off"): POWER = 14 in one three-byte
 * transfer, finished as the S66 stock's polled write does. The ID is read with the S66 receive
 * handshake; the generic read fails there. */
bool hal_sgold_power_off(void) {
	acquire();
#ifdef FW89_S66_RAM_LIGHT
	/* Serialize the final light restore and POWER write with idle/wake.
	 * A key already waiting on the bus lock must not relight the panel. */
	if (!s66_set(false))
		hal_log(HAL_LOG_WARN, "light: off unconfirmed");
	shutting_down = true;
	armed = false;
	bool ok = matches(0, 0xfc);
#else
	uint8_t id = 0;
	bool ok = s66_transfer(0, &id, true) && identify(id);
#endif
	const char *phase = ok ? "transfer" : "identification";
	if (ok) {
		I2C_SYSCON = TX;
		I2C_RTB = ADDRESS | (0x0eu << 8) | (0x14u << 16);
		I2C_SYSCON = TX | I2C_SYSCON_CI_3;
		I2C_WHBSYSCON = I2C_WHBSYSCON_SETBUM;
		uint32_t status = wait_for(I2C_SYSCON_IRQD) ? I2C_SYSCON : 0;
		ok = (status & (I2C_SYSCON_CO | I2C_SYSCON_LRB)) == (3u << I2C_SYSCON_CO_SHIFT);
		if (ok) {
			phase = "stop";
			ok = s66_stop();
		}
		I2C_WHBSYSCON = I2C_WHBSYSCON_CLRIRQD;
		I2C_WHBSYSCON = I2C_WHBSYSCON_CLRIRQE;
	}
	if (!ok) {
		uint32_t status = I2C_SYSCON;
		finish(false);
		hal_log(HAL_LOG_WARN, "power: PMIC POWER write failed in %s, SYSCON=%08x", phase,
		        (unsigned)status);
	}
	release();
	return ok;
}

#ifdef FW89_SK65
/* SK65 COP8 expander. The input thread calls when the active-low event line fell. */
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

/* The status read before the events is what lets the line go high again (doc/hw/sgold-sk65.md fact 14). */
bool hal_sk65_read(uint8_t events[16]) {
	uint8_t status;
	if (GPIO_PIN(7) & GPIO_DATA) {
		events[0] = 0;
		return true;
	}
	acquire();
	bool ok = read_bytes(0xa2, 0xd0, &status, 1) && read_bytes(0xa2, 0x20, events, 16);
	release();
	return ok;
}
#endif

/* The charger's registers only (doc/hw/sgold-s66-charging.md): reads of the identification, the
 * interrupt status and masks and CHARGE_CONTROL; writes of the stock's masks and of CHARGE_CONTROL
 * with the bits the stock's PASIC_SetChargeCurrent writes (0, 1, 2, 4, 5, 7), bit 3 never set. */
#define IRQ_MASK_1        0x03
#define IRQ_MASK_2        0x04
#define CHARGE_CONTROL    0x10
#define CHARGE_BITS       0xB7u

static bool charger_reg(uint8_t reg, uint8_t value, bool read) {
	if (read)
		return reg <= IRQ_MASK_2 || reg == SUPPLY2 || reg == CHARGE_CONTROL;
	return (reg == IRQ_MASK_1 && value == 0x0a) || (reg == IRQ_MASK_2 && value == 0x40) ||
	       (reg == CHARGE_CONTROL && !(value & ~CHARGE_BITS));
}

bool hal_sgold_pmic_charger(uint8_t reg, uint8_t *value, bool read) {
	if (!charger_reg(reg, *value, read))
		return false;
	acquire();
	bool ok = s66_transfer(reg, value, read);
	release();
	return ok;
}

int hal_sgold_pmic_bluetooth(bool run) {
	uint8_t value = run ? 0x06 : 0x02;
	if (fw89_board()->bluetooth == FW89_BT_NONE)
		return -ENODEV;
	acquire();
	bool ok = s66_transfer(0x58, &value, false);
	release();
	return ok ? 0 : -EIO;
}

void hal_sgold_bluetooth_hold(void) {
	if (fw89_board()->bluetooth != FW89_BT_NONE)
		GPIO_PIN(GPIO_PIN41) = GPIO_PS_MANUAL | GPIO_DIR_OUT; /* I2S3_WA, its wake-up line */
}

/* The SIM card's supply (doc/hw/sim.md "SGOLD"). */
#define SUPPLY1       0x06
#define SUPPLY1_BASE  0x0F
#define SUPPLY1_SIM   0x10
#define SUPPLY1_SIMB  0x20
#define VOLTAGE2      0x0A
#define VOLTAGE2_BASE 0x0E

int hal_sgold_pmic_sim(bool on, int16_t *enable, int16_t *voltage) {
	uint8_t base = VOLTAGE2_BASE, supply, volts;
	uint8_t value = SUPPLY1_BASE | (fw89_board()->pmic_simb_on ? SUPPLY1_SIMB : 0u) |
	                (on ? SUPPLY1_SIM : 0u);

	*enable = *voltage = -EIO;
	acquire();
	bool ok = (!on || s66_transfer(VOLTAGE2, &base, false)) && s66_transfer(SUPPLY1, &value, false);
	if (s66_transfer(SUPPLY1, &supply, true) && s66_transfer(VOLTAGE2, &volts, true)) {
		*enable = supply;
		*voltage = volts;
	}
	release();
	return ok && *enable == value ? 0 : -EIO;
}

/* The radio's supplies as the stocks switch them (doc/hw/gsm-l1-sgold.md "Supplies"): VRF1, then VRF2. */
int hal_sgold_pmic_rf(bool on, bool hitachi) {
	const uint8_t volts = vrf3_voltage(), enable = rf_enable();
	const uint8_t vrf1 = hitachi ? VRF1_2850MV : 0, vrf2 = hitachi ? VRF2_2850MV : 0;
	const uint8_t start[][2] = {{RF_VOLTAGE, volts | vrf1}, {RF_ENABLE, enable | 1u},
	        {RF_VOLTAGE, volts | vrf1 | vrf2}, {RF_ENABLE, enable | 3u}};
	uint8_t off = enable;
	if (!hal_sgold_measures())
		return -ENODEV;
	acquire();
	bool ok = true;
	for (unsigned i = 0; on && ok && i < sizeof(start) / sizeof(start[0]); i++) {
		uint8_t value = start[i][1];
		ok = s66_transfer(start[i][0], &value, false);
	}
	if (!on || !ok)
		ok = s66_transfer(RF_ENABLE, &off, false) && ok;
	release();
	return ok ? 0 : -EIO;
}

/* MONO_CONTROL as last written: the stocks keep it in RAM and write it whole (doc/hw/pmic.md
 * "S66 and S65 key click"), so no read of it comes between. */
static uint8_t mono_control;

/* The volume step of the loudspeaker and whether its route is on. */
static uint8_t speaker_step;
static bool speaker_on;

/* The stocks' ways to the loudspeaker (doc/hw/sgold-board-facts.md facts 30-32); no caller can request
 * other register writes. The gain (50) is one of the board's steps and comes last. */
static bool mono_path(bool on, bool khz32, int *failed_reg) {
	static const uint8_t mono[][2] = {
	        {0x5b, 0x72}, {0x5c, 0x72}, {0x5a, 3}, {0x59, 0x30}, {0x52, 0x72}, {0x4f, 3}, {0x42, 2}};
	static const uint8_t mixed[][2] = {{0x5b, 0x72}, {0x5c, 0x72}, {0x5a, 3}, {0x59, 0x30},
	        {0x52, 0x10}, {0x4f, 5}, {0x55, 0x40}, {0x56, 1}, {0x42, 2}};
	static const uint8_t sirius[][2] = {{0x4d, 0}, {0x5b, 0x7a}, {0x5c, 0x72}, {0x5a, 3}, {0x59, 0x30},
	        {0x52, 0x72}, {0x4f, 3}, {0x42, 2}};
	static const uint8_t disable[][2] = {{0x50, 0xb9}, {0x42, 0}, {0x52, 0}, {0x4f, 0}, {0x56, 0}, {0x55, 0}};
	uint8_t route = fw89_board()->speaker_route;
	const uint8_t (*pairs)[2] = disable;
	/* 55 and 56 are used by the mixed route only. */
	unsigned n = route == FW89_SPEAKER_MIXED ? 6 : 4;
	if (on && route == FW89_SPEAKER_MIXED) {
		pairs = mixed;
		n = sizeof(mixed) / sizeof(*mixed);
	} else if (on && route == FW89_SPEAKER_SIRIUS) {
		pairs = sirius;
		n = sizeof(sirius) / sizeof(*sirius);
	} else if (on) {
		pairs = mono;
		n = sizeof(mono) / sizeof(*mono);
	}
	bool ok = true;
	for (unsigned i = 0; i < n + on; ++i) {
		uint8_t reg = i < n ? pairs[i][0] : 0x50;
		uint8_t value = i < n ? pairs[i][1] : fw89_board()->speaker_gain[speaker_step];
		/* 59: DAC rate 3 (16 kHz family) or 6 (32 kHz). */
		if (on && reg == 0x59 && khz32)
			value = 0x60;
		if (reg == 0x42)
			mono_control = value;
		if (!s66_transfer(reg, &value, false)) {
			if (ok)
				*failed_reg = reg;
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

bool hal_sgold_has_speaker(void) {
	return fw89_board()->speaker_route != FW89_SPEAKER_NONE;
}

unsigned int hal_sgold_speaker_steps(const uint8_t **gain) {
	*gain = fw89_board()->speaker_gain;
	return hal_sgold_has_speaker() ? fw89_board()->speaker_steps : 0;
}

bool hal_sgold_speaker_step(unsigned int step) {
	const uint8_t *gain;
	unsigned int steps = hal_sgold_speaker_steps(&gain);
	if (!steps)
		return false;
	acquire();
	speaker_step = step < steps ? step : steps - 1;
	uint8_t value = gain[speaker_step];
	bool write = speaker_on;
#ifdef FW89_S66_RAM_LIGHT
	write &= !shutting_down;
#endif
	bool ok = !write || s66_transfer(0x50, &value, false);
	release();
	return ok;
}

bool hal_s66_speaker_rate(bool on, bool khz32) {
	if (!hal_sgold_has_speaker())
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
	bool ok = id_ok && id == (fw89_board()->speaker_route == FW89_SPEAKER_SIRIUS ? 0x94 : 0xfc);
	if (ok) {
		if (on)
			audio_pins(true);
		ok = mono_path(on, khz32, &failed_reg);
		if (on && !ok)
			mono_path(false, false, &unused);
	}
	speaker_on = on && ok;
	if (!on || !ok)
		audio_pins(false);
	bool read_back = id_ok && s66_transfer(0x50, &r50, true) && s66_transfer(0x42, &r42, true);
	release();
	hal_log(ok ? HAL_LOG_INFO : HAL_LOG_WARN,
	        "S66 speaker %s ok=%d id=%02x/%d failed_reg=%d 50=%02x 42=%02x readback=%d", on ? "on" : "off",
	        ok, id, id_ok, failed_reg, r50, r42, read_back);
	return ok;
}

bool hal_s66_speaker(bool on) {
	return hal_s66_speaker_rate(on, false);
}

static uint8_t mux2_mic;

/* The microphone's supply (the script's ASetVolt 12): MICBIAS_EN in SUPPLY_ENABLE_2 on a type 0 D1094 of
 * revision 9 or 15, a type 1 before revision 3; bit 6 of SWITCH_MUX_2 on any other. */
static bool micbias(uint8_t id, bool on, uint8_t *shown) {
	const unsigned type = id & 0x87, revision = (id >> 3) & 0xF;
	uint8_t value = 0;

	if ((type == 0x84 && (revision == 9 || revision == 15)) || (type == 0x04 && revision < 3)) {
		bool read = false;
		for (unsigned i = 0; !read && i < 3; i++)
			read = s66_transfer(SUPPLY2, &value, true);
		if (!read)
			return false;
		*shown = value = (value & ~MICBIAS) | (on ? MICBIAS : 0);
		return persist(SUPPLY2, value);
	}
	*shown = value = on ? 0x40 : 0;
	if (!persist(0x4d, value))
		return false;
	mux2_mic = value;
	return true;
}

/* PP_AMPLIFIER_1: a path is switched off by its bit 3 alone, its source stays. */
static uint8_t pp1;
/* The converter is at 16 kHz, which no stock knows: a script's write to 59 keeps the other bits. */
static bool rate_wide;

static bool mic_path(uint8_t id, bool on, bool wide, uint8_t *bias, int *failed_reg) {
	static const uint8_t reset[][2] = {{0x50, 0xb9}, {0x53, 0xb9}, {0x42, 0}, {0x43, 0}, {0x4b, 0},
	        {0x52, 0}, {0x48, 0xf7}, {0x48, 0x7f}, {0x4c, 0}, {0x4c, 0}, {0x4a, 0}, {0x4e, 0},
	        {0x56, 0}, {0x49, 0}, {0x4d, 0}, {0x57, 0}, {0x4f, 0}, {0x55, 0}};
	const uint8_t i2s = fw89_board()->speaker_route == FW89_SPEAKER_SIRIUS ? 0x7a : 0x72;
	const uint8_t route[][2] = {{0x5b, i2s}, {0x5c, 0x72}, {0x5a, 3},
	        {0x59, wide ? 0x03 : 0x00}, {0x4b, 0x50},
	        {0x49, 0x22}, {0x48, 0x0c}, {0x48, 0xc0}, {0x4a, fw89_board()->mic_gain}};
	bool ok = true;

	for (unsigned i = 0; i < sizeof(reset) / sizeof(*reset); i++) {
		uint8_t reg = reset[i][0], value = reset[i][1];

		if (reg == 0x48)
			value = pp1 &= value;
		if (reg == 0x4d)
			value = mux2_mic;
		if (!persist(reg, value)) {
			*failed_reg = ok ? reg : *failed_reg;
			ok = false;
		}
	}
	mono_control = 0;
	/* Off tries every register; on gives up at the first that fails. */
	if (rate_wide && !on) {
		rate_wide = !persist(0x59, 0);
		if (rate_wide) {
			*failed_reg = ok ? 0x59 : *failed_reg;
			ok = false;
		}
	}
	ok &= micbias(id, false, bias);
	for (unsigned i = 0; on && ok && i < sizeof(route) / sizeof(*route); i++) {
		uint8_t reg = route[i][0], value = route[i][1];

		if (reg == 0x48)
			value = pp1 = (pp1 & (value & 0xf ? 0xf0 : 0x0f)) | value;
		rate_wide |= reg == 0x59 && wide;
		ok = persist(reg, value);
		if (!ok)
			*failed_reg = reg;
	}
	return ok && (!on || micbias(id, true, bias));
}

bool hal_sgold_microphone(bool on, bool wide) {
	static uint8_t id; /* the one it was switched on with: switching off needs no answer */
	uint8_t bias = 0, r48 = 0, r4a = 0, r4b = 0, r59 = 0;
	int failed_reg = -1, unused = -1;

	acquire();
#ifdef FW89_S66_RAM_LIGHT
	if (shutting_down) {
		release();
		return false;
	}
#endif
	uint8_t read_id_now = 0;
	bool ok = false;
	for (unsigned i = 0; !ok && i < 3; i++)
		ok = s66_transfer(0, &read_id_now, true);
	if (ok)
		id = read_id_now;
	ok |= !on && id;
	if (ok) {
		if (on)
			audio_pins(true);
		ok = mic_path(id, on, wide, &bias, &failed_reg);
	}
	bool read_back = s66_transfer(0x48, &r48, true) && s66_transfer(0x4a, &r4a, true) &&
	                 s66_transfer(0x4b, &r4b, true) && s66_transfer(0x59, &r59, true);
	if (on && !ok)
		mic_path(id, false, false, &bias, &unused);
	if (!on || !ok)
		audio_pins(false);
	release();
	hal_log(ok ? HAL_LOG_INFO : HAL_LOG_WARN,
	        "microphone %s ok=%d id=%02x failed_reg=%d bias=%02x 48=%02x 4a=%02x 4b=%02x 59=%02x readback=%d",
	        on ? "on" : "off", ok, id, failed_reg, bias, r48, r4a, r4b, r59, read_back);
	return ok;
}

static uint8_t route_id;

bool hal_sgold_route_begin(uint8_t shadow[HAL_SGOLD_AUDIO_REGS]) {
	bool ok = false;

	acquire();
	for (unsigned i = 0; !ok && i < 3; i++)
		ok = s66_transfer(0, &route_id, true);
	if (ok)
		audio_pins(true);
	for (unsigned i = 0; i < HAL_SGOLD_AUDIO_REGS; i++)
		shadow[i] = audio_shadow[i];
	release();
	return ok;
}

bool hal_sgold_route_write(uint8_t reg, uint8_t value) {
	if (reg < AUDIO_FIRST || reg >= AUDIO_FIRST + HAL_SGOLD_AUDIO_REGS)
		return false;
	acquire();
	if (reg == 0x4d)
		value |= mux2_mic;
	bool ok = persist(reg, value);
	if (ok && reg == 0x42)
		mono_control = value;
	if (ok && reg == 0x48)
		pp1 = value;
	release();
	return ok;
}

bool hal_sgold_route_supply(bool on) {
	uint8_t shown;

	acquire();
	bool ok = micbias(route_id, on, &shown);
	release();
	return ok;
}

void hal_sgold_route_end(void) {
	acquire();
	audio_pins(false);
	release();
}

void hal_sgold_route_log(const char *what, int ret) {
	static const uint8_t regs[] = {0x07, 0x42, 0x48, 0x4a, 0x4b, 0x4d, 0x4f, 0x50, 0x52, 0x59};
	uint8_t v[sizeof(regs)] = {0};
	bool ok = true;

	acquire();
	for (unsigned i = 0; i < sizeof(regs); i++)
		ok = s66_transfer(regs[i], &v[i], true) && ok;
	release();
	hal_log(ret ? HAL_LOG_WARN : HAL_LOG_INFO,
	        "%s: %d, PMIC %02x 07=%02x 42=%02x 48=%02x 4a=%02x 4b=%02x 4d=%02x 4f=%02x 50=%02x "
	        "52=%02x "
	        "59=%02x readback=%d",
	        what, ret, route_id, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], ok);
}

/* The SGOLD stocks' click on a key press: AMPLIFIER_GAIN_2 with the click's level,
 * TONE_CONTROL, then MONO_CONTROL with KEY_CLICK_EN over its route, left set as the stocks leave
 * it. */
bool hal_sgold_key_click(void) {
	if (!hal_sgold_has_speaker())
		return false;
	acquire();
#ifndef FW89_RAMBOOT
	if (fw89_board()->phone == FW89_PHONE_S66 && hal_ringin_held()) {
		release();
		return false;
	}
#endif
#ifdef FW89_S66_RAM_LIGHT
	if (shutting_down) {
		release();
		return false;
	}
#endif
	uint8_t gain = 0x62, tone = 0x67, mono = mono_control | 0x08;
	bool ok = s66_transfer(0x44, &gain, false) && s66_transfer(0x46, &tone, false) &&
	          s66_transfer(0x42, &mono, false);
	if (ok)
		mono_control |= 0x08;
	release();
	return ok;
}

#ifndef FW89_RAMBOOT
/* Called with the bus. A preview gives it back during playback so power
 * management can keep using the PMIC. A panic owns it until power-off. */
static int s66_crash_sound(bool panic) {
	uint8_t gain = 0x39, mono = 0;
	if (!panic) {
		if (hal_ringin_held())
			return -EBUSY;
		if (!s66_transfer(0x40, &gain, true) || !s66_transfer(0x42, &mono, true))
			return -EIO;
		if (mono & ~0x08u)
			return -EBUSY;
	}
	int ret = hal_ringin_hold();
	if (ret)
		return ret;
	bool ok = persist(0x40, 0x39) && persist(0x42, 4) && persist(0x40, HAL_RINGIN_CRASH_GAIN);
	if (ok) {
		if (!panic)
			release();
		hal_ringin_crash(panic);
		if (!panic)
			acquire();
	}
	hal_ringin_note(0);
	bool route = persist(0x42, mono);
	bool level = persist(0x40, gain);
	hal_ringin_release();
	return ok && route && level ? 0 : -EIO;
}
#endif

/* In a panic whoever has the bus is stopped for good, perhaps within a transfer. */
int hal_pmic_crash_beep(bool panic) {
#ifdef FW89_RAMBOOT
	(void)panic;
	return -EPERM;
#else
	const uint8_t click[][2] = {
	        {0x44, 0x24},
	        {0x46, 0x5f},
	        {0x42, panic ? 0x08 : mono_control | 0x08}, /* over what plays */
	};

	if (!hal_sgold_has_speaker())
		return -ENODEV;
	if (!panic) {
		acquire();
	} else if (!started) {
		return -EAGAIN;
	} else {
		quiet = true;
		bus_on();
		(void)finish(false);
		I2C_SYSCON = I2C_SYSCON_MOD_MASTER;
	}
	int ret = 0;
	if (fw89_board()->phone == FW89_PHONE_S66) {
		ret = s66_crash_sound(panic);
	} else {
		for (unsigned i = 0; !ret && i < sizeof(click) / sizeof(click[0]); i++)
			if (!persist(click[i][0], click[i][1]))
				ret = -EIO;
	}
	if (!panic)
		release();
	return ret;
#endif
}

/* No SGOLD phone has the flashlight. */
void hal_light_crash_off(void) {}
