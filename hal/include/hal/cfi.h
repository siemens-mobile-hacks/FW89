/* SPDX-License-Identifier: MIT */
/*
 * NOR flash with the Intel/ST command sets, 0x0001 (Intel extended, the S75's Intel chips) and
 * 0x0200 (Intel performance, the EL71's ST M58PR512LE), and AMD's, 0x0002 (the Spansion S29WS256N
 * of the owner's S75). Facts and sources: doc/hw/nor-flash.md.
 *
 * Every function that sends commands to the flash runs from SRAM (.ramfunc) and masks IRQ only
 * while it writes a command sequence. While a program or erase runs, the target's partition
 * reads status, not data: code and anything an interrupt handler touches must live in another
 * read-while-write partition (doc/architecture.md section 4). Waits poll with IRQ enabled.
 *
 * Addresses are CPU addresses inside the chip's window; program and erase take the address of
 * any byte in the block they work on. The caller decides which addresses may be written
 * (platform/flashmap). This driver refuses, as a last line, any program, erase or lock outside
 * hal_cfi_writable(): the data region in a flash image, the stock FFS volumes in a RAM boot
 * (doc/decisions.md D38, amended 2026-12-11).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HAL_CFI_MAX_REGIONS 4

/* The functions live in SRAM, too far from flash for BL. */
#ifdef __arm__
#define HAL_CFI_FN __attribute__((long_call))
#else
#define HAL_CFI_FN
#endif

/* Return values: 0 or one of these. */
#define HAL_CFI_ERR_PARAM    (-1)  /* address, length or alignment */
#define HAL_CFI_ERR_NOCHIP   (-2)  /* no CFI answer, or an unknown command set */
#define HAL_CFI_ERR_LOCKED   (-3)  /* SR1, or an AMD sector protected (DYB or PPB) */
#define HAL_CFI_ERR_VPP      (-4)  /* SR3: program/erase voltage low */
#define HAL_CFI_ERR_PROGRAM  (-5)  /* SR4, or AMD DQ5 in a program */
#define HAL_CFI_ERR_ERASE    (-6)  /* SR5, or AMD DQ5 in an erase */
#define HAL_CFI_ERR_SEQUENCE (-7)  /* SR4 and SR5, or AMD DQ1: a sequence the chip refused */
#define HAL_CFI_ERR_REGION   (-8)  /* SR8/SR9: programming-region violation (0x0200 chips) */
#define HAL_CFI_ERR_TIMEOUT  (-9)  /* not ready within the CFI maximum time */
#define HAL_CFI_ERR_VERIFY   (-10) /* read back differs after a successful program */
#define HAL_CFI_ERR_REFUSED  (-11) /* outside hal_cfi_writable(): nothing was sent */

/* Status register bits. */
#define HAL_CFI_SR_READY         (1u << 7)
#define HAL_CFI_SR_ERASE_SUSPEND (1u << 6)
#define HAL_CFI_SR_ERASE_ERR     (1u << 5)
#define HAL_CFI_SR_PROGRAM_ERR   (1u << 4)
#define HAL_CFI_SR_VPP_ERR       (1u << 3)
#define HAL_CFI_SR_PROG_SUSPEND  (1u << 2)
#define HAL_CFI_SR_LOCKED        (1u << 1)
#define HAL_CFI_SR_REGION_ERR    (3u << 8)

/* PRI feature bits (CFI primary extended query, offset 5). */
#define HAL_CFI_FEAT_ERASE_SUSPEND   (1u << 1)
#define HAL_CFI_FEAT_PROGRAM_SUSPEND (1u << 2)
#define HAL_CFI_FEAT_PROTECTION      (1u << 6)
#define HAL_CFI_FEAT_PARTITIONS      (1u << 9)

#define HAL_CFI_CMDSET_INTEL_EXT  0x0001u
#define HAL_CFI_CMDSET_INTEL_PERF 0x0200u
#define HAL_CFI_CMDSET_AMD        0x0002u

/* count blocks of size bytes each, from offset (within the chip). */
struct hal_cfi_region {
	uint32_t offset;
	uint32_t count;
	uint32_t size;
};

struct hal_cfi_chip {
	uint32_t base; /* CPU address of the chip's first byte */
	uint32_t size;
	uint16_t vendor;
	uint16_t device;
	uint16_t device2; /* AMD: autoselect word 0x0E (the S29WS256N's 0x2230); else 0 */
	uint16_t cmdset;
	uint16_t buffer_size; /* write buffer, bytes */
	uint32_t features;    /* Intel/ST PRI feature bits; 0 on AMD chips */
	uint8_t nregions;
	struct hal_cfi_region region[HAL_CFI_MAX_REGIONS]; /* erase blocks */
	uint8_t nparts;
	struct hal_cfi_region part[HAL_CFI_MAX_REGIONS]; /* read-while-write partitions (AMD banks) */
	/* CFI typical times and the maximum the chip may take (CFI 0x1F-0x26). */
	uint32_t word_us, buffer_us, erase_ms;
	uint32_t word_max_us, buffer_max_us, erase_max_ms;
};

/*
 * Reads the CFI and identifier data through the partition at query (64 KiB aligned) of a chip,
 * whose base is query rounded down to the chip size. Fills *chip.
 */
HAL_CFI_FN int hal_cfi_probe(uint32_t query, struct hal_cfi_chip *chip);

/* Erase block or partition containing addr: start and size, or HAL_CFI_ERR_PARAM. */
HAL_CFI_FN int hal_cfi_block(
        const struct hal_cfi_chip *chip, uint32_t addr, uint32_t *start, uint32_t *size);
HAL_CFI_FN int hal_cfi_partition(
        const struct hal_cfi_chip *chip, uint32_t addr, uint32_t *start, uint32_t *size);

/*
 * Block lock state from the identifier space: bit 0 locked, bit 1 locked down; or an error. AMD:
 * 1 when the sector is protected (autoselect sector protection: DYB or PPB), else 0.
 *
 * hal_cfi_unlock and hal_cfi_lock work on an Intel/ST block's lock bits. On an AMD chip they send
 * no protection command (FW89 never changes a sector's protection): unlock reads the sector's
 * protection and returns HAL_CFI_ERR_LOCKED for a protected one, lock does nothing.
 */
HAL_CFI_FN int hal_cfi_lock_state(const struct hal_cfi_chip *chip, uint32_t addr);
HAL_CFI_FN int hal_cfi_unlock(const struct hal_cfi_chip *chip, uint32_t addr);
HAL_CFI_FN int hal_cfi_lock(const struct hal_cfi_chip *chip, uint32_t addr);

/*
 * Programs len bytes from src at addr (both even) with buffered programs that never cross a
 * write-buffer boundary, then compares the result. src may be anywhere except this chip.
 */
HAL_CFI_FN int hal_cfi_program(
        const struct hal_cfi_chip *chip, uint32_t addr, const void *src, size_t len);
/* One word with the single-word program command. */
HAL_CFI_FN int hal_cfi_program_word(const struct hal_cfi_chip *chip, uint32_t addr, uint16_t value);

/* Erases the block containing addr and waits for it; an AMD sector is read back blank. */
HAL_CFI_FN int hal_cfi_erase(const struct hal_cfi_chip *chip, uint32_t addr);

/*
 * Erase in steps: start, then poll until it returns 0 (done) or an error; 1 means busy.
 * hal_cfi_suspend stops a running erase so that the partition can be read: 1 means suspended,
 * 0 means the erase had already finished. hal_cfi_resume continues a suspended erase. Between
 * suspend and resume the partition reads array data. AMD chips: no suspend or resume
 * (HAL_CFI_ERR_PARAM).
 */
HAL_CFI_FN int hal_cfi_erase_start(const struct hal_cfi_chip *chip, uint32_t addr);
HAL_CFI_FN int hal_cfi_poll(const struct hal_cfi_chip *chip, uint32_t addr);
HAL_CFI_FN int hal_cfi_suspend(const struct hal_cfi_chip *chip, uint32_t addr);
HAL_CFI_FN int hal_cfi_resume(const struct hal_cfi_chip *chip, uint32_t addr);

/* Installed S66 only. Extend the default stock-only bounds to include
 * reclaimable sectors after validating a pool or confirming a reset. */
HAL_CFI_FN void hal_cfi_s66_pool(bool enabled);
/* Whether [addr, addr + len) may be programmed, erased or (un)locked. */
HAL_CFI_FN bool hal_cfi_writable(uint32_t addr, uint32_t len);
/* Writes one word to the flash with its window's write protection lifted for it: the driver's
 * only write. A command that changes the chip outside hal_cfi_writable() panics, and on an AMD
 * chip so does any cycle outside a program, erase, reset or identification sequence. */
HAL_CFI_FN void hal_cfi_put(uint32_t addr, uint16_t value);
/* Writes a command word to addr as a sequence would (for tests of the error paths). */
HAL_CFI_FN void hal_cfi_command(uint32_t addr, uint16_t cmd);
/* The status register of the partition at addr; the partition is left in read-array mode. */
HAL_CFI_FN uint16_t hal_cfi_status(uint32_t addr);

/* Maps a status register value to 0 or a HAL_CFI_ERR_* code. */
HAL_CFI_FN int hal_cfi_decode_status(uint16_t sr);
const char *hal_cfi_strerror(int err);

enum { HAL_CFI_PHASE_BUFFER_SETUP = 1, HAL_CFI_PHASE_BUFFER = 2, HAL_CFI_PHASE_WORD = 3 };
/* The last Intel/ST program's phase, its last status register read and the microseconds it
 * had waited then: what a failure log reports. */
void hal_cfi_last_status(uint8_t *phase, uint16_t *sr, uint32_t *us);

/*
 * Keeps every program and erase in status mode for at least us microseconds after its command
 * (0, the default, waits only for the chip). Used by the read-while-write proof so that timer
 * interrupts land while a data partition is busy, independent of the chip's real timing.
 */
HAL_CFI_FN void hal_cfi_set_min_busy(uint32_t us);
/* Number of operations so far during which a partition was out of read-array mode. */
HAL_CFI_FN uint32_t hal_cfi_busy_count(void);
/* Non-zero while an operation keeps a partition out of read-array mode. */
HAL_CFI_FN int hal_cfi_busy(void);
