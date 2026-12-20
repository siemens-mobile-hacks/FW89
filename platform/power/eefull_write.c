/* SPDX-License-Identifier: MIT */
/* FW89's EEFULL write over sieeeprom (eefull_write.h, D130 amended). */
#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include "eefull_write.h"
#include "sieeeprom.h"

struct ctx {
	const uint8_t *region;
	const struct eefull_ops *ops;
	int op_err;
};

static int rd(void *c, uint32_t off, void *buf, uint32_t len) {
	memcpy(buf, ((struct ctx *)c)->region + off, len);
	return 0;
}

/* The library programs an ELKA state word as 2 bytes; everything else with a buffered program. */
static int prog(void *c, uint32_t off, const void *src, uint32_t len) {
	struct ctx *x = c;
	const uint8_t *s = src;
	int err = len == 2 ? x->ops->word(x->ops->ctx, off, (uint16_t)(s[0] | s[1] << 8))
	                   : x->ops->program(x->ops->ctx, off, s, len);
	if (err) {
		x->op_err = err;
		return -1;
	}
	return 0;
}

static int errno_of(int err) {
	switch (err) {
		case SIEEEPROM_ERR_NOTFOUND:
			return -ENOENT;
		case SIEEEPROM_ERR_RECLAIM:
		case SIEEEPROM_ERR_NOSPC:
			return -ENOSPC;
		case SIEEEPROM_ERR_IO:
		case SIEEEPROM_ERR_VERIFY:
			return -EIO;
	}
	return -EINVAL;
}

int eefull_write(const uint8_t *region, uint32_t size, uint32_t id, uint32_t offset,
        const uint8_t *src, uint32_t len, const struct eefull_ops *ops, int *op_err) {
	struct ctx x = {region, ops, 0};
	sieeeprom_flash fl = {&x, size, region, rd, prog, NULL};
	sieeeprom ee;
	sieeeprom_plan p;
	sieeeprom_rec r;
	uint8_t want[0x200], got[0x200];
	int ret;

	*op_err = 0;
	if ((ret = sieeeprom_open(&ee, &fl, SIEEEPROM_EEFULL)) < 0)
		return errno_of(ret);
	ee.work = NULL;
	if (ee.layout != SIEEEPROM_NSG && ee.layout != SIEEEPROM_SG)
		return -EINVAL;
	bool sg = ee.layout == SIEEEPROM_SG;
	if ((ret = sieeeprom_plan_update(&ee, id, offset, src, len, &p)) != 0)
		return ret == 1 ? 1 : errno_of(ret);
	if ((!sg && p.head_units != 0) || p.old_entry == SIEEEPROM_NO_ENTRY || p.size > sizeof(want) ||
	        p.data_len > sizeof(want))
		return -EINVAL;
	if ((ret = sieeeprom_find(&ee, id, &r)) < 0 ||
	        (ret = sieeeprom_read(&ee, &r, 0, want, r.data_len)) < 0)
		return errno_of(ret);
	uint32_t n = r.data_len;
	uint8_t version = r.version;
	memcpy(want + offset, src, len);

	struct eefull_range win[EEFULL_WINDOW_MAX];
	unsigned nwin = 0;
	if (sg) {
		/* The data's half-words (a neighbour byte programmed as it is), the entry, the state. */
		uint32_t lo = p.head_off & ~1u, hi = (p.head_off + p.head_len + 1) & ~1u;
		win[nwin++] = (struct eefull_range){lo, hi - lo};
		win[nwin++] = (struct eefull_range){p.entry, 16};
		win[nwin++] = (struct eefull_range){p.old_entry, 4};
	} else {
		win[nwin++] = (struct eefull_range){p.fit_lo, p.entry + 32 - p.fit_lo};
		win[nwin++] = (struct eefull_range){p.old_entry, 2};
	}
	int err = ops->open(ops->ctx, win, nwin);
	if (err) {
		*op_err = err;
		return -EIO;
	}
	ret = sieeeprom_apply(&ee, &p);
	err = ops->close(ops->ctx);
	if (x.op_err || err) {
		*op_err = x.op_err ? x.op_err : err;
		return -EIO;
	}
	if (ret < 0)
		return errno_of(ret);
	/* Read back as the stock will: the new bytes, the rest as it was, the old copy obsolete. */
	if (sieeeprom_find(&ee, id, &r) < 0 || r.entry != p.entry || r.data_len != n ||
	        r.version != version || sieeeprom_read(&ee, &r, 0, got, n) < 0 ||
	        memcmp(got, want, n) != 0 ||
	        (region[p.old_entry] | region[p.old_entry + 1] << 8) != 0xFF00)
		return -EIO;
	return 0;
}
