/* SPDX-License-Identifier: MIT */
/* The SGOLD PMIC (hal/src/i2c/sgold_light.c) on a D1094 behind a fake I2C block.
 * Light and microphone share register 07. POWER uses its own three-byte transfer. */
#define FW89_REGS_PMB8875
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <pmb887x.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/ringin.h>
#include <hal/sgold.h>
#include <hal/stm.h>
#include <hal/vibra.h>

#define SENTINEL 0xDEAD0000u

static struct fw89_board phone;
static uint8_t reg[256];
static int refuse[256]; /* transfers of a register to refuse; -1: all */
static unsigned int writes[256], writes_seen;
static uint8_t rf_writes[16][2];
static unsigned int rf_count;
static uint32_t power_clear[2];
static unsigned int power_clears;

/* Ordinary transfers send the register address first. POWER sends the address and value together. */
static uint32_t rtb = SENTINEL, whb, syscon, other[4];
static enum { IDLE, ADDRESSED, READING, DONE, POWER } state;
static bool bad;
static uint8_t at;

static bool refused(void) {
	if (!refuse[at])
		return false;
	if (refuse[at] > 0)
		refuse[at]--;
	return true;
}

/* What was written since the last access takes effect at the next one. */
static void settle(void) {
	if (whb & I2C_WHBSYSCON_CLRBUM)
		state = IDLE;
	if (state == POWER && (whb & (I2C_WHBSYSCON_CLRIRQD | I2C_WHBSYSCON_CLRIRQE))) {
		assert(power_clears < 2);
		power_clear[power_clears++] = whb;
	}
	whb &= I2C_WHBSYSCON_SETRSC;
	if (rtb == SENTINEL)
		return;
	if (rtb == 0x00140e62) {
		state = POWER;
		bad = false;
	} else if (state != ADDRESSED) {
		at = (uint8_t)(rtb >> 8);
		bad = refused();
		state = ADDRESSED;
	} else if (whb) {
		state = READING;
		whb = 0;
	} else {
		if (!bad) {
			if (!writes_seen++)
				reg[5] = 0; /* as if the first write cost the turn-off reason */
			reg[at] = (uint8_t)rtb;
			writes[at]++;
			if ((at == 0x08 || at == 0x0b) && rf_count < 16) {
				rf_writes[rf_count][0] = at;
				rf_writes[rf_count++][1] = reg[at];
			}
		}
		state = DONE;
	}
	rtb = SENTINEL;
}

volatile uint32_t *fake_mmio32(uint32_t addr) {
	if (addr < I2C_BASE || addr > I2C_BASE + 0x20)
		return &other[0];
	settle();
	switch (addr - I2C_BASE) {
		case 0x10:
			syscon = I2C_SYSCON_MOD_MASTER;
			if (state == POWER)
				syscon |= I2C_SYSCON_IRQD | (3u << I2C_SYSCON_CO_SHIFT);
			else if (state != IDLE)
				syscon |= I2C_SYSCON_IRQD | (state == ADDRESSED ? 2u : 1u) << I2C_SYSCON_CO_SHIFT;
			if (bad && state != IDLE)
				syscon |= I2C_SYSCON_LRB;
			return &syscon;
		case 0x18:
			if (state == READING) { /* read twice, the first starts the reception */
				static uint32_t value;
				static bool again;
				value = reg[at];
				state = again ? DONE : READING;
				again = !again;
				return &value;
			}
			return &rtb;
		case 0x20:
			return &whb;
		default:
			return &other[1];
	}
}

const struct fw89_board *fw89_board(void) { return &phone; }
uint32_t hal_stm_us(void) { static uint32_t t; return t += 100; }
static bool held;
static unsigned notes, polls;
static uint64_t clock_us;
uint64_t hal_time_us(void) { return clock_us; }
void hal_msleep(uint32_t ms) { clock_us += 1000u * ms; }
void hal_udelay(uint32_t us) { clock_us += us; }
bool hal_pmic_wdt_poll(void) { polls++; return true; }
int hal_ringin_hold(void) { held = true; return 0; }
bool hal_ringin_held(void) { return held; }
void hal_ringin_release(void) { held = false; }
void hal_ringin_note(unsigned hz) { assert(held && !hz); }
void hal_ringin_precise_note(unsigned hz) {
	assert(held && hz && reg[0x42] == 4 && reg[0x40] == HAL_RINGIN_CRASH_GAIN);
	notes++;
}
hal_irqstate_t hal_irq_save(void) { return 0; }
void hal_irq_restore(hal_irqstate_t s) { (void)s; }
void hal_mutex_init(hal_mutex_t *m) { (void)m; }
void hal_mutex_lock(hal_mutex_t *m) { (void)m; }
void hal_mutex_unlock(hal_mutex_t *m) { (void)m; }
static unsigned logged;
void hal_log(enum hal_log_level level, const char *fmt, ...) {
	va_list ap;
	(void)level;
	logged++;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
}

static void light(bool on) {
	assert(hal_sgold_light(on));
	assert((reg[7] & 0xef) == (on ? 0x0d : 0x09) && reg[0x12] == (on ? 0x40 : 0));
}

/* The radio's supplies (doc/hw/gsm-l1-sgold.md "Supplies"): the stocks' writes, VRF3 as the phone has it. */
static void radio_supplies(void) {
	static const struct {
		bool pin, hitachi;
		uint8_t on[4][2], off;
	} CASES[] = {{true, true, {{0x0b, 0x12}, {8, 0x01}, {0x0b, 0x1a}, {8, 0x03}}, 0x00},
	        {false, true, {{0x0b, 0x02}, {8, 0x21}, {0x0b, 0x0a}, {8, 0x23}}, 0x20},
	        {false, false, {{0x0b, 0x00}, {8, 0x21}, {0x0b, 0x00}, {8, 0x23}}, 0x20}};

	assert(hal_sgold_pmic_rf(true, true) == -ENODEV);
	phone.eelite = 0xa0000000u;
	for (unsigned int i = 0; i < sizeof(CASES) / sizeof(CASES[0]); i++) {
		phone.pmic_vrf3_pin = CASES[i].pin;
		rf_count = 0;
		assert(!hal_sgold_pmic_rf(true, CASES[i].hitachi));
		(void)hal_sgold_light(false); /* the last write takes effect with the next transfer */
		assert(rf_count == 4 && !memcmp(rf_writes, CASES[i].on, sizeof(CASES[i].on)));
		assert(!hal_sgold_pmic_rf(false, CASES[i].hitachi));
		(void)hal_sgold_light(false);
		assert(rf_count == 5 && rf_writes[4][0] == 8 && rf_writes[4][1] == CASES[i].off);
		refuse[0x0b] = 1;
		assert(hal_sgold_pmic_rf(true, CASES[i].hitachi) == -EIO && !refuse[0x0b]);
		(void)hal_sgold_light(false);
		assert(rf_count == 6 && reg[8] == CASES[i].off);
	}
}

int main(void) {
	setvbuf(stdout, NULL, _IONBF, 0);
	phone = (struct fw89_board){.light_boost = FW89_LIGHT_BOOST_VBOOST, .light_level = 0x40, .mic_gain = 3,
	        .speaker_route = FW89_SPEAKER_MONO};
	reg[0] = 0xfc; /* type 0, revision 15: MICBIAS_EN is in 07 */
	reg[5] = 0x02;

	/* The phone went down in a recording with the light on. */
	reg[7] = 0x1d;
	reg[0x4a] = 3;
	reg[0x4b] = 0x50;
	reg[0x48] = 0xcc;
	refuse[7] = 2;
	assert(hal_vibra_init());
	assert(reg[7] == 0x09 && !reg[0x4a] && !reg[0x4b] && !(reg[0x48] & 0x88) && reg[0x44] == 0x79 && reg[0x5a] == 3);
	assert(reg[0x0b] == 0x01 && reg[8] == 0x20); /* the radio's supplies off, VRF3 as this phone has it */
	light(true);
	radio_supplies();
	light(true);

	/* The light goes off and on in a recording, and stays usable after it. */
	assert(hal_sgold_microphone(true, true) && reg[0x59] == 0x03); /* the converter at 16 kHz */
	assert(hal_sgold_microphone(false, false) && reg[0x59] == 0);
	assert(hal_sgold_microphone(true, false) && reg[7] == 0x1d && reg[0x4a] == 3 && reg[0x48] == 0xcc &&
	        reg[0x59] == 0);
	light(false);
	assert(reg[7] == 0x19);
	light(true);
	assert(reg[7] == 0x1d);
	assert(hal_sgold_microphone(false, false) && reg[7] == 0x0d && !reg[0x4a] && !(reg[0x48] & 0x88));

	/* Single failures of any register: switched off all the same. */
	static const uint8_t any[] = {0, 7, 0x48, 0x49, 0x4a, 0x4b, 0x4d};
	for (unsigned int i = 0; i < sizeof(any); i++) {
		assert(hal_sgold_microphone(true, false));
		refuse[any[i]] = 2;
		assert(hal_sgold_microphone(false, false) && reg[7] == 0x0d && !reg[0x4a] && !reg[0x4b] && !(reg[0x48] & 0x88));
		assert(!refuse[any[i]]);
	}
	/* No identification at all. */
	assert(hal_sgold_microphone(true, false));
	refuse[0] = -1;
	assert(hal_sgold_microphone(false, false) && reg[7] == 0x0d && !reg[0x4a]);
	assert(!hal_sgold_microphone(true, false) && reg[7] == 0x0d);
	refuse[0] = 0;

	/* The supply can't be switched off: said, and the light goes on working beside it. */
	assert(hal_sgold_microphone(true, false));
	refuse[7] = -1;
	assert(!hal_sgold_microphone(false, false));
	refuse[7] = 0;
	assert(reg[7] == 0x1d && !reg[0x4a]);
	light(false);
	light(true);
	assert(hal_sgold_microphone(false, false) && reg[7] == 0x0d);

	/* Another revision has the supply in 4D. */
	reg[0] = 0x94;
	phone.speaker_route = FW89_SPEAKER_SIRIUS;
	assert(hal_sgold_microphone(true, false) && reg[0x4d] == 0x40 && reg[7] == 0x0d);
	refuse[0x4d] = 1;
	assert(hal_sgold_microphone(false, false) && !reg[0x4d]);

#ifndef FW89_S66_RAM_LIGHT
	/* A closed slider: PWM2 off by itself, off too for a light that comes on, and back at the
	 * level. */
	light(true);
	assert(reg[0x13] == 0x40);
	assert(hal_sgold_light_keypad(false) && !reg[0x13] && reg[0x12] == 0x40);
	light(false);
	light(true);
	assert(!reg[0x13]);
	assert(hal_sgold_light_pwm(0x20) && !reg[0x13] && reg[0x12] == 0x20);
	assert(hal_sgold_light_keypad(true) && reg[0x13] == 0x20);
	light(false);
	assert(hal_sgold_light_keypad(false) && hal_sgold_light_keypad(true) && !reg[0x13]);
	/* The keypad's own share by the battery's voltage, kept through a closed slider. */
	assert(hal_sgold_light_levels(0x40, 0x18) && reg[0x12] == 0x40 && reg[0x13] == 0x18);
	assert(hal_sgold_light_keypad(false) && !reg[0x13] && hal_sgold_light_keypad(true) && reg[0x13] == 0x18);
	assert(!hal_sgold_light_levels(0x40, HAL_SGOLD_LIGHT_PWM_MAX + 1) && hal_sgold_light_levels(0, 0));
	assert(!reg[0x12] && !reg[0x13]);
#endif

	/* The motor off in a crash or hang report: no line, since the log may be held. Afterwards the PMIC's
	 * failures are said again. */
	assert(hal_vibra_write(50));
	logged = 0;
	refuse[0x47] = 1;
	hal_vibra_panic_off();
	assert(!refuse[0x47] && !logged);
	assert(hal_sgold_light(false) && !reg[0x47]); /* the last write takes effect with the next transfer */
	logged = 0;
	refuse[0x47] = -1;
	hal_vibra_panic_off();
	assert(!logged && !hal_vibra_write(50) && logged == 1);
	refuse[0x47] = 0;
	assert(hal_vibra_write(0));

	/* The stocks' crash click, whoever holds the bus, and after refusals. */
	refuse[0x46] = 2;
	assert(hal_pmic_crash_beep(true) == 0 && reg[0x44] == 0x24 && reg[0x46] == 0x5f && reg[0x42] == 0x08);
	refuse[0x46] = -1;
	assert(hal_pmic_crash_beep(true) == -EIO);

	phone.phone = FW89_PHONE_S66;
	reg[0x40] = 0x37;
	reg[0x42] = 2;
	assert(hal_pmic_crash_beep(false) == -EBUSY && !held && !notes);
	reg[0x42] = 8;
	assert(!hal_pmic_crash_beep(false) && !held && notes == 9 && !polls);
	assert(reg[0x40] == 0x37 && reg[0x42] == 8);
	refuse[0x42] = 2;
	assert(!hal_pmic_crash_beep(true) && !held && notes == 18 && polls == 160);
	assert(reg[0x40] == 0x39 && !reg[0x42]);
	refuse[0x42] = -1;
	assert(hal_pmic_crash_beep(true) == -EIO && !held && notes == 18);
	refuse[0x42] = 0;

	uint8_t id, turnoff, now = 0xAA;
	bool turnoff_read;
	refuse[HAL_SGOLD_PMIC_TURNOFF] = 0;
	assert(hal_sgold_pmic_start(&id, &turnoff, &turnoff_read) && id == 0xfc);
	assert(turnoff_read && turnoff == 0x02 && writes_seen);
	assert(hal_sgold_pmic_read(HAL_SGOLD_PMIC_TURNOFF, &now) && now == 0);
	refuse[HAL_SGOLD_PMIC_TURNOFF] = -1;
	assert(!hal_sgold_pmic_read(HAL_SGOLD_PMIC_TURNOFF, &now));

	/* S66 stock A1131D30 then A1131D3C (doc/hw/pmic-stock-writes.md). */
	reg[0] = 0xfc;
	assert(hal_sgold_power_off());
	assert(power_clears == 2 && power_clear[0] == I2C_WHBSYSCON_CLRIRQD &&
	        power_clear[1] == I2C_WHBSYSCON_CLRIRQE);
	puts("PASS");
	return 0;
}
