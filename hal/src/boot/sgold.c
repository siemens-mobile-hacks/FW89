/* SPDX-License-Identifier: MIT */
/* S66 flash diagnostic, doc/hw/sgold-startup.md. No data or BSS until the SDRAM test. */
#define FW89_REGS_PMB8875
#include <board.h>
#include <hal/board.h>
#include <pmb887x.h>

#include "boot-internal.h"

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

static HAL_ALWAYS_INLINE void set_mode(unsigned bank) {
	EBU_SDRMOD(bank) = 0x23;
	while (EBU_SDRSTAT(bank) & EBU_SDRSTAT_SDRM_BUSY)
		;
}

/* Stock's two controller passes. The address decoder spans 16 MiB but only 8 MiB exist. */
static HAL_ALWAYS_INLINE void sdram(unsigned bank) {
	uint32_t bus = bank ? 0x40000000 : 0x30000000;
	EBU_BUSCON(1) = bus;
	EBU_BUSCON(5) = bus;
	EBU_CON = 0x05000000;
	EBU_ADDRSEL(1) = 0xA8000030;
	EBU_ADDRSEL(5) = 0xA8000030;
	EBU_BUSCON(5) = bus | 0x420200;
	EBU_BUSCON(1) = bus | 0x720200;
	EBU_BUSAP(1) = 0;
	EBU_ADDRSEL(1) = 0xA8000031;
	set_mode(bank);
	EBU_SDRMCON(bank) = 0x20D52070;
	EBU_BUSCON(1) = bus | 0x720200;
	EBU_BUSAP(1) = 0;
	EBU_SDRMCON(bank) = 0x20D52070;
	set_mode(bank);
	EBU_CON = 0x05000000;
	EBU_SDRMREF(bank) = 0x19;
}

HAL_RAMFUNC void hal_sgold_start(void) {
	/* Keep flash on the slow, write-protected alias while changing the bus clock. */
	EBU_BUSCON(4) = 0x80520637;
	EBU_BUSAP(4) = 0xFFFFFFFF;
	EBU_ADDRSEL(4) = 0xA0000011;
	EBU_ADDRSEL(0) = 0xA0000010;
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
	sdram(0);
	sdram(1);
}
