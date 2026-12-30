/* SPDX-License-Identifier: MIT */
/*
 * /data's size without an erase of it (fw89_disk_resize.h). A record is found by its id, not by its
 * place, so a block can be copied anywhere in the volume. The copy goes through the states of
 * sieffs's own reclaim (third_party/sieffs/doc/stock-ffs.md B3, B4): the old block says "being
 * reclaimed" before the new one gets its header, so a mount in between drops one of the two.
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>

#include <platform/disk_release.h>
#include <platform/flashmap.h>

#include "fw89_disk_resize.h"
#include "fw89_storage_progress.h"

#define UNIT 16u
#define REGION 1024u /* what the EL71's chip takes whole, once (doc/hw/nor-flash.md, fact 16) */
/* The volume keeps one block empty for its reclaims, and needs room to write at all. */
#define SPARE 2

enum kind { OTHER, EMPTY, USED };

struct header {
	uint8_t label[8];
	uint8_t count[2], zero[2];
	uint8_t state[4];
};
_Static_assert(sizeof(struct header) == UNIT, "a header is one unit");

static const uint8_t VALID[4] = {0xF0, 0xFF, 0xFF, 0xFF}, RECLAIMED[4] = {0xC0, 0xFF, 0xFF, 0xFF};

static bool erased(const uint8_t *p, size_t len) {
	while (len--)
		if (*p++ != 0xFF)
			return false;
	return true;
}

static int get(const struct disk_resize *d, unsigned i, uint32_t off, void *buf, size_t len) {
	ssize_t n = MTD_READ(d->mtd, (off_t)i * d->block + off, len, buf);
	return n < 0 ? (int)n : (size_t)n == len ? 0 : -EIO;
}

static int put(const struct disk_resize *d, unsigned i, uint32_t off, const void *buf, size_t len) {
	ssize_t n = MTD_BWRITE(d->mtd, ((off_t)i * d->block + off) / UNIT, len / UNIT, buf);
	return n < 0 ? (int)n : (size_t)n == len / UNIT ? 0 : -EIO;
}

static int erase(const struct disk_resize *d, unsigned i) {
	int ret = MTD_ERASE(d->mtd, i, 1);
	return ret < 0 ? ret : 0;
}

static int put_state(const struct disk_resize *d, unsigned i, const uint8_t state[4]) {
	struct header h;
	int ret = get(d, i, d->header, &h, sizeof(h));
	memcpy(h.state, state, 4);
	return ret ? ret : put(d, i, d->header, &h, sizeof(h));
}

/* As sieffs writes one (header_write()). */
static int label(const struct disk_resize *d, unsigned i, const uint8_t name[8], unsigned count) {
	static const uint8_t begun[4] = {0xFC, 0xFF, 0xFF, 0xFF};
	struct header h = {.count = {(uint8_t)count, (uint8_t)(count >> 8)}};
	memcpy(h.label, name, 8);
	memcpy(h.state, begun, 4);
	int ret = put_state(d, i, begun);
	if (!ret)
		ret = put(d, i, d->header, &h, sizeof(h));
	return ret ? ret : put_state(d, i, VALID);
}

static int release(const struct disk_resize *d, unsigned i) {
	static const uint8_t none[4];
	int ret = put_state(d, i, none);
	return ret ? ret : put(d, i, DISK_RELEASE_OFFSET, DISK_RELEASE_MARK, UNIT);
}

static bool going(const struct disk_resize *d, unsigned i) {
	return i >= d->first && i - d->first < d->n;
}

/* What block I is to the volume; BUF is REGION bytes. */
static int look(const struct disk_resize *d, unsigned i, uint8_t *buf, enum kind *kind, struct header *h) {
	int ret = get(d, i, d->header, h, sizeof(*h));
	*kind = OTHER;
	if (ret || memcmp(h->state, VALID, 4))
		return ret;
	*kind = EMPTY;
	for (uint32_t off = 0; off < d->block; off += REGION) {
		if ((ret = get(d, i, off, buf, REGION)))
			return ret;
		if (d->header - off < REGION)
			memset(buf + (d->header - off), 0xFF, sizeof(*h));
		if (!erased(buf, REGION)) {
			*kind = USED;
			break;
		}
	}
	return 0;
}

/* How many more empty blocks the rest of the disk needs before disk_shrink(), 0 for none, or a
 * negative errno. *USED: how many blocks have to be moved. */
static int disk_shrink_needs(const struct disk_resize *d, unsigned *used) {
	uint8_t *buf = malloc(REGION);
	int empty = 0, ret = buf ? 0 : -ENOMEM;
	*used = 0;
	for (unsigned i = 0; i < d->count && !ret; i++) {
		struct header h;
		enum kind kind;
		ret = look(d, i, buf, &kind, &h);
		if (!ret && !memcmp(h.state, RECLAIMED, 4))
			ret = -EIO;
		if (going(d, i))
			*used += kind == USED;
		else
			empty += kind == EMPTY;
	}
	free(buf);
	if (ret)
		return ret;
	int needs = (int)*used + SPARE - empty;
	return needs > 0 ? needs : 0;
}

int storage_pack(const struct disk_resize *d, const char *mount) {
	uint32_t live = 0;
	unsigned used, done = 0;
	int needs = platform_volume_pack(mount, 0, &live);
	if (needs < 0)
		return needs;
	/* No use in erasing for minutes what can't come to fit. */
	if (live / d->block + SPARE >= d->count - d->n)
		return -ENOSPC;
	while ((needs = disk_shrink_needs(d, &used)) > 0) {
		int ret = platform_volume_pack(mount, (uint32_t)needs, &live);
		if (ret < 0)
			return ret;
		if (!ret || (done += (unsigned)ret) > 2 * d->count)
			return -ENOSPC;
	}
	syslog(LOG_INFO, "storage: %u blocks reclaimed for a resize, %u to move: %d\n", done, used, needs);
	return needs;
}

/* Everything of block FROM but its header, to the erased block TO, and compares it. A region with data
 * in the second 16 bytes of any 32 takes one program only; one without takes more, the header's too. */
static int copy(const struct disk_resize *d, unsigned from, unsigned to, uint8_t *buf) {
	int ret = 0;
	for (uint32_t off = 0; off < d->block && !ret; off += REGION) {
		if ((ret = get(d, from, off, buf, REGION)))
			break;
		if (d->header - off < REGION)
			memset(buf + (d->header - off), 0xFF, sizeof(struct header));
		bool once = false;
		for (uint32_t at = UNIT; at < REGION; at += 2 * UNIT)
			once |= !erased(buf + at, UNIT);
		if (once)
			ret = put(d, to, off, buf, REGION);
		for (uint32_t at = 0; at < REGION && !ret && !once;) {
			uint32_t len = 0;
			while (at + len < REGION && !erased(buf + at + len, UNIT))
				len += UNIT;
			if (len)
				ret = put(d, to, off + at, buf + at, len);
			at += len + UNIT;
		}
		if (!ret)
			ret = get(d, to, off, buf + REGION, REGION);
		if (!ret && memcmp(buf, buf + REGION, REGION))
			ret = -EIO;
	}
	return ret;
}

static unsigned next_count(const struct header *h) {
	return ((h->count[0] | (unsigned)h->count[1] << 8) + 1) & 0xFFFF;
}

static int move(const struct disk_resize *d, unsigned from, const struct header *hf, unsigned to,
        const struct header *ht, uint8_t *buf) {
	int ret = erase(d, to);
	if (!ret)
		ret = copy(d, from, to, buf);
	if (!ret)
		ret = put_state(d, from, RECLAIMED);
	if (!ret)
		ret = label(d, to, hf->label, next_count(ht));
	if (!ret)
		ret = erase(d, from);
	return ret ? ret : label(d, from, hf->label, next_count(hf));
}

int disk_shrink(const struct disk_resize *d) {
	uint8_t *buf = malloc(2 * REGION);
	unsigned used, to = 0;
	int ret = buf ? disk_shrink_needs(d, &used) : -ENOMEM;
	if (ret > 0)
		ret = -ENOSPC;
	if (ret)
		goto out;
	storage_progress_begin(used + 1, d->block >> 10);
	storage_progress_phase(FW89_STORAGE_PHASE_MOVE);
	for (unsigned i = d->first; i < d->first + d->n && !ret; i++) {
		struct header hf, ht;
		enum kind kind;
		uint32_t started = storage_progress_ms();
		ret = look(d, i, buf, &kind, &hf);
		if (ret || kind != USED)
			continue;
		for (kind = OTHER; !ret && kind != EMPTY; to++)
			ret = to == d->count ? -ENOSPC : going(d, to) ? 0 : look(d, to, buf, &kind, &ht);
		if (!ret)
			ret = move(d, i, &hf, to - 1, &ht, buf);
		if (!ret)
			storage_progress_block(started, true);
	}
	/* Nothing is left there. Each partition goes with its first mark, the lowest first. */
	for (unsigned i = d->first; i < d->first + d->n && !ret; i++)
		ret = release(d, i);
	if (!ret)
		storage_progress_block(storage_progress_ms(), false);
out:
	free(buf);
	return ret;
}

int disk_grow(const struct disk_resize *d) {
	struct header h;
	uint8_t name[8] = {0};
	unsigned lo = 0xFFFF, hi = 0;
	bool found = false;
	int ret = 0;
	for (unsigned i = 0; i < d->count && !ret; i++) {
		if (going(d, i) || (ret = get(d, i, d->header, &h, sizeof(h))) || memcmp(h.state, VALID, 4))
			continue;
		unsigned count = h.count[0] | (unsigned)h.count[1] << 8;
		lo = count < lo ? count : lo;
		hi = count > hi ? count : hi;
		memcpy(name, h.label, 8);
		found = true;
	}
	if (ret || !found)
		return ret ? ret : -EIO;
	storage_progress_begin(d->n, d->block >> 10);
	storage_progress_phase(FW89_STORAGE_PHASE_MOVE);
	for (unsigned i = d->first + d->n; i-- > d->first && !ret;) {
		uint32_t started = storage_progress_ms();
		ret = erase(d, i);
		if (!ret)
			storage_progress_block(started, true);
	}
	/* From the top down, each partition whole before it counts: marked, then labelled but for the
	 * marked block, whose erase makes it the disk's. */
	for (unsigned p = d->first + d->n; p > d->first && !ret;) {
		p -= d->per;
		ret = release(d, p);
		for (unsigned i = p + 1; i < p + d->per && !ret; i++)
			ret = label(d, i, name, (lo + hi) / 2);
		if (!ret)
			ret = erase(d, p);
		if (!ret)
			ret = label(d, p, name, (lo + hi) / 2);
	}
	return ret;
}

/* Whether block I has a label of a disk's, and nothing else but, maybe, a mark begun. */
static int to_release(const struct disk_resize *d, unsigned i, uint8_t *buf, bool *yes) {
	struct header h;
	int ret = get(d, i, d->header, &h, sizeof(h));
	*yes = !ret && (!memcmp(h.label, "FFS", 3) || !memcmp(h.label, "FW89", 4));
	for (uint32_t off = 0; off < d->block && *yes && !ret; off += REGION) {
		ret = get(d, i, off, buf, REGION);
		if (d->header - off < REGION)
			memset(buf + (d->header - off), 0xFF, sizeof(h));
		if (!off)
			memset(buf + DISK_RELEASE_OFFSET, 0xFF, UNIT);
		*yes = !ret && erased(buf, REGION);
	}
	return ret;
}

static int marked(const struct disk_resize *d, unsigned i, bool *yes) {
	static const uint8_t none[4];
	struct header h;
	uint8_t mark[UNIT];
	int ret = get(d, i, d->header, &h, sizeof(h));
	if (!ret)
		ret = get(d, i, DISK_RELEASE_OFFSET, mark, UNIT);
	*yes = !ret && !memcmp(h.state, none, 4) && !memcmp(mark, DISK_RELEASE_MARK, UNIT);
	return ret;
}

int disk_finish_release(const struct disk_resize *d) {
	uint8_t *buf = malloc(REGION);
	unsigned done = 0;
	int ret = buf ? 0 : -ENOMEM;
	for (unsigned p = d->first; p < d->first + d->n && !ret; p += d->per) {
		bool any = false, yes = false;
		for (unsigned i = p; i < p + d->per && !ret && !any; i++)
			ret = marked(d, i, &any);
		for (unsigned i = p; i < p + d->per && !ret && any; i++) {
			if ((ret = marked(d, i, &yes)) || yes || (ret = to_release(d, i, buf, &yes)) || !yes)
				continue;
			ret = release(d, i);
			done++;
		}
	}
	free(buf);
	if (done || ret)
		syslog(ret ? LOG_ERR : LOG_WARNING, "storage: finished an interrupted resize, %u blocks %d\n",
		        done, ret);
	return ret;
}
