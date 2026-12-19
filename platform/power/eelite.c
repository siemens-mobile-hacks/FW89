/* SPDX-License-Identifier: MIT */
/*
 * EELITE and EEFULL block lookup (eelite.h), read only, over the sieeeprom library
 * (third_party/sieeeprom, its doc/format.md): every record form, including EEFULL blocks whose
 * data is in units with an inline tail under the entry, and the copy the stock's mount keeps.
 * No libc and no .data or .bss: the bootcore's service hook calls eelite_flat() (bootsvc.c).
 */
#include <errno.h>
#include <stdint.h>

#include "eelite.h"
#include "sieeeprom.h"

static int map_read(void *ctx, uint32_t off, void *buf, uint32_t len) {
	const uint8_t *src = (const uint8_t *)ctx + off;
	uint8_t *dst = buf;

	for (uint32_t i = 0; i < len; i++)
		dst[i] = src[i];
	return 0;
}

static int errno_of(int err) {
	return err == SIEEEPROM_ERR_NOTFOUND ? -ENOENT : -EINVAL;
}

/* fl outlives ee: ee keeps a pointer to it. Fields one by one, so nothing calls memset. */
static int find(const uint8_t *region, uint32_t size, enum sieeeprom_kind kind, uint32_t id,
        sieeeprom_flash *fl, sieeeprom *ee, sieeeprom_rec *r) {
	fl->ctx = (void *)region;
	fl->size = size;
	fl->map = region;
	fl->read = map_read;
	fl->program = 0;
	fl->erase = 0;
	int ret = sieeeprom_open(ee, fl, kind);
	if (ret == 0)
		ret = sieeeprom_find(ee, id, r);
	/* Not found past a damaged entry: the block may be behind it. */
	return ret == SIEEEPROM_ERR_NOTFOUND && ee->corrupt ? SIEEEPROM_ERR_CORRUPT : ret;
}

int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *b) {
	sieeeprom_flash fl;
	sieeeprom ee;
	sieeeprom_rec r;
	int ret = find(region, size, SIEEEPROM_EELITE, id, &fl, &ee, &r);

	if (ret < 0)
		return errno_of(ret);
	b->size = r.data_len;
	b->version = r.version;
	b->data = sieeeprom_flat(&ee, &r);
	if (b->data)
		return 0;
	if (r.data_len > sizeof(b->inline_data) ||
	        sieeeprom_read(&ee, &r, 0, b->inline_data, r.data_len) < 0)
		return -EINVAL;
	b->data = b->inline_data;
	return 0;
}

const uint8_t *eelite_flat(const uint8_t *region, uint32_t size, uint32_t id, uint32_t *len) {
	sieeeprom_flash fl;
	sieeeprom ee;
	sieeeprom_rec r;

	if (find(region, size, SIEEEPROM_EELITE, id, &fl, &ee, &r) < 0)
		return 0;
	*len = r.data_len;
	return sieeeprom_flat(&ee, &r);
}

int eefull_read(const uint8_t *region, uint32_t size, uint32_t id, uint8_t *buf, uint32_t max,
        uint32_t *len, uint8_t *version) {
	sieeeprom_flash fl;
	sieeeprom ee;
	sieeeprom_rec r;
	int ret = find(region, size, SIEEEPROM_EEFULL, id, &fl, &ee, &r);

	if (ret < 0)
		return errno_of(ret);
	*version = r.version;
	*len = r.data_len;
	if (r.data_len > max)
		return -ENOSPC;
	return sieeeprom_read(&ee, &r, 0, buf, r.data_len) < 0 ? -EINVAL : 0;
}
