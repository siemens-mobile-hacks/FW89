/* SPDX-License-Identifier: MIT */
/* S66 flash diagnostic, doc/hw/sgold-startup.md. No data or BSS until the SDRAM test. */
#define FW89_REGS_PMB8875
#include <board.h>
#include <hal/board.h>
#include <pmb887x.h>

#include "boot-internal.h"

static const struct fw89_board_dies s66_dies[] = {
        {.cs = {{.vendor = 0x89, .device = 0x880D, .size_log2 = 25}}}};

#ifdef FW89_S66_KEYS
#include "sgold_keys.h"
#endif

static const struct fw89_board s66 = {.name = "s66",
        .model = "S66",
#ifdef FW89_S66_KEYS
        .role = {[FW89_ROLE_SOFT_LEFT] = FW89_KEY_SOFT_LEFT,
                [FW89_ROLE_SOFT_RIGHT] = FW89_KEY_SOFT_RIGHT,
                [FW89_ROLE_CENTER] = FW89_KEY_NAV_CENTER,
                [FW89_ROLE_UP] = FW89_KEY_NAV_UP,
                [FW89_ROLE_DOWN] = FW89_KEY_NAV_DOWN,
                [FW89_ROLE_LEFT] = FW89_KEY_NAV_LEFT,
                [FW89_ROLE_RIGHT] = FW89_KEY_NAV_RIGHT,
                [FW89_ROLE_END] = FW89_KEY_END_CALL,
                [FW89_ROLE_SEND] = FW89_KEY_SEND,
                [FW89_ROLE_APP_SWITCHER] = FW89_KEY_BROWSER,
                [FW89_ROLE_VOLUME_UP] = FW89_KEY_VOLUME_UP,
                [FW89_ROLE_VOLUME_DOWN] = FW89_KEY_VOLUME_DOWN},
        .keys = s66_keys,
        .key_count = sizeof(s66_keys) / sizeof(s66_keys[0]),
        .kp_out = s66_kp_out,
        .kp_outs = sizeof(s66_kp_out),
        .kp_in = s66_kp_in,
        .kp_ins = sizeof(s66_kp_in),
        .end_gpio = GPIO_KP_IN1,
        .end_key = FW89_KEY_END_CALL,
#endif
        .phone = FW89_PHONE_S66,
        .chip = SCU_CHIPID_CHIPD_PMB8875,
        .hardware_id = 333,
        .bootcore = "BC65",
        .bootcore_version = 0x0200,
        .dies = s66_dies,
        .die_sets = 1};

const struct fw89_board *hal_sgold_detect(struct hal_board_facts *facts) {
	const uint8_t pins[] = {GPIO_PIPESTAT0, GPIO_PIPESTAT1, GPIO_PIPESTAT2, GPIO_TRACEPKT0,
	        GPIO_TRACEPKT1, GPIO_TRACEPKT2, GPIO_TRACEPKT3, GPIO_TRACEPKT4};
	for (unsigned i = 0; i < sizeof(pins); i++)
		if (GPIO_PIN(pins[i]) & GPIO_DATA)
			facts->straps |= 1u << i;
	const volatile uint8_t *model = (const volatile uint8_t *)0xA0000210;
	if (model[0] != 'S' || model[1] != '6' || model[2] != '6' || model[3] != 0)
		return NULL;
	return !hal_board_check(facts, &s66) ? &s66 : NULL;
}

#ifndef FW89_RAMBOOT
HAL_RAMFUNC void hal_sgold_clocks(void) {
	CGU_OSC = 0x01070000;
	CGU_OSC = 0x00030000;
	CGU_OSC = 0x00030001;
	while ((CGU_STAT & CGU_STAT_LOCK) == 0)
		;
	CGU_OSC = 0x00030101;
	CGU_CON2 = 0x20000000;
	CGU_CON2 = 0x20000002;
	CGU_CON2 = 0x20000102;
	CGU_CON1 = 0x00200000;
	CGU_CON1 = 0x00200002;
	CGU_CON1 = 0x00220002;
	CGU_CON2 = 0x2000C102;
	CGU_CON2 = 0x2000C122;
	CGU_CON2 = 0x2000E122;
}
#endif
