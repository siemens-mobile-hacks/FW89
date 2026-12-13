/* SPDX-License-Identifier: MIT */
/* S66 flash diagnostic, doc/hw/sgold-startup.md. No data or BSS until the SDRAM test. */
#define FW89_REGS_PMB8875
#include <board.h>
#include <hal/board.h>
#include <pmb887x.h>

#include "boot-internal.h"

#ifndef FW89_SGOLD_ONLY
static const struct fw89_board_dies s66_dies[] = {
        {.cs = {{.vendor = 0x89, .device = 0x880D, .size_log2 = 25}}}};

static const struct fw89_board s66 = {.name = "s66",
        .model = "S66",
        .phone = FW89_PHONE_S66,
        .chip = SCU_CHIPID_CHIPD_PMB8875,
        .hardware_id = 333,
        .bootcore = "BC65",
        .bootcore_version = 0x0200,
        .dies = s66_dies,
        .die_sets = 1};
#endif

#ifdef FW89_SK65
static bool layout_ru HAL_SRAM_NOINIT;
static bool package_ru(void);
bool hal_sk65_ru(void) {
	return layout_ru;
}
#endif

const struct fw89_board *hal_sgold_detect(struct hal_board_facts *facts) {
	const uint8_t pins[] = {GPIO_PIPESTAT0, GPIO_PIPESTAT1, GPIO_PIPESTAT2, GPIO_TRACEPKT0,
	        GPIO_TRACEPKT1, GPIO_TRACEPKT2, GPIO_TRACEPKT3, GPIO_TRACEPKT4};
	for (unsigned i = 0; i < sizeof(pins); i++)
		if (GPIO_PIN(pins[i]) & GPIO_DATA)
			facts->straps |= 1u << i;
	const volatile uint8_t *model = (const volatile uint8_t *)0xA0000210;
#ifdef FW89_SGOLD_ONLY
	unsigned matches;
	const struct fw89_board *detected =
	        hal_board_match(facts, fw89_boards, FW89_IMAGE_BOARDS, &matches);
	if (!detected || matches != 1 || fw89_sgold_straps[detected - fw89_boards] != facts->straps)
		return NULL;
#else
	const struct fw89_board *detected = &s66;
	if (hal_board_check(facts, detected))
		return NULL;
#endif
	for (unsigned i = 0; i < 8; i++) {
		if (model[i] != (uint8_t)detected->model[i])
			return NULL;
		if (!model[i]) {
#ifdef FW89_SK65
			layout_ru = detected->phone == FW89_PHONE_SK65 && package_ru();
#endif
			return detected;
		}
	}
	return NULL;
}

#ifdef FW89_RAMBOOT
/* Keep the base fixed, widen only after board identification. */
HAL_RAMFUNC void hal_sgold_expand_ram(void) {
	EBU_ADDRSEL(1) = 0xa8000031;
}
#endif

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

#ifdef FW89_SK65
/* Package-only trailer, immediately after the complete shared payload. */
static bool package_ru(void) {
	extern const uint8_t _fw89_header[];
	uint32_t size = *(const volatile uint32_t *)(_fw89_header + 0x5c);
	if (size < 0x104 || size > 0x180000 - 8)
		return false;
	const volatile uint8_t *tag = _fw89_header + size;
	for (unsigned i = 0; i < 8; i++)
		if (tag[i] != (uint8_t)"SK65-RU"[i])
			return false;
	return true;
}
#endif
