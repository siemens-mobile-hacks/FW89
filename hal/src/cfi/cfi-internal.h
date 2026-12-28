/* SPDX-License-Identifier: MIT */
/*
 * cfi_bus.c owns the only flash store, hal_cfi_put(). The libnor drivers included by
 * cfi.c and the protection and recovery paths in cfi_amd.c and cfi_crash.c all use that
 * guard. The host tests substitute chip models below it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/cfi.h>

#ifdef __arm__
#include "../hal-internal.h"
#else
#define HAL_RAMFUNC
#define HAL_ALWAYS_INLINE inline __attribute__((always_inline))
#endif

/* The images with the crash writer (cfi_crash.c). */
#if !defined(FW89_RAMBOOT) && !defined(FW89_UPDATER)
#define CFI_RECOVERS 1
#endif

/* AMD status bits (doc/hw/nor-flash.md fact 30). */
#define CFI_AMD_DQ1 (1u << 1) /* write-buffer abort */
#define CFI_AMD_DQ5 (1u << 5) /* exceeded timing limits */
#define CFI_AMD_DQ6 (1u << 6) /* toggles while busy */
#define CFI_AMD_SUSPEND_US 20u
#define CFI_AMD_RESUME     0x30

/* cfi_bus.c */
HAL_CFI_FN uint16_t cfi_get(uint32_t addr);
HAL_CFI_FN uint32_t cfi_irq_mask(void);
HAL_CFI_FN void cfi_irq_restore(uint32_t cpsr);
/* Whether an interrupt waits for cfi_irq_restore(cpsr); false when cpsr has them masked too. */
HAL_CFI_FN bool cfi_irq_waiting(uint32_t cpsr);
/* The STM's microseconds, read without leaving SRAM. */
HAL_CFI_FN uint32_t cfi_time_us(void);
/* The chip at addr answered with AMD's command set: hal_cfi_put() checks its cycles from now on
 * with cfi_amd_allowed() instead of the Intel/ST rule. */
HAL_CFI_FN void cfi_set_amd(uint32_t addr);

/* Non-zero while a command sequence holds IRQ masked (cfi_irq_mask() without its restore yet):
 * a panic seen then came from inside the driver, with the chip possibly half-way through. */
HAL_CFI_FN uint32_t cfi_in_sequence(void);

#ifdef CFI_RECOVERS
/* cfi_crash.c, in a panic out of such a sequence: from here on hal_cfi_put() lets through what ends
 * one without changing a cell. The address of the last cycle, and whether its chip is AMD's. */
HAL_CFI_FN uint32_t cfi_recover_begin(bool *is_amd);
HAL_CFI_FN void cfi_recover_end(void);
/* cfi_amd.c: forgets the sequence. The DYB cycles sent (0: none), with their sector and value. */
HAL_CFI_FN unsigned cfi_recover_dyb(uint32_t *sector, uint16_t *value);
#endif

/* cfi.c, flash images: lets hal_cfi_writable() accept the EXIT region [start, start + size)
 * (cfi_crash.c only, IRQ and FIQ masked); size 0 closes it again. */
HAL_CFI_FN void cfi_exit_open(uint32_t start, uint32_t size);
/* cfi.c, SGOLD: [addr, addr + len) lies in the stock's volumes or in FW89's disk, as the storage has
 * opened them (doc/hw/sgold-flash.md). */
HAL_CFI_FN bool hal_cfi_s66_ffs(uint32_t addr, uint32_t len);
/* cfi.c, flash images: [addr, addr + len) lies in the EXIT region cfi_exit_open() has open. */
HAL_CFI_FN bool cfi_exit_opened(uint32_t addr, uint32_t len);
/* cfi.c, flash images: [addr, addr + len) lies in the block hal_cfi_apps_open() has open. */
HAL_CFI_FN bool cfi_apps_opened(uint32_t addr, uint32_t len);
/* cfi.c, flash images but the SGOLD's: [addr, addr + len) lies in the open data region. */
HAL_CFI_FN bool cfi_disk_opened(uint32_t addr, uint32_t len);

/* cfi.c: the address of a program or erase told to suspend, until resume or completion. */
HAL_CFI_FN uint32_t cfi_suspended(void);

/* Intel lock change inside an already checked block, IRQ masked. */
HAL_CFI_FN void cfi_lock_start(uint32_t addr, bool locked);
/* The caller has checked the range and polls for completion. EXIT pads with erased
 * words to the end of the buffer, with no temporary copy on the panic stack. */
enum cfi_program_mode { CFI_WORD, CFI_BUFFER, CFI_EXIT_BUFFER };
HAL_CFI_FN int cfi_program_start(const struct hal_cfi_chip *chip, uint32_t addr,
        const uint8_t *src, uint32_t len, enum cfi_program_mode mode);

/* cfi_amd.c */
/* Suspend follows the die. Permission to change a volatile DYB also depends on the phone. */
static HAL_ALWAYS_INLINE bool cfi_s29ws256n(const struct hal_cfi_chip *c) {
	return c->cmdset == HAL_CFI_CMDSET_AMD && c->vendor == 1 && c->device == 0x227E &&
	       c->device2 == 0x2230;
}

static HAL_ALWAYS_INLINE bool cfi_amd_dyb_known(const struct hal_cfi_chip *c) {
#ifndef CFI_S66
	if (!fw89_board_is(FW89_PHONE_S75) && !fw89_board_is(FW89_PHONE_C81))
		return false;
#endif
	return cfi_s29ws256n(c);
}
/* Whether hal_cfi_put() may send value to addr on an AMD chip, by the command sequence the cycle
 * belongs to; window keeps the two chip selects' sequences apart. */
HAL_CFI_FN bool cfi_amd_allowed(unsigned window, uint32_t addr, uint16_t value);
/* Autoselect at q's bank: manufacturer << 32 | device word 1 << 16 | device word 0x0E. */
HAL_CFI_FN uint64_t cfi_amd_id(uint32_t q);
/* Autoselect sector protection of the sector at sector: 1 protected (DYB or PPB), 0 not. */
HAL_CFI_FN int cfi_amd_protected(uint32_t sector);
/*
 * Waits with IRQ enabled until the operation at addr (an address in its bank) ends and min_busy_us
 * has passed since start: 0, HAL_CFI_ERR_PROGRAM or HAL_CFI_ERR_ERASE (DQ5, erase true),
 * HAL_CFI_ERR_SEQUENCE (write-buffer abort, DQ1), after which the chip is reset to reading array
 * data, or HAL_CFI_ERR_TIMEOUT, after which it may still be busy.
 */
HAL_CFI_FN int cfi_amd_wait(uint32_t sector, uint32_t addr, uint32_t start, uint32_t timeout_us,
        uint32_t min_busy_us, bool erase, bool sleep);
/* Flash images: clears or sets the volatile DYB of an EXIT sector, while cfi_exit_open() has
 * the region open. */
HAL_CFI_FN int cfi_exit_dyb(const struct hal_cfi_chip *chip, uint32_t sector, bool protect);
/* One look: 1 while the operation at addr runs, else what cfi_amd_wait() returns. */
HAL_CFI_FN int cfi_amd_poll(uint32_t sector, uint32_t addr, bool erase);
