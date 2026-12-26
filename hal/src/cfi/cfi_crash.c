/* SPDX-License-Identifier: MIT */
/*
 * The crash writer's flash side (hal/cfi.h hal_cfi_crash_*, doc/decisions.md D101): programs and
 * erases in the board's EXIT region (fw89_board()->exit_start, exit_size; doc/hw/exit-crashlog.md)
 * and nowhere else; on SGOLD (CFI_S66) in the crash log sector the storage armed at run time
 * (hal_cfi_exit_region(), doc/hw/sgold-flash.md). Flash images only:
 * tools/ramboot/check_flash_writes.py refuses these in a RAM-boot image, and the build leaves this
 * file out of RAM boots.
 *
 * EXIT shares its read-while-write partition with EEFULL and the end of /data, not with code
 * (doc/hw/nor-flash.md fact 7). Each call still runs entirely from SRAM, with no switch tables or
 * library calls, IRQ and FIQ masked, the MMU and the D-cache off (everything is mapped one to one)
 * and the PMIC watchdog served by hal_pmic_wdt_poll_sram(): at a panic nothing else is certain.
 * Every store goes through hal_cfi_put(), which accepts EXIT only while cfi_exit_open() is set,
 * and only after this file's own check of the address. On the S75's Spansion dies the sector's
 * volatile DYB takes the place of the block lock.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/wdt.h>
#include <pmb887x.h>

#include "cfi-internal.h"

#define CMD_LOCK_CONFIRM 0x01
#define CMD_ERASE        0x20
#define CMD_WORD_EXT     0x40
#define CMD_WORD_PERF    0x41
#define CMD_CLEAR_STATUS 0x50
#define CMD_LOCK_SETUP   0x60
#define CMD_READ_STATUS  0x70
#define CMD_CONFIRM      0xD0
#define CMD_BUFFER_EXT   0xE8
#define CMD_BUFFER_PERF  0xE9
#define CMD_READ_ARRAY   0xFF
#define CMD_RESET_AMD    0xF0

#if FW89_IMAGE_HAS_S75 && !defined(CFI_S66)
#define CRASH_AMD 1
#else
#define CRASH_AMD 0
#endif

#define PSR_IF          0xC0u
#define SCTLR_MMU_DCACHE 0x5u

#define SETUP_POLLS        100000u
/* More than an Intel buffer load takes, count and confirm included. */
#define RECOVER_CYCLES     520u
#define RECOVER_US         1000u
#define MIN_PROGRAM_US     10000u

struct session {
	const struct hal_cfi_chip *chip;
	struct hal_cfi_crash *out;
	uint32_t cpsr, sctlr, t0;
	uint32_t start, size; /* EXIT */
	bool panic;
};

#ifdef CFI_S66
static const struct hal_cfi_chip *g_region_chip;
static uint32_t g_region_start, g_region_size;

void hal_cfi_exit_region(const struct hal_cfi_chip *chip, uint32_t start, uint32_t size) {
	bool ok = chip && size && (chip->cmdset == HAL_CFI_CMDSET_INTEL_EXT ||
	                           chip->cmdset == HAL_CFI_CMDSET_INTEL_PERF) &&
	          start >= chip->base && size <= chip->size && start - chip->base <= chip->size - size;
	g_region_chip = ok ? chip : NULL;
	g_region_start = ok ? start : 0;
	g_region_size = ok ? size : 0;
}

const struct hal_cfi_chip *hal_cfi_exit_chip(uint32_t *start, uint32_t *size) {
	*start = g_region_start;
	*size = g_region_size;
	return g_region_chip;
}
#endif

static inline __attribute__((always_inline)) void region(uint32_t *start, uint32_t *size) {
#ifdef CFI_S66
	*start = g_region_start;
	*size = g_region_size;
#else
	*start = fw89_board()->exit_start;
	*size = fw89_board()->exit_size;
#endif
}

static inline __attribute__((always_inline)) uint32_t now_us(void) {
	return STM_TIM0;
}

static inline __attribute__((always_inline)) bool in_log(
        const struct session *s, uint32_t addr, uint32_t len) {
	return len && s->size && addr >= s->start && len <= s->size &&
	       addr - s->start <= s->size - len;
}

/*
 * IRQ and FIQ masked, D-cache cleaned and invalidated, MMU and D-cache off, in one asm block: a
 * store between the clean and the switch would stay dirty in the cache and be lost.
 */
static HAL_RAMFUNC void enter(struct session *s) {
	uint32_t cpsr = 0, sctlr = 0;

#ifdef __arm__
	uint32_t tmp;

	__asm__ volatile("mrs %0, cpsr\n"
	                 "orr %2, %0, #0xC0\n"
	                 "msr cpsr_c, %2\n"
	                 "1: mrc p15, 0, APSR_nzcv, c7, c14, 3\n"
	                 "bne 1b\n"
	                 "mov %2, #0\n"
	                 "mcr p15, 0, %2, c7, c10, 4\n"
	                 "mrc p15, 0, %1, c1, c0, 0\n"
	                 "bic %2, %1, %3\n"
	                 "mcr p15, 0, %2, c1, c0, 0\n"
	                 "nop\n"
	                 "nop\n"
	                 : "=&r"(cpsr), "=&r"(sctlr), "=&r"(tmp)
	                 : "I"(SCTLR_MMU_DCACHE)
	                 : "cc", "memory");
#endif
	s->cpsr = cpsr;
	s->sctlr = sctlr;
	cfi_exit_open(s->start, s->size);
}

/* Back as before: the D-cache was off meanwhile, so it starts empty. */
static HAL_RAMFUNC int leave(struct session *s, int err) {
	cfi_exit_open(0, 0);
#ifdef __arm__
	uint32_t zero = 0;

	__asm__ volatile("mcr p15, 0, %0, c7, c6, 0\n"
	                 "mcr p15, 0, %1, c1, c0, 0\n"
	                 "nop\n"
	                 "nop\n"
	                 :
	                 : "r"(zero), "r"(s->sctlr)
	                 : "memory");
#endif
	s->out->op_us = now_us() - s->t0;
#ifdef __arm__
	__asm__ volatile("msr cpsr_c, %0" : : "r"(s->cpsr) : "memory");
#endif
	return err;
}

static HAL_RAMFUNC void serve(struct session *s) {
	if (hal_pmic_wdt_poll_sram())
		s->out->toggles++;
}

/* Waits in status mode until SR.7; 0 on timeout. */
static HAL_RAMFUNC uint16_t wait_ready(struct session *s, uint32_t addr, uint32_t timeout_us) {
	uint32_t t0 = now_us();

	for (;;) {
		uint16_t sr = cfi_get(addr);
		s->out->sr = sr;
		if (sr & HAL_CFI_SR_READY)
			return sr;
		if (now_us() - t0 > timeout_us)
			return 0;
		serve(s);
	}
}

static HAL_RAMFUNC int fail(struct session *s, uint8_t step, uint32_t addr, int err) {
	s->out->step = step;
	s->out->addr = addr;
	return err;
}

/* Ends a command: its status decoded, errors cleared, the partition back to read array. */
static HAL_RAMFUNC int finish(struct session *s, uint8_t step, uint32_t addr, uint16_t sr) {
	int err = sr & HAL_CFI_SR_READY ? hal_cfi_decode_status(sr) : HAL_CFI_ERR_TIMEOUT;

	if (!(sr & HAL_CFI_SR_READY))
		return fail(s, step, addr, err);
	if (err)
		hal_cfi_put(addr, CMD_CLEAR_STATUS);
	hal_cfi_put(addr, CMD_READ_ARRAY);
	return err ? fail(s, step, addr, err) : 0;
}

static inline __attribute__((always_inline)) bool amd(const struct hal_cfi_chip *c) {
	return CRASH_AMD && c->cmdset == HAL_CFI_CMDSET_AMD;
}

HAL_RAMFUNC bool hal_cfi_exit_known(const struct hal_cfi_chip *c) {
	if (!c)
		return false;
	if (c->cmdset == HAL_CFI_CMDSET_INTEL_EXT || c->cmdset == HAL_CFI_CMDSET_INTEL_PERF)
		return true;
	return amd(c) && fw89_board_is(FW89_PHONE_S75) && c->vendor == 1 && c->device == 0x227E &&
	       c->device2 == 0x2230;
}

/*
 * The checks before anything reaches the bus: a known chip that holds EXIT, the range inside
 * one EXIT block. A panic out of a command sequence of the driver goes on: recover() ends it.
 */
static HAL_RAMFUNC int check(struct session *s, uint32_t addr, uint32_t len, uint32_t *block,
        uint32_t *block_size) {
	const struct hal_cfi_chip *c = s->chip;

	if (!hal_cfi_exit_known(c))
		return fail(s, HAL_CFI_CRASH_CHECK, addr, HAL_CFI_ERR_NOCHIP);
	if (!s->size || s->start < c->base || s->size > c->size || s->start - c->base > c->size - s->size)
		return fail(s, HAL_CFI_CRASH_CHECK, addr, HAL_CFI_ERR_NOCHIP);
	if (!in_log(s, addr, len) || (addr & 1) || (len & 1))
		return fail(s, HAL_CFI_CRASH_CHECK, addr, HAL_CFI_ERR_REFUSED);
	if (hal_cfi_block(c, addr, block, block_size) || !in_log(s, *block, *block_size) ||
	        addr + len - *block > *block_size)
		return fail(s, HAL_CFI_CRASH_CHECK, addr, HAL_CFI_ERR_REFUSED);
	if (cfi_in_sequence() && !s->panic)
		return fail(s, HAL_CFI_CRASH_CHECK, addr, HAL_CFI_ERR_SEQUENCE);
	return 0;
}

#if CRASH_AMD
/* wait_idle() of an AMD die. Array data doesn't toggle, and a failed operation is reset by the look.
 * No bank gets a reset before the last one is ready. */
static HAL_RAMFUNC int amd_wait_idle(struct session *s, uint32_t busy_us, uint32_t t0) {
	const struct hal_cfi_chip *c = s->chip;
	/* A sector erase alone takes a second. */
	uint32_t most = 2000u * c->erase_ms;

	if (most < busy_us)
		most = busy_us;
	for (unsigned reset = 0; reset < 2; reset++) {
		for (uint32_t i = 0; i < c->part[0].count; i++) {
			uint32_t bank = c->base + c->part[0].offset + i * c->part[0].size;
			if (reset) {
				hal_cfi_put(bank, CMD_RESET_AMD);
				continue;
			}
			while (cfi_amd_poll(bank, bank, true) == 1) {
				if (now_us() - t0 > most) {
					s->out->wait_us = now_us() - t0;
					return fail(s, HAL_CFI_CRASH_WAIT, bank, HAL_CFI_ERR_BUSY);
				}
				serve(s);
			}
		}
	}
	s->out->wait_us = now_us() - t0;
	return 0;
}

static HAL_RAMFUNC int amd_program_words(
        struct session *s, uint32_t sector, uint32_t addr, const uint8_t *src, uint32_t len) {
	uint32_t most = 2 * s->chip->word_max_us;

	if (most < MIN_PROGRAM_US)
		most = MIN_PROGRAM_US;
	for (uint32_t off = 0; off < len; off += 2) {
		uint16_t v = (uint16_t)(src[off] | src[off + 1] << 8);
		if (cfi_get(addr + off) == v)
			continue;
		cfi_amd_program_word_start(sector, addr + off, v);
		uint32_t t0 = now_us();
		int r;
		while ((r = cfi_amd_poll(sector, addr + off, false)) == 1) {
			if (now_us() - t0 > most) {
				hal_cfi_put(sector, CMD_RESET_AMD);
				r = HAL_CFI_ERR_TIMEOUT;
				break;
			}
			serve(s);
		}
		if (r)
			return fail(s, HAL_CFI_CRASH_PROGRAM, addr + off, r);
	}
	return 0;
}

/* The sector's DYB as it was before, whatever the program did. */
static HAL_RAMFUNC int amd_program(
        struct session *s, uint32_t sector, uint32_t addr, const uint8_t *src, uint32_t len) {
	bool protected = cfi_amd_protected(sector);
	int err = protected ? cfi_exit_dyb(s->chip, sector, false) : 0;

	if (err)
		fail(s, HAL_CFI_CRASH_UNLOCK, sector, err);
	else
		err = amd_program_words(s, sector, addr, src, len);
	int lerr = protected ? cfi_exit_dyb(s->chip, sector, true) : 0;
	return !err && lerr ? fail(s, HAL_CFI_CRASH_LOCK, sector, lerr) : err;
}
#endif

/*
 * Waits until no partition of the chip is busy, then puts each into read-array mode. Outside a
 * panic an operation of the NOR driver still running (its thread polls the status) is refused
 * instead: the caller tries again later.
 */
static HAL_RAMFUNC int wait_idle(struct session *s, uint32_t busy_us) {
	const struct hal_cfi_chip *c = s->chip;
	uint32_t t0 = now_us();

	if (!s->panic && hal_cfi_busy())
		return fail(s, HAL_CFI_CRASH_WAIT, c->base, HAL_CFI_ERR_BUSY);
#if CRASH_AMD
	if (amd(c))
		return amd_wait_idle(s, busy_us, t0);
#endif

	for (unsigned r = 0; r < c->nparts && r < HAL_CFI_MAX_REGIONS; r++) {
		for (uint32_t i = 0; i < c->part[r].count; i++) {
			uint32_t p = c->base + c->part[r].offset + i * c->part[r].size;
			hal_cfi_put(p, CMD_READ_STATUS);
			uint32_t spent = now_us() - t0;
			uint16_t sr = wait_ready(s, p, busy_us > spent ? busy_us - spent : 0);
			/* A suspended erase would keep the chip from any other: it goes on, to its end. */
			uint32_t block = cfi_suspended();
			if ((sr & HAL_CFI_SR_READY) && (sr & HAL_CFI_SR_ERASE_SUSPEND) && block >= p &&
			        block - p < c->part[r].size) {
				hal_cfi_put(block, CMD_CONFIRM);
				hal_cfi_put(p, CMD_READ_STATUS);
				spent = now_us() - t0;
				sr = wait_ready(s, p, busy_us > spent ? busy_us - spent : 0);
			}
			if (!(sr & HAL_CFI_SR_READY)) {
				s->out->wait_us = now_us() - t0;
				return fail(s, HAL_CFI_CRASH_WAIT, p, HAL_CFI_ERR_BUSY);
			}
			hal_cfi_put(p, CMD_READ_ARRAY);
		}
	}
	s->out->wait_us = now_us() - t0;
	return 0;
}

static HAL_RAMFUNC int lock_command(struct session *s, uint32_t block, uint16_t confirm) {
	hal_cfi_put(block, CMD_CLEAR_STATUS);
	hal_cfi_put(block, CMD_LOCK_SETUP);
	hal_cfi_put(block, confirm);
	hal_cfi_put(block, CMD_READ_STATUS);
	return finish(s, confirm == CMD_CONFIRM ? HAL_CFI_CRASH_UNLOCK : HAL_CFI_CRASH_LOCK, block,
	        wait_ready(s, block, MIN_PROGRAM_US));
}

static HAL_RAMFUNC uint32_t program_timeout(const struct hal_cfi_chip *c, bool words) {
	uint32_t t = 2 * (words ? c->word_max_us : c->buffer_max_us);

	return t > MIN_PROGRAM_US ? t : MIN_PROGRAM_US;
}

static HAL_RAMFUNC uint16_t word_at(const uint8_t *src, uint32_t len, uint32_t off) {
	return off < len ? (uint16_t)(src[off] | (off + 1 < len ? src[off + 1] << 8 : 0xFF00)) : 0xFFFF;
}

static HAL_RAMFUNC int program_words(
        struct session *s, uint32_t addr, const uint8_t *src, uint32_t len) {
	uint16_t cmd = s->chip->cmdset == HAL_CFI_CMDSET_INTEL_PERF ? CMD_WORD_PERF : CMD_WORD_EXT;

	for (uint32_t off = 0; off < len; off += 2) {
		uint16_t v = word_at(src, len, off), cur = cfi_get(addr + off);
		if (cur == v)
			continue;
		hal_cfi_put(addr + off, CMD_CLEAR_STATUS);
		hal_cfi_put(addr + off, cmd);
		hal_cfi_put(addr + off, v);
		int err = finish(s, HAL_CFI_CRASH_PROGRAM, addr + off,
		        wait_ready(s, addr + off, program_timeout(s->chip, true)));
		if (err)
			return err;
	}
	return 0;
}

/* One whole write buffer at addr, src's bytes from off on, 0xFF past len. */
static HAL_RAMFUNC int program_buffer(
        struct session *s, uint32_t addr, const uint8_t *src, uint32_t len, uint32_t off) {
	uint32_t words = s->chip->buffer_size / 2u;
	uint16_t cmd = s->chip->cmdset == HAL_CFI_CMDSET_INTEL_PERF ? CMD_BUFFER_PERF : CMD_BUFFER_EXT;
	uint16_t sr = 0;

	hal_cfi_put(addr, CMD_CLEAR_STATUS);
	hal_cfi_put(addr, cmd);
	for (uint32_t n = 0; n < SETUP_POLLS && !(sr & HAL_CFI_SR_READY); n++)
		sr = cfi_get(addr);
	s->out->sr = sr;
	if (!(sr & HAL_CFI_SR_READY)) {
		hal_cfi_put(addr, CMD_READ_ARRAY);
		return fail(s, HAL_CFI_CRASH_PROGRAM, addr, HAL_CFI_ERR_TIMEOUT);
	}
	hal_cfi_put(addr, (uint16_t)(words - 1));
	for (uint32_t i = 0; i < words; i++)
		hal_cfi_put(addr + i * 2, word_at(src, len, off + i * 2));
	hal_cfi_put(addr, CMD_CONFIRM);
	return finish(s, HAL_CFI_CRASH_PROGRAM, addr,
	        wait_ready(s, addr, program_timeout(s->chip, false)));
}

/* What may be programmed: buffers only over blank flash, words only clearing bits. */
static HAL_RAMFUNC int programmable(struct session *s, uint32_t addr, const uint8_t *src,
        uint32_t len, uint32_t span, bool words) {
	for (uint32_t off = 0; off < span; off += 2) {
		uint16_t cur = cfi_get(addr + off), v = word_at(src, len, off);
		if (words ? (cur & v) != v : cur != 0xFFFF)
			return fail(s, HAL_CFI_CRASH_CHECK, addr + off, HAL_CFI_ERR_DIRTY);
	}
	return 0;
}

static HAL_RAMFUNC int verify(struct session *s, uint32_t addr, const uint8_t *src, uint32_t len) {
	for (uint32_t off = 0; off < len; off += 2) {
		if (cfi_get(addr + off) != word_at(src, len, off))
			return fail(s, HAL_CFI_CRASH_VERIFY, addr + off, HAL_CFI_ERR_VERIFY);
	}
	return 0;
}

/*
 * After a fault inside a command sequence (an unmapped source, a store the MMU refused) the chip
 * still waits for the rest of it, whose place isn't known to one cycle: the last store may or may
 * not have reached it. What is sent ends every sequence from every place and changes no cell:
 * program data of FFFF, a write-buffer load broken off by a cycle outside its page, then the
 * resets; on Intel FFFF is also no confirm. Never a confirm, so a buffer half loaded is dropped.
 */
static HAL_RAMFUNC void recover(struct session *s) {
	bool is_amd;
	uint32_t sector, t0;
	uint16_t value;

	if (!cfi_in_sequence())
		return;
	uint32_t at = cfi_recover_begin(&is_amd) & ~1u;
	unsigned dyb = cfi_recover_dyb(&sector, &value);
	s->out->recovered = true;
	if (dyb >= 3) {
		if (dyb == 4 || dyb == 5)
			hal_cfi_put(sector, value);
		for (unsigned i = 0; i < 2; i++) {
			hal_cfi_put(sector, 0x90);
			hal_cfi_put(sector, 0);
		}
	}
	if (is_amd) {
		const uint32_t page = (at & ~0x7Fu) ^ 0x1000u, base = at & ~0x7FFFu;
		if (dyb < 3)
			hal_cfi_put(at, 0xFFFF);
		for (t0 = now_us(); now_us() - t0 < RECOVER_US;)
			;
		hal_cfi_put(page, CMD_RESET_AMD);
		hal_cfi_put(base + 0xAAA, 0xAA);
		hal_cfi_put(base + 0x554, 0x55);
		hal_cfi_put(base + 0xAAA, CMD_RESET_AMD);
	} else {
		if (hal_cfi_writable(at, 2))
			for (unsigned i = 0; i < RECOVER_CYCLES; i++)
				hal_cfi_put(at, 0xFFFF);
		for (t0 = now_us(); now_us() - t0 < RECOVER_US;)
			;
		hal_cfi_put(at, CMD_CLEAR_STATUS);
		hal_cfi_put(at, CMD_READ_ARRAY);
	}
	cfi_recover_end();
}

static HAL_RAMFUNC void session_init(struct session *s, const struct hal_cfi_chip *chip,
        struct hal_cfi_crash *out, bool panic) {
	s->chip = chip;
	s->out = out;
	s->t0 = now_us();
	region(&s->start, &s->size);
	s->panic = panic;
	for (uint32_t i = 0; i < sizeof(*out); i++)
		((volatile uint8_t *)out)[i] = 0;
}

HAL_RAMFUNC int hal_cfi_crash_ready(
        const struct hal_cfi_chip *chip, uint32_t busy_us, bool panic, struct hal_cfi_crash *out) {
	struct session s;
	uint32_t block, block_size;

	session_init(&s, chip, out, panic);
	int err = check(&s, s.start, 2, &block, &block_size);
	if (err) {
		out->op_us = now_us() - s.t0;
		return err;
	}
	enter(&s);
	recover(&s);
	return leave(&s, wait_idle(&s, busy_us));
}

HAL_RAMFUNC int hal_cfi_crash_program(const struct hal_cfi_chip *chip, uint32_t addr, const void *src,
        uint32_t len, bool words, uint32_t busy_us, bool panic, struct hal_cfi_crash *out) {
	struct session s;
	const uint8_t *p = src;
	uint32_t block, block_size, span = len;

	session_init(&s, chip, out, panic);
	int err = check(&s, addr, len, &block, &block_size);
	if (!err && !words && amd(chip))
		err = fail(&s, HAL_CFI_CRASH_CHECK, addr, HAL_CFI_ERR_PARAM);
	if (!err && !words) {
		uint32_t buf = chip->buffer_size;
		span = (len + buf - 1) & ~(buf - 1);
		if (!buf || (buf & (buf - 1)) || (addr & (buf - 1)) || !in_log(&s, addr, span) ||
		        addr + span - block > block_size)
			err = fail(&s, HAL_CFI_CRASH_CHECK, addr, HAL_CFI_ERR_PARAM);
	}
	if (err) {
		out->op_us = now_us() - s.t0;
		return err;
	}

	enter(&s);
	recover(&s);
	err = wait_idle(&s, busy_us);
	if (!err)
		err = programmable(&s, addr, p, len, span, words);
#if CRASH_AMD
	if (!err && amd(chip)) {
		err = amd_program(&s, block, addr, p, len);
		if (!err)
			err = verify(&s, addr, p, len);
		return leave(&s, err);
	}
#endif
	if (!err)
		err = lock_command(&s, block, CMD_CONFIRM);
	if (!err) {
		if (words) {
			err = program_words(&s, addr, p, len);
		} else {
			for (uint32_t off = 0; !err && off < span; off += chip->buffer_size)
				err = program_buffer(&s, addr + off, p, len, off);
		}
		int lerr = lock_command(&s, block, CMD_LOCK_CONFIRM);
		if (!err)
			err = lerr;
	}
	if (!err)
		err = verify(&s, addr, p, len);
	return leave(&s, err);
}

/* Not an SRAM routine: the ordinary driver's erase, which sleeps with IRQs on (hal/cfi.h). */
int hal_cfi_exit_erase(const struct hal_cfi_chip *chip) {
	uint32_t start, len, block, size;
	int err = 0;

	region(&start, &len);
	if (!len || !hal_cfi_exit_known(chip))
		return HAL_CFI_ERR_REFUSED;
	cfi_exit_open(start, len);
	for (uint32_t a = start; !err && a - start < len; a = block + size) {
		if (hal_cfi_block(chip, a, &block, &size) || block < start || block + size - start > len) {
			err = HAL_CFI_ERR_REFUSED;
			break;
		}
		err = hal_cfi_unlock(chip, block);
#if CRASH_AMD
		bool reprotect = err == HAL_CFI_ERR_LOCKED && amd(chip);
		if (reprotect)
			err = cfi_exit_dyb(chip, block, false);
#endif
		if (!err)
			err = hal_cfi_erase(chip, block);
		int lerr = hal_cfi_lock(chip, block);
#if CRASH_AMD
		if (reprotect)
			lerr = cfi_exit_dyb(chip, block, true);
#endif
		if (!err)
			err = lerr;
	}
	cfi_exit_open(0, 0);
	return err;
}
