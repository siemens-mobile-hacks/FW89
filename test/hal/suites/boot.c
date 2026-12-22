/* SPDX-License-Identifier: MIT */
/*
 * The state hal_boot_early() leaves: watchdogs, CPU control, clocks, flash timings and SDRAM.
 * The expected register values are FW89's own post-init dumps,
 * doc/hw/boot-handover.assets/fw89-postinit-{el71,s75}.txt, with the USB PLL
 * settings in doc/hw/usb.md. The boot suite runs first, before
 * any other suite changes a clock.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <pmb887x.h>
#include <hal/boot.h>
#include <hal/os.h>

#include "../tap.h"

#define SCTLR_M (1u << 0)
#define SCTLR_C (1u << 2)
#define SCTLR_I (1u << 12)
#define SCTLR_V (1u << 13)

struct reg {
	const char *name;
	volatile uint32_t *addr;
	uint32_t value;
};

#define REG(r, v) {#r, &(r), (v)}

static const struct reg clock_regs[] = {
        REG(CGU_OSC, 0x01070505),
        REG(CGU_CON0, 0x1120080B),
        REG(CGU_CON1, 0x00420002),
        REG(CGU_CON2, 0x00002020),
        REG(CGU_CON3, 0x00000302),
        REG(STM_CLC, 0x001A1A14),
};

static const struct reg ebu_regs[] = {
        REG(EBU_CON, 0x04000000),
        REG(EBU_ADDRSEL(1), 0xA8000031),
        REG(EBU_BUSCON(1), 0x30720200),
        REG(EBU_SDRMCON(0), 0x00D7A870),
        REG(EBU_SDRMOD(0), 0x00000033),
        REG(EBU_BUSCON(0), 0xA2520E00),
        REG(EBU_ADDRSEL(3), 0xC0000041),
#if FW89_IMAGE_HAS_EL71
        REG(EBU_BFCON, 0x00004D03),
        REG(EBU_ADDRSEL(0), 0xA0000011),
        REG(EBU_BUSAP(0), 0x8CE11222),
#elif FW89_IMAGE_HAS_S75
        REG(EBU_BFCON, 0x00004F43),
        REG(EBU_ADDRSEL(0), 0xA0000021),
        REG(EBU_BUSAP(0), 0x89221222),
        REG(EBU_ADDRSEL(2), 0xA2000021),
        REG(EBU_BUSCON(2), 0x80522601), /* the stock's, write-protected */
#endif
};

static void check_regs(const struct reg *regs, unsigned int n) {
	for (unsigned int i = 0; i < n; i++)
		tap_eq_u32(regs[i].name, regs[i].value, *regs[i].addr);
}

static uint32_t sctlr(void) {
	uint32_t v;

	__asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(v));
	return v;
}

/*
 * Writes a distinct word at SDRAM base + 2^k for every address line, then reads them all back: a
 * missing or shorted line makes two of them alias. .data and .bss live at the start of SDRAM, so
 * each word is restored afterwards, with IRQ masked throughout.
 */
static bool sdram_address_lines(void) {
	enum {
		LINES = 24
	};
	volatile uint32_t *const base = (volatile uint32_t *)HAL_SDRAM_BASE;
	uint32_t saved[LINES + 1];
	bool ok = true;

	_Static_assert(HAL_SDRAM_SIZE == 1u << LINES, "one word per address line");
	hal_irqstate_t state = hal_irq_save();
	saved[0] = base[0];
	for (unsigned k = 2; k < LINES; k++)
		saved[k] = base[(1u << k) / 4];
	base[0] = 0x5A5A0000;
	for (unsigned k = 2; k < LINES; k++)
		base[(1u << k) / 4] = 0x5A5A0000 | k;
	ok = base[0] == 0x5A5A0000;
	for (unsigned k = 2; k < LINES; k++)
		ok = ok && base[(1u << k) / 4] == (0x5A5A0000 | k);
	for (unsigned k = 2; k < LINES; k++)
		base[(1u << k) / 4] = saved[k];
	base[0] = saved[0];
	hal_irq_restore(state);
	return ok;
}

HALTEST_SUITE(boot) {
	tap_eq_u32("hal_boot_early reports no SCU watchdog left on", 0,
	        haltest_boot_flags & HAL_BOOT_SCU_WDT_ON);
	tap_ok((SCU_WDT_SR & SCU_WDT_SR_WDTDS) != 0, "the SCU watchdog is disabled");

	uint32_t c = sctlr();
	tap_ok((c & (SCTLR_M | SCTLR_C | SCTLR_V)) == 0 && (c & SCTLR_I) != 0,
	        "MMU and D-cache off, I-cache on, low vectors (SCTLR %08x)", (unsigned)c);

	tap_eq_u32("hal_clock_cpu_hz is 208 MHz", 208000000, hal_clock_cpu_hz());
	tap_eq_u32("hal_clock_fpi1_hz is 52 MHz", 52000000, hal_clock_fpi1_hz());
	tap_ok((CGU_STAT & CGU_STAT_LOCK) != 0, "the PLL is locked");
	check_regs(clock_regs, sizeof(clock_regs) / sizeof(clock_regs[0]));
	check_regs(ebu_regs, sizeof(ebu_regs) / sizeof(ebu_regs[0]));

	tap_eq_u32("hal_boot_hwid is the board's hardware ID", fw89_board()->hardware_id, hal_boot_hwid());
	tap_ok(sdram_address_lines(), "SDRAM: 24 address lines, no aliasing");
}
