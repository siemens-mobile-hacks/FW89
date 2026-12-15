/* SPDX-License-Identifier: MIT */
/*
 * The NOR driver's bus (cfi-internal.h): its only store to the flash, hal_cfi_put(), with the
 * window's write protection lifted for that one store, and its reads. The stock firmware writes
 * every flash command through the asynchronous alias CS4 (or the second chip's CS2) with the
 * protection lifted for the moment (doc/hw/nor-flash.md facts 9-11).
 */
#include <stdbool.h>
#include <stdint.h>

#include <hal/cfi.h>
#include <hal/os.h>
#include <pmb887x.h>

#include "cfi-internal.h"

#define CMD_CLEAR_STATUS 0x50
#define CMD_READ_STATUS  0x70
#define CMD_READ_ID      0x90
#define CMD_QUERY        0x98
#define CMD_READ_ARRAY   0xFF

#define PSR_I (1u << 7)

/* The bus cycles; test/host/flashmap puts a model of the chip behind them. */
#ifndef CFI_STORE16
#define CFI_STORE16(addr, value) (*(volatile uint16_t *)(addr) = (value))
#define CFI_LOAD16(addr)         (*(volatile uint16_t *)(addr))
#endif

/* Bit n: the chip behind window n (2 or 4) has AMD's command set. */
static uint32_t g_amd_windows;
static volatile uint32_t g_sequence;

HAL_RAMFUNC uint32_t cfi_irq_mask(void) {
	uint32_t cpsr = 0;

#ifdef __arm__
	__asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
	__asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr | PSR_I) : "memory");
#endif
	g_sequence++;
	return cpsr;
}

HAL_RAMFUNC void cfi_irq_restore(uint32_t cpsr) {
	g_sequence--;
#ifdef __arm__
	__asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr) : "memory");
#else
	(void)cpsr;
#endif
}

HAL_RAMFUNC uint32_t cfi_in_sequence(void) {
	return g_sequence;
}

HAL_RAMFUNC uint16_t cfi_get(uint32_t addr) {
	return CFI_LOAD16(addr);
}

/* Commands that change nothing on an Intel/ST chip: they may go to any address of it. */
static HAL_ALWAYS_INLINE bool harmless(uint16_t value) {
	return value == CMD_READ_ARRAY || value == CMD_QUERY || value == CMD_READ_ID ||
	       value == CMD_READ_STATUS || value == CMD_CLEAR_STATUS;
}

/* The window whose write protection guards addr: the second chip's own CS2 where it is mapped,
 * else CS4, the asynchronous alias of CS0 (fact 10). */
static HAL_ALWAYS_INLINE unsigned window(uint32_t addr) {
	uint32_t cs2 = EBU_ADDRSEL(2);

	return (cs2 & EBU_ADDRSEL_REGENAB) && addr >= (cs2 & 0xFFFFF000u) ? 2 : 4;
}

HAL_RAMFUNC void cfi_set_amd(uint32_t addr) {
	g_amd_windows |= 1u << window(addr);
}

/*
 * Every write to the flash goes through here, and nothing else lifts a flash window's write
 * protection: no other file but the boot's EBU set-up names the EBU's window registers
 * (tools/ramboot/check_flash_writes.py checks both for a RAM-boot image). On an Intel/ST chip a
 * command that changes the chip, and a program's data, go only to hal_cfi_writable() addresses;
 * on an AMD chip every cycle must belong to a sequence cfi_amd_allowed() accepts. Anything else is
 * a bug, and stops the phone before it reaches the bus.
 */
HAL_RAMFUNC __attribute__((noinline)) void hal_cfi_put(uint32_t addr, uint16_t value) {
	unsigned cs = window(addr);
	bool ok = g_amd_windows & (1u << cs) ? cfi_amd_allowed(cs == 2, addr, value)
	                                     : harmless(value) || hal_cfi_writable(addr, 2);

	if (!ok)
		hal_panic("cfi: 0x%04x to 0x%08lx refused: outside the writable flash", value,
		        (unsigned long)addr);
	uint32_t s = cfi_irq_mask();
	uint32_t buscon = EBU_BUSCON(cs);

	EBU_BUSCON(cs) = buscon & ~EBU_BUSCON_WRITE;
	CFI_STORE16(addr, value);
	EBU_BUSCON(cs) = buscon;
	cfi_irq_restore(s);
}
