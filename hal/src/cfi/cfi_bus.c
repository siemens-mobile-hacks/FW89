/* SPDX-License-Identifier: MIT */
/*
 * The NOR driver's bus (cfi-internal.h): its only store to the flash, hal_cfi_put(), with the
 * window's write protection lifted for that one store, and its reads. The stock firmware writes
 * every flash command through the asynchronous alias CS4 (CS2 or CS6 on the second chip) with the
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

#define PSR_I  0x80u
#define PSR_IF 0xC0u

/* The bus cycles; test/host/flashmap puts a model of the chip behind them. */
#ifndef CFI_STORE16
#define CFI_STORE16(addr, value) (*(volatile uint16_t *)(addr) = (value))
#define CFI_LOAD16(addr)         (*(volatile uint16_t *)(addr))
#endif

/* Bit n: the chip behind window n (2, 4 or 6) has AMD's command set. */
static uint32_t g_amd_windows;
static volatile uint32_t g_sequence;
static volatile uint32_t g_last_put;
#ifdef CFI_RECOVERS
static volatile bool g_recovering;
#endif

/* Inlining saves two calls per halfword while the buffer load holds IRQs masked. */
static HAL_ALWAYS_INLINE uint32_t mask_interrupts(void) {
	uint32_t cpsr = 0;

#ifdef __arm__
	__asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
	__asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr | PSR_IF) : "memory");
#endif
	g_sequence++;
	return cpsr;
}

static HAL_ALWAYS_INLINE void restore_interrupts(uint32_t cpsr) {
	g_sequence--;
#ifdef __arm__
	__asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr) : "memory");
#else
	(void)cpsr;
#endif
}

HAL_RAMFUNC uint32_t cfi_irq_mask(void) {
	return mask_interrupts();
}

HAL_RAMFUNC void cfi_irq_restore(uint32_t cpsr) {
	restore_interrupts(cpsr);
}

HAL_RAMFUNC bool cfi_irq_waiting(uint32_t cpsr, unsigned min_priority) {
#ifdef __arm__
	return !(cpsr & PSR_I) &&
	       (VIC_IRQ_CON & VIC_IRQ_CON_PRIORITY) >= (min_priority << VIC_IRQ_CON_PRIORITY_SHIFT);
#else
	(void)cpsr;
	(void)min_priority;
	return false;
#endif
}

HAL_RAMFUNC uint32_t cfi_time_us(void) {
#ifdef __arm__
	return STM_TIM0;
#else
	return 0;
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

/* The second die uses CS6 for commands when CS2 is in burst mode (s75-flash-boot.md). */
static HAL_ALWAYS_INLINE unsigned window(uint32_t addr) {
	uint32_t cs2 = EBU_ADDRSEL(2);

	if (!(cs2 & EBU_ADDRSEL_REGENAB) || addr < (cs2 & 0xFFFFF000u))
		return 4;
	return EBU_ADDRSEL(6) == cs2 ? 6 : 2;
}

HAL_RAMFUNC void cfi_set_amd(uint32_t addr) {
	g_amd_windows |= 1u << window(addr);
}

#ifdef CFI_RECOVERS
/* The store that faulted left its window's write protection lifted. */
HAL_RAMFUNC uint32_t cfi_recover_begin(bool *is_amd) {
	unsigned cs = window(g_last_put);

	EBU_BUSCON(cs) |= EBU_BUSCON_WRITE;
	*is_amd = g_amd_windows & (1u << cs);
	g_recovering = true;
	return g_last_put;
}

HAL_RAMFUNC void cfi_recover_end(void) {
	g_recovering = false;
	g_sequence = 0;
}

/* Data that clears no bit, the resets and the unlock before one, and the DYB mode's end. */
static HAL_ALWAYS_INLINE bool recovers(uint16_t value) {
	return g_recovering && (value == 0xFFFF || value == 0xF0 || value == 0xAA || value == 0x55 ||
	                               value == 0x90 || value <= 1 || harmless(value));
}
#else
#define recovers(value) false
#endif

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
	bool ok = g_amd_windows & (1u << cs) ? cfi_amd_allowed(cs != 4, addr, value)
	                                     : harmless(value) || hal_cfi_writable(addr, 2);

	if (!ok && !recovers(value))
		hal_panic("cfi: 0x%04x to 0x%08lx refused: outside the writable flash", value,
		        (unsigned long)addr);
	uint32_t s = mask_interrupts();
	uint32_t buscon = EBU_BUSCON(cs);

	g_last_put = addr;
	EBU_BUSCON(cs) = buscon & ~EBU_BUSCON_WRITE;
	CFI_STORE16(addr, value);
	EBU_BUSCON(cs) = buscon;
	restore_interrupts(s);
}
