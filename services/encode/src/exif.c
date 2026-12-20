/* SPDX-License-Identifier: MIT */
/*
 * An Exif 2.32 APP1 segment for a still: little-endian TIFF, IFD0 and the Exif IFD, no
 * thumbnail (CIPA DC-008).
 */
#include <string.h>
#include <encode/encode.h>

enum {
	BYTE = 1,
	ASCII = 2,
	SHORT = 3,
	LONG = 4,
	RATIONAL = 5,
	UNDEFINED = 7
};

struct entry {
	uint16_t tag, type;
	uint32_t count;
	const void *data; /* NULL: value, a SHORT or LONG */
	uint32_t value;
};

struct out {
	uint8_t *tiff;
	size_t len, cap;
	size_t exif_pointer; /* where IFD0's pointer to the Exif IFD is */
};

static void le16(uint8_t *p, unsigned v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void le32(uint8_t *p, uint32_t v) {
	le16(p, v & 0xffff);
	le16(p + 2, v >> 16);
}

static size_t type_size(unsigned type) {
	return type == SHORT ? 2 : type == LONG ? 4 : type == RATIONAL ? 8 : 1;
}

/* The IFD at o->len, its values longer than 4 bytes after it. false when it doesn't fit. */
static bool ifd(struct out *o, const struct entry *e, unsigned n) {
	size_t at = o->len, data = at + 2 + 12 * n + 4;
	if (data > o->cap)
		return false;
	uint8_t *p = o->tiff + at;
	le16(p, n);
	p += 2;
	for (unsigned i = 0; i < n; i++, p += 12) {
		size_t size = type_size(e[i].type) * e[i].count;
		le16(p, e[i].tag);
		le16(p + 2, e[i].type);
		le32(p + 4, e[i].count);
		memset(p + 8, 0, 4);
		if (e[i].tag == 0x8769)
			o->exif_pointer = at + 2 + 12 * i + 8;
		if (!e[i].data) {
			if (e[i].type == SHORT)
				le16(p + 8, e[i].value);
			else
				le32(p + 8, e[i].value);
		} else if (size <= 4) {
			memcpy(p + 8, e[i].data, size);
		} else {
			if (data + size + (size & 1) > o->cap)
				return false;
			le32(p + 8, (uint32_t)data);
			memcpy(o->tiff + data, e[i].data, size);
			if (size & 1)
				o->tiff[data + size] = 0;
			data += size + (size & 1);
		}
	}
	le32(p, 0);
	o->len = data;
	return true;
}

static size_t text(const char *s) {
	return s && *s ? strlen(s) + 1 : 0;
}

static void two(char *p, unsigned v) {
	p[0] = (char)('0' + v / 10 % 10);
	p[1] = (char)('0' + v % 10);
}

size_t enc_exif(
        const struct enc_exif *e, unsigned width, unsigned height, uint8_t *out, size_t cap) {
	static const uint8_t resolution[8] = {72, 0, 0, 0, 1, 0, 0, 0};
	char date[20] = "0000:00:00 00:00:00", offset[7] = "+00:00";
	if (e->year) {
		two(date, e->year / 100);
		two(date + 2, e->year);
		two(date + 5, e->month);
		two(date + 8, e->day);
		two(date + 11, e->hour);
		two(date + 14, e->minute);
		two(date + 17, e->second);
	}
	unsigned off = (unsigned)(e->offset_min < 0 ? -e->offset_min : e->offset_min);
	offset[0] = e->offset_min < 0 ? '-' : '+';
	two(offset + 1, off / 60);
	two(offset + 4, off % 60);

	struct entry ifd0[10], exif[11];
	unsigned n0 = 0, n1 = 0;
	size_t make = text(e->make), model = text(e->model), software = text(e->software);
	if (make)
		ifd0[n0++] = (struct entry){0x010f, ASCII, (uint32_t)make, e->make, 0};
	if (model)
		ifd0[n0++] = (struct entry){0x0110, ASCII, (uint32_t)model, e->model, 0};
	ifd0[n0++] = (struct entry){0x0112, SHORT, 1, NULL, 1};
	ifd0[n0++] = (struct entry){0x011a, RATIONAL, 1, resolution, 0};
	ifd0[n0++] = (struct entry){0x011b, RATIONAL, 1, resolution, 0};
	ifd0[n0++] = (struct entry){0x0128, SHORT, 1, NULL, 2};
	if (software)
		ifd0[n0++] = (struct entry){0x0131, ASCII, (uint32_t)software, e->software, 0};
	if (e->year)
		ifd0[n0++] = (struct entry){0x0132, ASCII, 20, date, 0};
	ifd0[n0++] = (struct entry){0x0213, SHORT, 1, NULL, 1};
	ifd0[n0++] = (struct entry){0x8769, LONG, 1, NULL, 0};

	exif[n1++] = (struct entry){0x9000, UNDEFINED, 4, "0232", 0};
	if (e->year) {
		exif[n1++] = (struct entry){0x9003, ASCII, 20, date, 0};
		exif[n1++] = (struct entry){0x9004, ASCII, 20, date, 0};
	}
	if (e->year && e->has_offset)
		for (uint16_t tag = 0x9010; tag <= 0x9012; tag++)
			exif[n1++] = (struct entry){tag, ASCII, 7, offset, 0};
	static const uint8_t components[4] = {1, 2, 3, 0};
	exif[n1++] = (struct entry){0x9101, UNDEFINED, 4, components, 0};
	exif[n1++] = (struct entry){0xa000, UNDEFINED, 4, "0100", 0};
	exif[n1++] = (struct entry){0xa001, SHORT, 1, NULL, 1};
	exif[n1++] = (struct entry){0xa002, LONG, 1, NULL, width};
	exif[n1++] = (struct entry){0xa003, LONG, 1, NULL, height};

	static const uint8_t head[] = {
	        0xff, 0xe1, 0, 0, 'E', 'x', 'i', 'f', 0, 0, 'I', 'I', 42, 0, 8, 0, 0, 0};
	if (cap < sizeof(head))
		return 0;
	memcpy(out, head, sizeof(head));
	struct out o = {out + 10, 8, cap - 10 > 0xfff0 ? 0xfff0 : cap - 10, 0};
	if (!ifd(&o, ifd0, n0))
		return 0;
	le32(o.tiff + o.exif_pointer, (uint32_t)o.len);
	if (!ifd(&o, exif, n1))
		return 0;
	size_t len = 10 + o.len;
	out[2] = (uint8_t)((len - 2) >> 8);
	out[3] = (uint8_t)(len - 2);
	return len;
}
