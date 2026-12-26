/* SPDX-License-Identifier: MIT */
/*
 * The EXIT region's flash for siesexit (platform/exitlog.h): reads in place, programs through the
 * NOR driver's SRAM routines (hal_cfi_crash_*, which refuse any address outside EXIT), erases
 * through the ordinary driver with IRQs on (never at a panic).
 * Flash images only: tools/ramboot/check_flash_writes.py refuses exitflash_* in a RAM boot.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <platform/exitlog.h>
#include <platform/flashmap.h>

/* Outside a panic: how often an access tries again while the NOR driver works, 1 ms apart. */
#define BUSY_TRIES 5000u

static const char *const g_steps[] = {
        [0] = "",
        [HAL_CFI_CRASH_CHECK] = "check",
        [HAL_CFI_CRASH_WAIT] = "wait",
        [HAL_CFI_CRASH_UNLOCK] = "unlock",
        [HAL_CFI_CRASH_PROGRAM] = "program",
        [HAL_CFI_CRASH_LOCK] = "lock",
        [HAL_CFI_CRASH_VERIFY] = "verify",
};

static int note(struct exitflash *x, const struct hal_cfi_crash *h, int err) {
	x->wait_us += h->wait_us;
	x->write_us += h->op_us;
	x->toggles += h->toggles;
	if (err < 0) {
		x->err = err;
		x->step = h->step < sizeof(g_steps) / sizeof(g_steps[0]) ? g_steps[h->step] : "?";
		x->sr = h->sr;
		x->addr = h->addr;
	}
	return err;
}

static int x_read(siesexit_flash *f, uint32_t off, void *buf, uint32_t len) {
	struct exitflash *x = f->ctx;
	const void *src = (const void *)(uintptr_t)(x->start + off);

	if (x->panic) {
		memcpy(buf, src, len);
		return 0;
	}
	/* A /data operation in EXIT's partition keeps it out of read-array mode meanwhile. */
	for (uint32_t i = 0; i < BUSY_TRIES; i++) {
		hal_irqstate_t irq = hal_irq_save();
		if (!hal_cfi_busy()) {
			memcpy(buf, src, len);
			hal_irq_restore(irq);
			return 0;
		}
		hal_irq_restore(irq);
		hal_msleep(1);
	}
	return -1;
}

/* Words: the bytes around the range as they are, so that the read-back compares. */
static int x_program(siesexit_flash *f, uint32_t off, const void *buf, uint32_t len) {
	struct exitflash *x = f->ctx;
	uint8_t w[20];
	uint32_t a = off & ~1u, e = (off + len + 1u) & ~1u;
	struct hal_cfi_crash h;
	int err;

	if (x->panic && hal_stm_us() - x->opened_us > EXITFLASH_LIMIT_US) {
		x->step = "time";
		return x->err = HAL_CFI_ERR_TIMEOUT, -1;
	}
	if (len > 16 || x_read(f, a, w, e - a) < 0)
		return -1;
	memcpy(w + (off - a), buf, len);
	for (uint32_t i = 0;; i++) {
		err = hal_cfi_crash_program(x->chip, x->start + a, w, e - a, true, EXITFLASH_BUSY_US,
		        x->panic, &h);
		if (err != HAL_CFI_ERR_BUSY || x->panic || i >= BUSY_TRIES)
			break;
		note(x, &h, 0);
		hal_msleep(1);
	}
	x->programs++;
	return note(x, &h, err) < 0 ? -1 : 0;
}

static int x_erase(siesexit_flash *f) {
	struct exitflash *x = f->ctx;
	uint32_t t0 = hal_stm_us();

	if (x->panic || !x->hold) {
		x->step = "erase";
		return x->err = HAL_CFI_ERR_REFUSED, -1;
	}
	x->hold(true);
	int err = hal_cfi_exit_erase(x->chip);
	x->hold(false);
	x->write_us += hal_stm_us() - t0;
	if (err < 0) {
		x->err = err;
		x->step = "erase";
		x->addr = x->start;
	}
	return err < 0 ? -1 : 0;
}

int exitflash_open(struct exitflash *x, bool panic) {
#ifdef EXITFLASH_SGOLD
	/* The crash log sector the SGOLD storage armed (hal_cfi_exit_region()). */
	uint32_t start, size;
	const struct hal_cfi_chip *c = hal_cfi_exit_chip(&start, &size);
	const bool ahalf = false;
#else
	const struct fw89_board *b = fw89_board();
	const uint32_t start = b->exit_start, size = b->exit_size;
	const struct hal_cfi_chip *c = size ? flashmap_chip(start) : NULL;
	const bool ahalf = b->exit_ahalf;
#endif

	memset(x, 0, sizeof(*x));
	x->step = "";
	if (!hal_cfi_exit_known(c)) {
		x->step = "check";
		return x->err = HAL_CFI_ERR_NOCHIP;
	}
	x->chip = c;
	x->start = start;
	x->panic = panic;
	x->opened_us = hal_stm_us();
	x->f.ctx = x;
	x->f.size = size;
	x->f.layout = ahalf ? SIESEXIT_AHALF : SIESEXIT_CONTIGUOUS;
	x->f.read = x_read;
	x->f.program = x_program;
	x->f.erase = x_erase;
	if (panic) {
		struct hal_cfi_crash h;
		return note(x, &h, hal_cfi_crash_ready(c, EXITFLASH_BUSY_US, true, &h));
	}
	return 0;
}
