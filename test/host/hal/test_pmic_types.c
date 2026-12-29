/* SPDX-License-Identifier: MIT */
/*
 * Every PMIC type on a fake PMIC (doc/hw/pmic.md facts 16, 24-36): hal/pmic's type decode, the
 * writes of each PMIC user whose stock values depend on the type, and the RAM-boot allow-list
 * for the same identification. Built once per board; each identification runs in its own
 * process, as hal_pmic_init() reads it once.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <board.h>
#include <hal/i2c.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/pmic_audio.h>
#include <hal/vibra.h>
#include <hal/w2182.h>
#include <peripheral/pmic/D1094XX.h>

#include "pmic-allow.h"

static int failures;

#define EXPECT(cond, ...)                                     \
	do {                                                      \
		if (!(cond)) {                                        \
			failures++;                                       \
			fprintf(stderr, "%s:%d: ", __FILE__, __LINE__);   \
			fprintf(stderr, __VA_ARGS__);                     \
			fputc('\n', stderr);                              \
		}                                                     \
	} while (0)

/* The fake PMIC: registers and the log of writes. */
static uint8_t regs[256];
static bool ignore_supply;
struct write {
	uint8_t reg, value;
};
static struct write log_[256];
static unsigned int nlog;

int hal_i2c_init(void) {
	return 0;
}

int hal_i2c_read_reg(uint8_t addr, uint8_t reg, uint8_t *data, size_t n) {
	(void)addr;
	for (size_t i = 0; i < n; i++)
		data[i] = regs[(uint8_t)(reg + i)];
	return 0;
}

int hal_i2c_write_reg(uint8_t addr, uint8_t reg, uint8_t value) {
	(void)addr;
	if (!ignore_supply || reg != D1094XX_SUPPLY_ENABLE_2)
		regs[reg] = value;
	if (nlog < sizeof(log_) / sizeof(log_[0]))
		log_[nlog++] = (struct write){reg, value};
	return 0;
}

int hal_i2c_write_reg_panic(uint8_t addr, uint8_t reg, uint8_t value) {
	return hal_i2c_write_reg(addr, reg, value);
}

int hal_i2c_write(uint8_t addr, const uint8_t *data, size_t n) {
	EXPECT(n == 3 && data[0] == 6 && data[1] == 0x0D && data[2] == 0x09,
	        "S75 supply burst");
	for (size_t i = 1; i < n; i++)
		hal_i2c_write_reg(addr, (uint8_t)(data[0] + i - 1), data[i]);
	return 0;
}

void hal_mutex_init(hal_mutex_t *m) {
	memset(m, 0, sizeof(*m));
}

void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
}

bool hal_mutex_timedlock(hal_mutex_t *m, uint32_t timeout_ms) {
	(void)timeout_ms;
	hal_mutex_lock(m);
	return true;
}

void hal_msleep(uint32_t ms) {
	(void)ms;
}

void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	(void)level;
	(void)fmt;
}

bool hal_w2182_boost_safe(void) {
	return true;
}

/*
 * The facts, written out here and not taken from hal/src/pmic, so the test checks the table in
 * pmic_type.c: per type, the start values, SUPPLY_CONTROL_1 in them (-1: not written), LIGHT_CONTROL off and on,
 * RF_VOLTAGE for VRF1 and VRF2, SUPPLY_ENABLE_1 with the card off and on, SWITCH_MUX_5's mask.
 */
struct expect {
	const char *start; /* "reg:value ..." in order */
	int supply_control;
	uint8_t light_off, light_on, rf1, rf2, card_off, card_on, mux5_mask;
};

static const struct expect *expected(uint8_t type) {
#if FW89_IMAGE_HAS_EL71 || FW89_IMAGE_HAS_E71
	static const struct expect t01 = {
	        "07:01 06:0d 08:00 09:b7 14:01", 0xB7, 0x01, 0x05, 0x00, 0x08, 0x0D, 0x1D, 0x3F}; /* 25, 28 */
	/* 08 = 20 is the E71's (board-e71.md fact 12). */
	static const struct expect t01_e71 = {
	        "07:01 06:0d 08:20 09:b7 14:01", 0xB7, 0x01, 0x05, 0x00, 0x08, 0x0D, 0x1D, 0x3F};
	static const struct expect t23 = {
	        "06:0d 0b:12 0c:07 14:3a", -1, 0x3A, 0x3E, 0x12, 0x1A, 0x0D, 0x1D, 0xFF};    /* 25, 28 */
	static const struct expect t4 = {
	        "06:0d 0b:12 0c:07 14:ba 15:00 16:00 17:00 18:00 19:00", -1, 0xBA, 0xBE, 0x12, 0x1A, 0x0D,
	        0x1D, 0xFF};
	static const struct expect t5 = {
	        "06:0d 0b:12 0c:07 14:ba", -1, 0xBA, 0xBE, 0x12, 0x1A, 0x0D, 0x1D, 0xFF};    /* 25, 28 */
	static const struct expect tf = {"", -1, 0x00, 0x04, 0x00, 0x08, 0x00, 0x10, 0xFF};     /* 27, 35 */
	/* The E71's own image for an unknown identification (board-e71.md fact 11). */
	static const struct expect tf_e71 = {
	        "06:05 0b:12 0c:07 14:ba", -1, 0xBA, 0xBE, 0x12, 0x1A, 0x05, 0x15, 0xFF};

	if (type == 0x0F && fw89_board_is(FW89_PHONE_E71))
		return &tf_e71;
	if (type <= 1)
		return fw89_board_is(FW89_PHONE_E71) ? &t01_e71 : &t01;
	return type <= 3 ? &t23 : type == 4 ? &t4 : type == 5 ? &t5 : &tf;
#else
	static const struct expect every = {
#if FW89_IMAGE_HAS_S75
	        "09:ff 0b:12 08:00 0c:07 0d:00 12:00 13:00 14:3a", /* after hal_pmic_usb_boot()'s 06 and 07 */
#else
	        "09:ff 0b:12 06:0d 07:09 08:00 0c:07 0d:00 12:00 13:00 14:3a",
#endif
	        0xFF, 0x3A, 0x3E, 0x12, 0x1A, 0x0D, 0x1D, 0xFF}; /* 36 */

	(void)type;
	return &every;
#endif
}

/* Fact 16: the stock's decode. */
static uint8_t stock_type(uint8_t id) {
	switch (id & 0x87) {
		case 0x84:
			return 0;
		case 0x04:
			return 1;
		case 0x85:
			return 2;
		case 0x05:
			return 3;
		case 0x86:
			return 4;
		case 0x06:
#if FW89_IMAGE_HAS_EL71 || FW89_IMAGE_HAS_E71
			return 5;
#else
			return 0x0F;
#endif
		default:
			return 0x0F;
	}
}

static bool logged(unsigned int from, uint8_t reg, uint8_t value) {
	for (unsigned int i = from; i < nlog; i++)
		if (log_[i].reg == reg && log_[i].value == value)
			return true;
	return false;
}

static void run(uint8_t id) {
	const uint8_t type = stock_type(id);
	const struct expect *e = expected(type);
	uint8_t before[HAL_PMIC_START_MAX];

	memset(regs, 0, sizeof(regs));
	regs[D1094XX_IDENTIFICATION] = id;
	regs[D1094XX_SUPPLY_VOLTAGE_2] = 0x04; /* the emulator's reset value: the stock writes 0x06 */
	regs[D1094XX_SUPPLY_VOLTAGE_1] = 0x7F;
	nlog = 0;

	EXPECT(hal_pmic_type() == HAL_PMIC_TYPE_NONE, "type before the read");
	EXPECT(hal_pmic_init() == 0, "init");
	EXPECT(hal_pmic_type() == type, "id 0x%02x: type %u, the stock's %u", id, hal_pmic_type(),
	        type);
	EXPECT(hal_pmic_type_of(id) == type, "hal_pmic_type_of");

	const uint8_t(*start)[2] = NULL;
	int count = hal_pmic_start_values(&start, before);
	EXPECT(count == (int)hal_pmic_stock()->start_count && start == hal_pmic_stock()->start, "start values");
	char wrote[64] = "";
	for (unsigned int i = 0, n = 0; i < nlog; i++) {
		n += (unsigned int)snprintf(wrote + n, sizeof(wrote) - n, "%s%02x:%02x", i ? " " : "",
		        log_[i].reg, log_[i].value);
		EXPECT(log_[i].reg != D1094XX_SUPPLY_VOLTAGE_1 || before[i] == 0x7F, "value before");
	}
	EXPECT(strcmp(wrote, e->start) == 0, "id 0x%02x: start values %s", id, wrote);

	unsigned int boot_at = nlog;
	if (fw89_board_is(FW89_PHONE_S75)) {
		EXPECT(!hal_pmic_usb_boot() && nlog == boot_at + 2 &&
		                regs[6] == 0x0D && regs[7] == 0x09, "USB boot supplies");
	} else {
		EXPECT(hal_pmic_usb_boot() == -ENOTSUP && nlog == boot_at, "no S75 supply burst");
	}
	unsigned int at = nlog;
	EXPECT(hal_pmic_rf_supplies_on() == 0, "rf");
	EXPECT(nlog - at == 4, "rf: %u writes", nlog - at);
	const uint8_t rf[4][2] = {{D1094XX_SUPPLY_VOLTAGE_3, e->rf1}, {D1094XX_SUPPLY_ENABLE_3, 0x01},
	        {D1094XX_SUPPLY_VOLTAGE_3, e->rf2}, {D1094XX_SUPPLY_ENABLE_3, 0x03}};
	for (unsigned int i = 0; i < 4 && at + i < nlog; i++)
		EXPECT(log_[at + i].reg == rf[i][0] && log_[at + i].value == rf[i][1],
		        "id 0x%02x: rf write %u is 0x%02x = 0x%02x", id, i, log_[at + i].reg,
		        log_[at + i].value);

	const struct fw89_board_pmic_stock *s = hal_pmic_stock();
	EXPECT(s->light_idle == e->light_off && s->light_boost == e->light_on,
	        "id 0x%02x: LIGHT_CONTROL 0x%02x/0x%02x", id, s->light_idle, s->light_boost);
	EXPECT(s->supplies_card_on == e->card_on && s->supplies_card_off == e->card_off,
	        "id 0x%02x: SUPPLY_ENABLE_1", id);
	EXPECT(s->switch_mux_5_mask == e->mux5_mask, "id 0x%02x: SWITCH_MUX_5 mask", id);

	at = nlog;
	EXPECT(hal_pmic_audio_init() == 0, "audio init");
	for (unsigned int i = at; i < nlog; i++)
		EXPECT(log_[i].reg != D1094XX_SUPPLY_ENABLE_1, "id 0x%02x: audio switches the SIM's supply", id);
	EXPECT(logged(at, D1094XX_SUPPLY_VOLTAGE_2, 0x06), "SUPPLY_MODE");
	/* A stock loudspeaker step of each board (pmic-stock-writes.md, AMPLIFIER_GAIN_4_5). */
#if FW89_IMAGE_HAS_S75 || FW89_IMAGE_HAS_C81
	const uint8_t step = 0x0F;
#elif FW89_IMAGE_HAS_S68
	const uint8_t step = 0x10;
#else
	const uint8_t step = 0x08;
#endif
	/* The audio-routing script's writes (D85): the audio block only, SWITCH_MUX_5 masked as
	 * the type's (pmic.md fact 33). RAM boot lets them through by the script's flag, not the
	 * list, so they are left out of the list check below. */
	const unsigned int script_at = nlog;

	EXPECT(hal_pmic_script_write(D1094XX_AMPLIFIER_GAIN_4_5, 0x80 | step) == 0, "gain");
	EXPECT(hal_pmic_script_write(D1094XX_SWITCH_MUX_5, 0x0C) == 0, "headset");
	EXPECT(logged(at, D1094XX_SWITCH_MUX_5, 0x0C), "SWITCH_MUX_5 headset");
	EXPECT(hal_pmic_script_write(D1094XX_SWITCH_MUX_5, 0xCC) == 0, "SWITCH_MUX_5 high bits");
	EXPECT(log_[nlog - 1].reg == D1094XX_SWITCH_MUX_5 && log_[nlog - 1].value == (0xCC & e->mux5_mask),
	        "id 0x%02x: SWITCH_MUX_5 0x%02x", id, log_[nlog - 1].value);
	EXPECT(hal_pmic_script_write(D1094XX_SUPPLY_ENABLE_1, 0) == -EPERM, "script outside 0x40-0x5C");
	EXPECT(hal_pmic_script_write(D1094XX_SWITCH_MUX_5, 0) == 0, "audio off");
	nlog = script_at;
	EXPECT(hal_pmic_inhibit_sim() == 0, "inhibit card power for restart");
	const uint8_t on[][2] = {{D1094XX_SUPPLY_ENABLE_1, 0x1D}};
	EXPECT(hal_pmic_write(on[0][0], on[0][1]) == -EPERM, "card re-enable blocked");
	EXPECT(hal_pmic_update(on[0][0], 0x10, 0x10) == -EPERM, "card update blocked");
	EXPECT(hal_pmic_write_seq(on, 1) == -EPERM, "card sequence blocked");
	EXPECT(nlog == script_at, "inhibited card enables reached the bus");
	regs[D1094XX_SUPPLY_ENABLE_2] = 0x08;
	EXPECT(!hal_pmic_usb(false) && regs[D1094XX_SUPPLY_ENABLE_2] == 0x09, "USB regulator");
	unsigned idle_at = nlog;
	EXPECT(!hal_pmic_usb(false) && nlog == idle_at, "USB regulator already on");
	regs[D1094XX_SUPPLY_ENABLE_2] = 0x0B;
	EXPECT(!hal_pmic_usb(false) && regs[D1094XX_SUPPLY_ENABLE_2] == 0x09, "stale USB pull-up");
	ignore_supply = true;
	EXPECT(hal_pmic_usb(true) == -EIO, "failed USB readback");
	ignore_supply = false;
	EXPECT(!hal_pmic_usb(true) && regs[D1094XX_SUPPLY_ENABLE_2] == 0x0B, "USB attached");
	if (fw89_board_is(FW89_PHONE_E71)) {
		EXPECT(!hal_pmic_write(D1094XX_SUPPLY_ENABLE_2, 0x0D) &&
		                regs[D1094XX_SUPPLY_ENABLE_2] == 0x0F, "boost retained USB");
		EXPECT(!hal_pmic_usb(false) && regs[D1094XX_SUPPLY_ENABLE_2] == 0x0D,
		        "USB detach retained boost");
	} else
		EXPECT(!hal_pmic_usb(false) && regs[D1094XX_SUPPLY_ENABLE_2] == 0x09, "USB detached");
	EXPECT(hal_pmic_switch_off_supplies() == 0, "switch-off");
	EXPECT(log_[nlog - 1].reg == D1094XX_SUPPLY_ENABLE_1 && log_[nlog - 1].value == e->card_off,
	        "id 0x%02x: switch-off 0x%02x", id, log_[nlog - 1].value);

	const uint8_t supplies[] = {0x01, 0x09, 0x0d};
	for (unsigned i = 0; i < sizeof(supplies); i++) {
		regs[7] = supplies[i];
		regs[0x47] = 1;
		EXPECT(hal_vibra_init() && !regs[0x47], "motor initialized off");
		EXPECT(hal_vibra_write(84) && regs[0x47] == 84, "motor on");
		EXPECT(regs[7] == supplies[i], "motor changed supply");
		regs[7] ^= 4;
		EXPECT(!hal_vibra_write(85) && regs[0x47] == 84, "motor drive limit");
		EXPECT(hal_vibra_write(0) && !regs[0x47], "motor off");
		EXPECT(regs[7] == (supplies[i] ^ 4), "motor restored stale boost");
	}
	regs[7] = 8;
	EXPECT(!hal_vibra_init() && regs[7] == 8, "unexpected supply left alone");

	/* D38: every write above is on the RAM-boot list for this identification. */
	for (unsigned int i = 0; i < nlog; i++)
		EXPECT(hal_pmic_allowed(id, log_[i].reg, log_[i].value),
		        "id 0x%02x: 0x%02x = 0x%02x not allowed", id, log_[i].reg, log_[i].value);
	EXPECT(hal_pmic_allowed(id, D1094XX_LIGHT_CONTROL, e->light_off), "light off allowed");
	EXPECT(hal_pmic_allowed(id, D1094XX_LIGHT_CONTROL, e->light_on), "light on allowed");

	/* ... and no other type's values for the type-dependent registers. */
	for (unsigned int v = 0; v < 256; v++) {
		EXPECT(hal_pmic_allowed(id, 0x47, (uint8_t)v) == (v <= 84), "vibra range");
		bool sc = e->supply_control >= 0 && v == (unsigned int)e->supply_control;
		bool light = v == e->light_off || v == e->light_on;
		bool rfv = v == e->rf1 || v == e->rf2;
		bool card = v == e->card_off || v == e->card_on;

		EXPECT(hal_pmic_allowed(id, D1094XX_SUPPLY_VOLTAGE_1, (uint8_t)v) == sc,
		        "id 0x%02x: SUPPLY_CONTROL_1 0x%02x", id, v);
		EXPECT(hal_pmic_allowed(id, D1094XX_LIGHT_CONTROL, (uint8_t)v) == light,
		        "id 0x%02x: LIGHT_CONTROL 0x%02x", id, v);
		EXPECT(hal_pmic_allowed(id, D1094XX_SUPPLY_VOLTAGE_3, (uint8_t)v) == rfv,
		        "id 0x%02x: RF_VOLTAGE 0x%02x", id, v);
		EXPECT(hal_pmic_allowed(id, D1094XX_SUPPLY_ENABLE_1, (uint8_t)v) == card,
		        "id 0x%02x: SUPPLY_ENABLE_1 0x%02x", id, v);
	}
}

int main(void) {
	unsigned int bad = 0, runs = 0;

	for (unsigned int id = 0; id < 256; id++) {
		fflush(stdout);
		pid_t pid = fork();
		if (pid == 0) {
			run((uint8_t)id);
			_exit(failures ? 1 : 0);
		}
		int status = 0;
		waitpid(pid, &status, 0);
		runs++;
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
			bad++;
			fprintf(stderr, "id 0x%02x failed\n", id);
		}
	}
	printf("pmic_types: %u identifications, %u failed\n", runs, bad);
	return bad ? 1 : 0;
}
