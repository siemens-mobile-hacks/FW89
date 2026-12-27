/* SPDX-License-Identifier: MIT */
/*
 * The apps area's pieces and the installer's writes (platform/apps_area.h, D111).
 *
 * Console lines:
 *   apps: piece <start>-<end> writable|flasher only
 *   apps: <start>-<end> shares a flash partition with a writer: left out
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <syslog.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <platform/apps_area.h>
#include <platform/flashmap.h>
#include <platform/memprot.h>

#if !defined(CONFIG_FW89_RAMBOOT) && \
        (defined(CONFIG_PMB887X_SGOLD_FULL) || defined(CONFIG_FS_SIEFFS))
#define HAVE_WRITER
#endif

#ifndef HAVE_WRITER
/* No store: a RAM boot, the bare and diagnostic configurations. */
unsigned apps_area_pieces(struct apps_piece *out, unsigned max) {
	(void)out;
	(void)max;
	return 0;
}

int apps_area_program(uint32_t addr, const void *src, size_t len) {
	(void)addr;
	(void)src;
	(void)len;
	return -ENOSYS;
}

int apps_area_erase(uint32_t addr) {
	(void)addr;
	return -ENOSYS;
}

int apps_area_blank(uint32_t addr) {
	(void)addr;
	return -ENOSYS;
}

int apps_area_times(uint32_t *erase_ms, uint32_t *buffer_us, uint32_t *buffer) {
	(void)erase_ms;
	(void)buffer_us;
	(void)buffer;
	return -ENODEV;
}

#else
#if defined(CONFIG_PMB887X_SGOLD_FULL)
#include "fw89_sgold_storage.h"
#define SGOLD
#else
#include "fw89_data.h"
#endif

static struct apps_piece g_pieces[APPS_AREA_MAX_PIECES];
static unsigned g_npieces;
static bool g_found;

static const struct hal_cfi_chip *chip_at(uint32_t addr) {
#ifdef SGOLD
	const struct hal_cfi_chip *c = fw89_sgold_chip();
	return c && addr >= c->base && addr - c->base < c->size ? c : NULL;
#else
	return flashmap_chip(addr);
#endif
}

static bool hold(bool on) {
#ifndef SGOLD
	if (on)
		fw89_data_hold(true);
#endif
	bool ok = flashmap_apps_hold(on);
#ifndef SGOLD
	if (!on || !ok)
		fw89_data_hold(false);
#endif
	return ok;
}

static bool in_spans(const struct apps_span *s, unsigned n, uint32_t addr) {
	for (unsigned i = 0; i < n; i++)
		if (addr >= s[i].start && addr - s[i].start < s[i].size)
			return true;
	return false;
}

/* 1: the partition at ADDR holds only the apps area; 0: it holds what FW89 reads while it runs
 * (on the NewSGold code, fw or the image's tail before the first span, or EELITE; on the SGOLD
 * the stock's code and tables or FW89's); -1: another writer writes it too. */
static int classify(const struct apps_span *s, unsigned n, uint32_t addr, uint32_t *pend) {
	const struct hal_cfi_chip *c = chip_at(addr);
	uint32_t pstart, psize, bstart, bsize;
	if (!c || hal_cfi_partition(c, addr, &pstart, &psize))
		return -1;
	*pend = pstart + psize;
	int kind = 1;
	for (uint32_t a = pstart; a < pstart + psize; a += bsize) {
		if (hal_cfi_block(c, a, &bstart, &bsize))
			return -1;
		if (in_spans(s, n, a))
			continue;
		if (hal_cfi_writable(a, bsize))
			return -1;
		kind = 0;
	}
	return kind;
}

static void add(uint32_t start, uint32_t end, uint32_t block, bool writable) {
	struct apps_piece *last = g_npieces ? &g_pieces[g_npieces - 1] : NULL;
	if (last && last->start + last->size == start && last->writable == writable &&
	        last->block == block) {
		last->size = end - last->start;
		return;
	}
	if (g_npieces < APPS_AREA_MAX_PIECES)
		g_pieces[g_npieces++] = (struct apps_piece){start, end - start, block, writable};
}

unsigned apps_area_pieces(struct apps_piece *out, unsigned max) {
	if (!g_found) {
		struct apps_span s[APPS_AREA_MAX_SPANS];
		unsigned n = apps_area_spans(s, APPS_AREA_MAX_SPANS);
		g_found = n > 0;
		for (unsigned i = 0; i < n; i++) {
			for (uint32_t a = s[i].start; a < s[i].start + s[i].size;) {
				uint32_t pend, end;
				int kind = classify(s, n, a, &pend);
				end = pend < s[i].start + s[i].size ? pend : s[i].start + s[i].size;
				if (kind < 0)
					syslog(LOG_WARNING,
					        "apps: %08lx-%08lx shares a flash partition with a writer: left out\n",
					        (unsigned long)a, (unsigned long)end);
				else
					add(a, end, s[i].block, kind == 1);
				if (end <= a)
					break;
				a = end;
			}
		}
		for (unsigned i = 0; i < g_npieces; i++)
			syslog(LOG_INFO, "apps: piece %08lx-%08lx %s\n", (unsigned long)g_pieces[i].start,
			        (unsigned long)(g_pieces[i].start + g_pieces[i].size),
			        g_pieces[i].writable ? "writable" : "flasher only");
	}
	unsigned k = 0;
	for (; k < g_npieces && k < max; k++)
		out[k] = g_pieces[k];
	return k;
}

static const struct apps_piece *writable_piece(uint32_t addr, uint32_t len) {
	struct apps_piece tmp[1];
	apps_area_pieces(tmp, 0);
	for (unsigned i = 0; i < g_npieces; i++) {
		const struct apps_piece *p = &g_pieces[i];
		if (p->writable && addr >= p->start && len <= p->size && addr - p->start <= p->size - len)
			return p;
	}
	return NULL;
}

static int to_errno(int err) {
	switch (err) {
		case 0:
			return 0;
		case HAL_CFI_ERR_PARAM:
			return -EINVAL;
		case HAL_CFI_ERR_LOCKED:
		case HAL_CFI_ERR_REFUSED:
			return -EACCES;
		case HAL_CFI_ERR_TIMEOUT:
			return -ETIMEDOUT;
		case HAL_CFI_ERR_BUSY:
			return -EBUSY;
		default:
			return -EIO;
	}
}

/* The packages in the block's partition can't run or be read until the chip is ready again. */
static void wait_settled(void) {
	for (unsigned ms = 0; ms < 5000 && hal_cfi_settle(); ms += 10)
		hal_msleep(10);
}

/* One block's program (SRC) or erase, with the driver's window open for that block only. */
static int one_block(const struct hal_cfi_chip *c, uint32_t block, uint32_t size, uint32_t addr,
        const void *src, size_t len) {
	if (!hold(true))
		return -EACCES;
	int err = memprot_flash_open(block, size);
	if (err) {
		hold(false);
		return err;
	}
#if HAL_CFI_DYB
	bool reprotect = false;
#endif
	err = hal_cfi_apps_open(block, size);
	if (!err)
		err = hal_cfi_unlock(c, block);
#if HAL_CFI_DYB
	if (err == HAL_CFI_ERR_LOCKED && c->cmdset == HAL_CFI_CMDSET_AMD) {
		err = hal_cfi_apps_dyb(c, block, false);
		reprotect = !err;
	}
#endif
	if (!err)
		err = src ? hal_cfi_program(c, addr, src, len) : hal_cfi_erase(c, block);
	if (err == HAL_CFI_ERR_TIMEOUT)
		wait_settled();
	int lock = hal_cfi_lock(c, block);
#if HAL_CFI_DYB
	/* The data is written either way: an unprotected sector is only reported. */
	if (reprotect && hal_cfi_apps_dyb(c, block, true))
		syslog(LOG_WARNING, "apps: %08lx left unprotected\n", (unsigned long)block);
#endif
	hal_cfi_apps_open(0, 0);
	memprot_flash_close(block, size);
	hold(false);
	if (err || lock)
		syslog(LOG_ERR, "apps: %s at %08lx: %s\n", src ? "program" : "erase", (unsigned long)addr,
		        hal_cfi_strerror(err ? err : lock));
	return to_errno(err ? err : lock);
}

int apps_area_program(uint32_t addr, const void *src, size_t len) {
	if ((addr | len) & 1)
		return -EINVAL;
	if (!writable_piece(addr, (uint32_t)len))
		return -EROFS;
	const uint8_t *s = src;
	while (len) {
		const struct hal_cfi_chip *c = chip_at(addr);
		uint32_t start, size;
		if (!c || hal_cfi_block(c, addr, &start, &size))
			return -EINVAL;
		size_t n = start + size - addr;
		if (n > len)
			n = len;
		int ret = one_block(c, start, size, addr, s, n);
		if (ret)
			return ret;
		addr += n;
		s += n;
		len -= n;
	}
	return 0;
}

/* WHAT for each erase block of the store's block at ADDR, which can be larger than the chip's, until
 * one returns something else than GOOD. */
static int each_block(uint32_t addr, int good,
        int (*what)(const struct hal_cfi_chip *c, uint32_t start, uint32_t size)) {
	const struct apps_piece *p = writable_piece(addr, 1);
	uint32_t start, size;
	int ret = good;
	if (!p)
		return -EROFS;
	if ((addr - p->start) % p->block)
		return -EINVAL;
	for (uint32_t a = addr; ret == good && a < addr + p->block; a += size) {
		const struct hal_cfi_chip *c = chip_at(a);
		if (!c || hal_cfi_block(c, a, &start, &size) || start != a || a + size > addr + p->block)
			return -EINVAL;
		ret = what(c, a, size);
	}
	return ret;
}

static int erase_one(const struct hal_cfi_chip *c, uint32_t start, uint32_t size) {
	return one_block(c, start, size, start, NULL, 0);
}

int apps_area_erase(uint32_t addr) {
	return each_block(addr, 0, erase_one);
}

static int blank_one(const struct hal_cfi_chip *c, uint32_t start, uint32_t size) {
	if (c->cmdset != HAL_CFI_CMDSET_INTEL_PERF)
		return -ENOTSUP;
	if (!hold(true))
		return -EACCES;
	int err = memprot_flash_open(start, size);
	if (err) {
		hold(false);
		return err;
	}
	int r = hal_cfi_apps_open(start, size);
	if (!r)
		r = hal_cfi_blank_check(c, start);
	hal_cfi_apps_open(0, 0);
	memprot_flash_close(start, size);
	hold(false);
	return r < 0 ? to_errno(r) : r;
}

int apps_area_blank(uint32_t addr) {
	return each_block(addr, 1, blank_one);
}

int apps_area_times(uint32_t *erase_ms, uint32_t *buffer_us, uint32_t *buffer) {
	struct apps_piece p[1];
	const struct hal_cfi_chip *c = apps_area_pieces(p, 1) ? chip_at(p[0].start) : NULL;
	if (!c)
		return -ENODEV;
	*erase_ms = c->erase_ms;
	*buffer_us = c->buffer_us;
	*buffer = c->buffer_size;
	return 0;
}
#endif
