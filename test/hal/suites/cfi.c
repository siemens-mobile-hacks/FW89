// SPDX-License-Identifier: MIT
/*
 * hal/cfi: identification, geometry, lock, program, erase, suspend/resume and the error paths,
 * on the first two erase blocks of the data region (blank in a flash from fw89img build-flash) and,
 * on the S75, on a parameter block of the second chip. Expected values: doc/hw/nor-flash.md.
 * Every block the suite writes is erased and locked again at the end.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <pmb887x.h>
#include <hal/stm.h>
#include <hal/wdt.h>

#include "../tap.h"

#if FW89_IMAGE_HAS_EL71 || FW89_IMAGE_HAS_S68
#define VENDOR     0x0020u
#define DEVICE     0x8819u
#define CMDSET     HAL_CFI_CMDSET_INTEL_PERF
#define CHIP_SIZE  0x04000000u
#define BUFFER     1024u
#define PART_SIZE  0x00800000u
#define PART_COUNT 8u
#else
#define VENDOR     0x0089u
#define DEVICE     0x880Du
#define CMDSET     HAL_CFI_CMDSET_INTEL_EXT
#define CHIP_SIZE  0x02000000u
#define BUFFER     64u
#define PART_SIZE  0x00200000u
#define PART_COUNT 16u
#endif

static struct hal_cfi_chip chip;
static uint8_t pattern[2 * BUFFER + 10];

static volatile uint16_t *w16(uint32_t addr) {
	return (volatile uint16_t *)addr;
}

static bool blank(uint32_t addr, uint32_t len) {
	for (uint32_t off = 0; off < len; off += 4) {
		if (*(volatile uint32_t *)(addr + off) != 0xFFFFFFFFu)
			return false;
		if ((off & 0xFFFF) == 0)
			hal_pmic_wdt_poll();
	}
	return true;
}

static bool equal(uint32_t addr, const uint8_t *p, uint32_t len) {
	for (uint32_t i = 0; i < len; i++) {
		if (*(volatile uint8_t *)(addr + i) != p[i])
			return false;
	}
	return true;
}

static void test_probe(void) {
	int ret = hal_cfi_probe(fw89_board()->data_start, &chip);
	tap_eq_u32("probe at the data region succeeds", 0, (uint32_t)ret);
	tap_eq_u32("vendor", VENDOR, chip.vendor);
	tap_eq_u32("device", DEVICE, chip.device);
	tap_eq_u32("command set", CMDSET, chip.cmdset);
	tap_eq_u32("chip base", FW89_FLASH_BASE, chip.base);
	tap_eq_u32("chip size", CHIP_SIZE, chip.size);
	tap_eq_u32("write buffer", BUFFER, chip.buffer_size);
	tap_eq_u32("partition count", PART_COUNT, chip.part[0].count + chip.part[1].count);
	tap_eq_u32("partition size", PART_SIZE, chip.part[0].size);
	tap_ok(chip.features & HAL_CFI_FEAT_PROGRAM_SUSPEND, "program suspend is declared");
	tap_ok(chip.features & HAL_CFI_FEAT_ERASE_SUSPEND, "erase suspend is declared");
	tap_ok(chip.features & HAL_CFI_FEAT_PARTITIONS, "read-while-write partitions are declared");

	uint32_t start, size;
	hal_cfi_block(&chip, fw89_board()->data_start, &start, &size);
	/* The C81's 256 KiB data blocks are two erase blocks of its chips each. */
	tap_eq_u32("erase block at the data region",
	        FW89_IMAGE_HAS_C81 ? 0x20000 : fw89_board()->flash_block, size);
	hal_cfi_partition(&chip, fw89_board()->data_start, &start, &size);
	tap_eq_u32("data region starts a partition", fw89_board()->data_start, start);
	static const uint32_t apps[FW89_FLASH_APPS_COUNT][2] = FW89_FLASH_APPS_SPANS;
	for (unsigned a = 0; a < FW89_FLASH_APPS_COUNT; a++) {
		hal_cfi_partition(&chip, apps[a][0], &start, &size);
		tap_eq_u32("apps region starts a partition", apps[a][0], start);
	}
	hal_cfi_partition(&chip, FW89_FLASH_FW_START + FW89_FLASH_FW_SIZE - 1, &start, &size);
	tap_ok(start + size <= apps[0][0], "fw ends in a partition below the apps regions");
	tap_diag("chip %04X:%04X cmdset %04X, %u partitions of %lu KiB, buffer %u B, typ word %lu us, "
	         "buffer %lu us, erase %lu ms",
	        chip.vendor, chip.device, chip.cmdset,
	        (unsigned)(chip.part[0].count + chip.part[1].count),
	        (unsigned long)(chip.part[0].size >> 10), chip.buffer_size, (unsigned long)chip.word_us,
	        (unsigned long)chip.buffer_us, (unsigned long)chip.erase_ms);
	static struct hal_cfi_chip other;
	tap_eq_u32("probe refuses an unaligned query address", (uint32_t)HAL_CFI_ERR_PARAM,
	        (uint32_t)hal_cfi_probe(fw89_board()->data_start + 2, &other));
}

static void test_locks(uint32_t blk) {
	tap_eq_u32("block is locked after reset", 1, (uint32_t)hal_cfi_lock_state(&chip, blk));
	tap_eq_u32("program of a locked block fails", (uint32_t)HAL_CFI_ERR_LOCKED,
	        (uint32_t)hal_cfi_program_word(&chip, blk, 0x5AA5));
	tap_eq_u32("locked block keeps its data", 0xFFFF, *w16(blk));
	tap_eq_u32("erase of a locked block fails", (uint32_t)HAL_CFI_ERR_LOCKED,
	        (uint32_t)hal_cfi_erase(&chip, blk));
	tap_eq_u32("error is cleared afterwards", 0,
	        hal_cfi_status(blk) & (HAL_CFI_SR_LOCKED | HAL_CFI_SR_ERASE_ERR));
	tap_eq_u32("unlock", 0, (uint32_t)hal_cfi_unlock(&chip, blk));
	tap_eq_u32("block is unlocked", 0, (uint32_t)hal_cfi_lock_state(&chip, blk));
}

static void test_program(uint32_t blk, uint32_t blk_size) {
	for (unsigned i = 0; i < sizeof(pattern); i++)
		pattern[i] = (uint8_t)(i * 37 + 11);

	uint32_t t0 = hal_stm_us();
	tap_eq_u32("erase", 0, (uint32_t)hal_cfi_erase(&chip, blk));
	uint32_t erase_us = hal_stm_us() - t0;
	tap_ok(blank(blk, blk_size), "erased block reads 0xFF");

	t0 = hal_stm_us();
	tap_eq_u32("single word program", 0, (uint32_t)hal_cfi_program_word(&chip, blk, 0x5AA5));
	uint32_t word_us = hal_stm_us() - t0;
	tap_eq_u32("single word reads back", 0x5AA5, *w16(blk));

	uint32_t a = blk + BUFFER;
	t0 = hal_stm_us();
	tap_eq_u32("full buffer program", 0, (uint32_t)hal_cfi_program(&chip, a, pattern, BUFFER));
	uint32_t buffer_us = hal_stm_us() - t0;
	tap_ok(equal(a, pattern, BUFFER), "full buffer reads back");

	a = blk + 4 * BUFFER - 6;
	tap_eq_u32("program across buffer boundaries", 0,
	        (uint32_t)hal_cfi_program(&chip, a, pattern, sizeof(pattern)));
	tap_ok(equal(a, pattern, sizeof(pattern)), "program across buffer boundaries reads back");
	tap_ok(*w16(a - 2) == 0xFFFF && *w16(a + sizeof(pattern)) == 0xFFFF,
	        "program leaves its neighbours blank");

	a = blk + 8 * BUFFER;
	tap_eq_u32("program 2 bytes", 0, (uint32_t)hal_cfi_program(&chip, a, pattern, 2));
	tap_eq_u32("program the next 14 bytes", 0,
	        (uint32_t)hal_cfi_program(&chip, a + 2, pattern + 2, 14));
	tap_ok(equal(a, pattern, 16), "pieces of one buffer read back");
	static const uint8_t zeros[2];
	tap_eq_u32("reprogram clears more bits", 0, (uint32_t)hal_cfi_program(&chip, a, zeros, 2));
	tap_eq_u32("reprogrammed word reads 0", 0, *w16(a));
	tap_eq_u32("setting a bit again fails verification", (uint32_t)HAL_CFI_ERR_VERIFY,
	        (uint32_t)hal_cfi_program(&chip, a + 2, (const uint8_t[]){0xFF, 0xFF}, 2));

	tap_eq_u32("odd address is refused", (uint32_t)HAL_CFI_ERR_PARAM,
	        (uint32_t)hal_cfi_program(&chip, blk + 1, pattern, 2));
	tap_eq_u32("odd length is refused", (uint32_t)HAL_CFI_ERR_PARAM,
	        (uint32_t)hal_cfi_program(&chip, blk, pattern, 3));
	tap_eq_u32("program past the chip is refused", (uint32_t)HAL_CFI_ERR_PARAM,
	        (uint32_t)hal_cfi_program(&chip, chip.base + chip.size - 2, pattern, 4));

	tap_diag("emulated times: erase %lu us, word %lu us, full buffer %lu us",
	        (unsigned long)erase_us, (unsigned long)word_us, (unsigned long)buffer_us);
}

#define SHOT VIC_GPTU0_SRC6_IRQ
#define FPI2_MHZ 26u

static volatile uint32_t shot_us;

static void shot(int irq, void *arg) {
	(void)irq;
	(void)arg;
	shot_us = hal_stm_us();
	GPTU_SRC(GPTU0, 6) = MOD_SRC_CLRR | MOD_SRC_SRE;
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR;
}

static uint32_t arm_shot(uint32_t us) {
	GPTU_T2(GPTU0) = 0u - FPI2_MHZ * us;
	shot_us = 0;
	uint32_t start = hal_stm_us();
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ASETR;
	return start;
}

static int finish_program(int r) {
	while (r == 1) {
		do {
			r = hal_cfi_program_poll();
		} while (r == 1);
		if (!r)
			r = hal_cfi_program_next();
	}
	return r;
}

/* The data region starts a partition. Read from its next block while a write to the
 * first one is suspended. Capture the interrupt before resuming the program. */
static void test_interrupted_read(uint32_t blk) {
	static uint8_t reference[512];
	uint32_t addr = blk + 80 * BUFFER, other = blk + fw89_board()->flash_block;
	bool correct = false, served = false;
	memcpy(reference, (const void *)other, sizeof(reference));
	int r = hal_cfi_program_start(&chip, addr, pattern, BUFFER);
	if (r == 1 && hal_cfi_program_access(other, sizeof(reference), true) == HAL_CFI_SUSPENDED) {
		arm_shot(5);
		correct = equal(other, reference, sizeof(reference));
		served = shot_us != 0;
		hal_cfi_program_resume();
	}
	r = finish_program(r);
	tap_ok(correct, "a suspended program allows a read of another block");
	tap_ok(served, "the interrupt ran before the reader resumed the program");
	tap_ok(!r && equal(addr, pattern, BUFFER), "the resumed buffer reads back");
}

/* An interrupt during a buffer's load is served within it, and the data still arrives whole
 * (nor-flash.md fact 39). Buffers of 32 words are too short to break off. */
static void test_load_interrupted(uint32_t blk, bool stepped) {
	uint32_t longest, before, restarts, a = blk + (stepped ? 48 : 16) * BUFFER;
	uint32_t armed = 0, shots = 0, worst = 0, total = 0;

	GPTU_CLC(GPTU0) = 1 << MOD_CLC_RMC_SHIFT;
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR | GPTU_T012RUN_T2BCLRR;
	GPTU_T2CON(GPTU0) = 0;
	GPTU_SRSEL(GPTU0) = GPTU_SRSEL_SSR6_OUV_T2A;
	GPTU_SRC(GPTU0, 6) = MOD_SRC_CLRR | MOD_SRC_SRE;
	hal_irq_attach(SHOT, shot, NULL);
	hal_irq_enable(SHOT);
	hal_cfi_load_stats(&longest, &before);
	/* The verify and the command come first: shots from early to late, one of them in the load. */
	for (uint32_t us = 5; us <= 400; us += 15) {
		armed++;
		uint32_t start = arm_shot(us);
		int ret = stepped ? finish_program(hal_cfi_program_start(&chip, a, pattern, BUFFER))
		                  : hal_cfi_program(&chip, a, pattern, BUFFER);
		total += hal_stm_us() - start;
		if (shot_us) {
			uint32_t elapsed = shot_us - start;
			if (elapsed > us + worst)
				worst = elapsed - us;
			shots++;
		}
		if (ret || !equal(a, pattern, BUFFER)) {
			tap_ok(false, "a shot after %lu us: program %d", (unsigned long)us, ret);
			break;
		}
		a += BUFFER;
	}
	hal_cfi_load_stats(&longest, &restarts);
	if (stepped)
		test_interrupted_read(blk);
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR;
	hal_irq_disable(SHOT);
	hal_irq_attach(SHOT, NULL, NULL);
	tap_eq_u32("timer interrupts served while programming", armed, shots);
	tap_ok(BUFFER == 64 ? restarts == before : restarts > before,
	        "a waiting interrupt breaks off the load");
	tap_diag("emulated %s: %lu us writing, %lu IRQs, longest delay %lu us",
	        stepped ? "stepped" : "synchronous", (unsigned long)total, (unsigned long)shots,
	        (unsigned long)worst);
	tap_diag("emulated: longest load with IRQ off %lu us, %lu broken off", (unsigned long)longest,
	        (unsigned long)(restarts - before));
}

static void test_errors(uint32_t blk) {
	tap_eq_u32("decode: ready", 0, (uint32_t)hal_cfi_decode_status(0x80));
	tap_eq_u32(
	        "decode: locked", (uint32_t)HAL_CFI_ERR_LOCKED, (uint32_t)hal_cfi_decode_status(0x82));
	tap_eq_u32("decode: VPP", (uint32_t)HAL_CFI_ERR_VPP, (uint32_t)hal_cfi_decode_status(0x88));
	tap_eq_u32("decode: program", (uint32_t)HAL_CFI_ERR_PROGRAM,
	        (uint32_t)hal_cfi_decode_status(0x90));
	tap_eq_u32("decode: erase", (uint32_t)HAL_CFI_ERR_ERASE, (uint32_t)hal_cfi_decode_status(0xA0));
	tap_eq_u32("decode: sequence", (uint32_t)HAL_CFI_ERR_SEQUENCE,
	        (uint32_t)hal_cfi_decode_status(0xB0));
	tap_eq_u32("decode: programming region", (uint32_t)HAL_CFI_ERR_REGION,
	        (uint32_t)hal_cfi_decode_status(0x180));

	/* An erase setup followed by something other than its confirm. */
	hal_cfi_command(blk, 0x20);
	hal_cfi_command(blk, 0x00);
	uint16_t sr = hal_cfi_status(blk);
	tap_eq_u32("bad erase confirm gives a sequence error", (uint32_t)HAL_CFI_ERR_SEQUENCE,
	        (uint32_t)hal_cfi_decode_status(sr));
	hal_cfi_command(blk, 0x50);
	tap_eq_u32("clear status clears it", 0, (uint32_t)hal_cfi_decode_status(hal_cfi_status(blk)));
	hal_cfi_command(blk, 0xFF);
	tap_eq_u32("the block reads array data again", 0, *w16(blk + 8 * BUFFER));
}

static void test_nested(uint32_t blk, uint32_t size) {
	uint32_t addr = blk + size, other = addr + size;
	uint16_t reference = *w16(other);
	tap_eq_u32("unlock the second block during erase suspend", 0,
	        (uint32_t)hal_cfi_unlock(&chip, addr));
	int r = hal_cfi_program_start(&chip, addr, pattern, BUFFER);
	/* Serial output takes longer than the program. Collect both results before reporting. */
	bool copied = false, excluded = false;
	if (r == 1) {
		excluded = hal_cfi_program_access(blk, 2, true) == HAL_CFI_WAIT &&
		           hal_cfi_program_access(addr, 2, true) == HAL_CFI_WAIT;
		if (hal_cfi_program_access(other, 2, true) == HAL_CFI_SUSPENDED) {
			copied = *w16(other) == reference;
			hal_cfi_program_resume();
		}
	}
	r = finish_program(r);
	tap_ok(excluded, "both busy blocks are excluded");
	tap_ok(copied, "a nested program suspends for a third block");
	tap_ok(!r && equal(addr, pattern, BUFFER), "program verified with erase still suspended");
	tap_eq_u32("relock before resuming erase", 0, (uint32_t)hal_cfi_lock(&chip, addr));
}

static void test_suspend(uint32_t blk, uint32_t blk_size) {
	bool nested = chip.program_in_erase && blank(blk + blk_size, blk_size);
	if (!nested)
		tap_diag("nested write unavailable, PRI permission %u", chip.program_in_erase);
	tap_eq_u32("erase start", 0, (uint32_t)hal_cfi_erase_start(&chip, blk));
	int s = hal_cfi_suspend(&chip, blk);
	if (s == 1) {
		tap_ok(true, "erase suspends");
		if (nested)
			test_nested(blk, blk_size);
		tap_eq_u32("resume", 0, (uint32_t)hal_cfi_resume(&chip, blk));
	} else {
		tap_eq_u32("suspend after the erase finished reports no error", 0, (uint32_t)s);
		tap_skip("erase suspends", "the erase finished before the suspend command");
	}
	int r = 0;
	uint32_t t0 = hal_stm_us();
	if (s == 1) {
		while ((r = hal_cfi_poll(&chip, blk)) == 1 && hal_stm_us() - t0 < 10000000u)
			hal_pmic_wdt_poll();
	}
	tap_eq_u32("erase completes", 0, (uint32_t)r);
	tap_ok(blank(blk, blk_size), "erased block reads 0xFF after suspend and resume");
	if (!r && s == 1 && nested) {
		uint32_t addr = blk + blk_size;
		tap_ok(equal(addr, pattern, BUFFER), "resumed erase preserved the nested write");
		tap_eq_u32("unlock for cleanup", 0, (uint32_t)hal_cfi_unlock(&chip, addr));
		tap_eq_u32("erase the second block", 0, (uint32_t)hal_cfi_erase(&chip, addr));
		tap_eq_u32("restore the second block lock", 0, (uint32_t)hal_cfi_lock(&chip, addr));
	}
}

static void test_cleanup(uint32_t blk) {
	tap_eq_u32("lock", 0, (uint32_t)hal_cfi_lock(&chip, blk));
	tap_eq_u32("block is locked again", 1, (uint32_t)hal_cfi_lock_state(&chip, blk));
}

#if FW89_IMAGE_HAS_S75 || FW89_IMAGE_HAS_C81
static void test_second_chip(void) {
	struct hal_cfi_chip c2;
	tap_eq_u32("probe of the second chip", 0, (uint32_t)hal_cfi_probe(0xA2000000u, &c2));
	tap_eq_u32("second chip vendor", 0x0089, c2.vendor);
	tap_eq_u32("second chip device", 0x881C, c2.device);
	tap_eq_u32("second chip base", 0xA2000000u, c2.base);
	tap_eq_u32("second chip size", 0x02000000u, c2.size);
	tap_eq_u32("second chip has one partition", 1, c2.part[0].count);

	uint32_t start, size;
	hal_cfi_block(&c2, 0xA2008000u, &start, &size);
	tap_eq_u32("second chip parameter block", 0x8000, size);
	hal_cfi_block(&chip, 0xA1FE0000u, &start, &size);
	tap_eq_u32("first chip parameter block at the top", 0x8000, size);

	uint32_t blk = 0xA2008000u;
	tap_eq_u32("parameter block unlock", 0, (uint32_t)hal_cfi_unlock(&c2, blk));
	tap_eq_u32("parameter block program", 0, (uint32_t)hal_cfi_program(&c2, blk + 64, pattern, 64));
	tap_ok(equal(blk + 64, pattern, 64), "parameter block reads back");
	tap_eq_u32("parameter block erase", 0, (uint32_t)hal_cfi_erase(&c2, blk));
	tap_ok(blank(blk, 0x8000), "parameter block is blank");
	tap_eq_u32("parameter block lock", 0, (uint32_t)hal_cfi_lock(&c2, blk));
}
#endif

HALTEST_SUITE(cfi) {
	test_probe();
	uint32_t blk = fw89_board()->data_start;
	tap_ok(!hal_cfi_writable(blk, 2), "the data region is closed until it is opened");
	tap_eq_u32("open the data region", 0, (uint32_t)hal_cfi_data_open(blk));
	uint32_t before = *(volatile uint32_t *)(blk - 4);
	if (!blank(blk, fw89_board()->flash_block)) {
		tap_skip("cfi write tests", "the first data block is not blank");
		return;
	}
	test_locks(blk);
	test_program(blk, fw89_board()->flash_block);
	test_load_interrupted(blk, false);
	test_load_interrupted(blk, true);
	test_errors(blk);
	test_suspend(blk, fw89_board()->flash_block);
	test_cleanup(blk);
	tap_eq_u32("the block below is unchanged", before, *(volatile uint32_t *)(blk - 4));
#if FW89_IMAGE_HAS_S75 || FW89_IMAGE_HAS_C81
	test_second_chip();
#endif
}
