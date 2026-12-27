/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "stream.h"

#if __has_include(<fw89_embedded.h>)
#include <fw89_embedded.h>
#define FW89_BUNDLED_INDEX
#endif

#define INDEX_MAGIC       "F89S"
#define INDEX_VERSION     1u
#define INDEX_HEADER      0x10u
#define ENTRY_SIZE        0x40u
#define TYPE_DSP_STREAM   DSP_STOCK_STREAM
#define RECORD_PLOAD      0u
#define RECORD_DLOAD      1u
#define RECORD_BRANCH     2u
#define PROGRAM_RAM_WORDS 0x2000u

static uint32_t le32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int dsp_stock_entry(const uint8_t *region, size_t size, uint16_t type, struct dsp_stock_entry *e) {
	return dsp_stock_entry_nth(region, size, type, 0, e);
}

int dsp_bundled_entry(uint16_t type, unsigned nth, struct dsp_stock_entry *e) {
#ifdef FW89_BUNDLED_INDEX
	size_t size = 0;
	const uint8_t *index = fw89_bundled_index(&size);

	if (index)
		return dsp_stock_entry_nth(index, size, type, nth, e);
#endif
	(void)type;
	(void)nth;
	(void)e;
	return -ENOENT;
}

int dsp_stock_entry_nth(
        const uint8_t *region, size_t size, uint16_t type, unsigned nth, struct dsp_stock_entry *e) {
	if (size < INDEX_HEADER || memcmp(region, INDEX_MAGIC, 4) != 0)
		return -ENOENT;
	if (dsp_le16(region + 4) != INDEX_VERSION)
		return -EBADMSG;

	uint16_t entries = dsp_le16(region + 6);
	if (INDEX_HEADER + (size_t)entries * ENTRY_SIZE > size)
		return -EBADMSG;
	for (uint16_t i = 0; i < entries; i++) {
		const uint8_t *x = region + INDEX_HEADER + (size_t)i * ENTRY_SIZE;
		uint32_t offset = le32(x + 0x14), length = le32(x + 0x18);

		if (dsp_le16(x + 0x10) != type || nth-- > 0)
			continue;
		if (offset > size || length > size - offset)
			return -EBADMSG;
		e->data = region + offset;
		e->size = length;
		e->extra = dsp_le16(x + 0x12);
		e->from = le32(x + 0x1C);
		e->sha256 = x + 0x20;
		return 0;
	}
	return -ENOENT;
}

int dsp_stream_find(const uint8_t *region, size_t size, struct dsp_stream *s) {
	struct dsp_stock_entry e;
	int ret = dsp_stock_entry(region, size, TYPE_DSP_STREAM, &e);

	if (ret < 0)
		return ret;
	memset(s, 0, sizeof(*s));
	s->data = e.data;
	s->size = e.size;
	s->mask = e.extra;
	s->from = e.from;
	return 0;
}

int dsp_stream_at(const uint8_t *data, size_t size, uint16_t mask, struct dsp_stream *s) {
	size_t at = 0;

	while (size - at >= 4) {
		uint16_t type = dsp_le16(data + at);

		if (type == RECORD_BRANCH) {
			memset(s, 0, sizeof(*s));
			s->data = data;
			s->size = at + 4;
			s->mask = mask;
			s->from = (uint32_t)(uintptr_t)data;
			return 0;
		}
		if ((type != RECORD_PLOAD && type != RECORD_DLOAD) || size - at < 6)
			return -EBADMSG;
		at += 6 + (size_t)dsp_le16(data + at + 4) * 2;
		if (at > size)
			return -EBADMSG;
	}
	return -EBADMSG;
}

int dsp_stream_check(struct dsp_stream *s, size_t max_words) {
	size_t at = 0;

	s->records = 0;
	s->words = 0;
	while (s->size - at >= 4) {
		uint16_t type = dsp_le16(s->data + at), address = dsp_le16(s->data + at + 2);

		if (type == RECORD_BRANCH) {
			if (at + 4 != s->size || s->records == 0)
				return -EBADMSG;
			s->branch = address;
			fw89_sha256(s->data, s->size, s->sha256);
			return 0;
		}
		if ((type != RECORD_PLOAD && type != RECORD_DLOAD) || s->size - at < 6)
			return -EBADMSG;

		uint16_t count = dsp_le16(s->data + at + 4);
		size_t bytes = (size_t)count * 2;
		if (count == 0 || count > max_words || bytes > s->size - at - 6)
			return -EBADMSG;
		if (type == RECORD_PLOAD && (uint32_t)address + count > PROGRAM_RAM_WORDS)
			return -EBADMSG;
		if ((uint32_t)address + count > 0x10000u)
			return -EBADMSG;
		s->records++;
		s->words += count;
		at += 6 + bytes;
	}
	return -EBADMSG;
}

int dsp_stream_walk(
        const struct dsp_stream *s, int (*fn)(const struct dsp_record *, void *), void *arg) {
	size_t at = 0;

	for (uint16_t i = 0; i < s->records; i++) {
		struct dsp_record r = {
		        .type = dsp_le16(s->data + at),
		        .address = dsp_le16(s->data + at + 2),
		        .count = dsp_le16(s->data + at + 4),
		        .data = s->data + at + 6,
		};
		int ret = fn(&r, arg);

		if (ret < 0)
			return ret;
		at += 6 + (size_t)r.count * 2;
	}
	return 0;
}

bool dsp_stream_accepted(
        const struct dsp_stream *s, const uint8_t (*accepted)[SHA256_BYTES], size_t count) {
	for (size_t i = 0; i < count; i++)
		if (memcmp(s->sha256, accepted[i], SHA256_BYTES) == 0)
			return true;
	return false;
}

int dsp_stream_pick(const uint8_t *data, size_t size, uint16_t mask, size_t max_words,
        const uint8_t (*accepted)[SHA256_BYTES], size_t count, struct dsp_stream *s) {
	for (size_t at = 0; at < size; at += s->size) {
		if (dsp_stream_at(data + at, size - at, mask, s) < 0 || dsp_stream_check(s, max_words) < 0)
			return -EBADMSG;
		if (dsp_stream_accepted(s, accepted, count))
			return 0;
	}
	return -ENOENT;
}
