/* SPDX-License-Identifier: MIT */
#include <platform/logring.h>

#include <string.h>

void logring_init(struct logring *r, uint8_t *buf, uint32_t size) {
	r->buf = buf;
	r->size = size;
	r->head = 0;
	r->full = false;
	r->mid_line = false;
}

static void put_byte(struct logring *r, uint8_t c) {
	r->buf[r->head & (r->size - 1)] = c;
	if (++r->head == r->size)
		r->full = true;
}

static void put_u32(struct logring *r, uint32_t v) {
	for (int i = 0; i < 4; i++, v >>= 8)
		put_byte(r, (uint8_t)v);
}

void logring_put(struct logring *r, const char *s, size_t n, uint32_t up_ms, uint32_t rt_s) {
	for (size_t i = 0; i < n; i++) {
		uint8_t c = (uint8_t)s[i];
		if (c == '\r')
			continue;
		if (!r->mid_line) {
			put_byte(r, LOGRING_MARK);
			put_u32(r, up_ms);
			put_u32(r, rt_s);
			r->mid_line = true;
		}
		if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7F)
			c = '.';
		put_byte(r, c);
		if (c == '\n')
			r->mid_line = false;
	}
}

size_t logring_read(
        const struct logring *r, uint32_t *pos, uint8_t *out, size_t cap, uint32_t *lost) {
	uint32_t pending = r->head - *pos;

	*lost = 0;
	if (pending > r->size) {
		*lost = pending - r->size;
		*pos = r->head - r->size;
		pending = r->size;
	}
	size_t n = pending < cap ? pending : cap;
	for (size_t i = 0; i < n; i++)
		out[i] = r->buf[(*pos + i) & (r->size - 1)];
	*pos += (uint32_t)n;
	return n;
}

void logfmt_resync(struct logfmt *f) {
	f->have = 0;
	f->in_stamp = false;
	f->skip = true;
}

/* Days since 1970-01-01 to a civil date (H. Hinnant's algorithm). */
static void civil(uint32_t days, unsigned *y, unsigned *m, unsigned *d) {
	uint32_t z = days + 719468u;
	uint32_t era = z / 146097u;
	uint32_t doe = z - era * 146097u;
	uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
	uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
	uint32_t mp = (5u * doy + 2u) / 153u;
	*d = doy - (153u * mp + 2u) / 5u + 1u;
	*m = mp < 10u ? mp + 3u : mp - 9u;
	*y = yoe + era * 400u + (*m <= 2u);
}

static char *dec(char *p, uint32_t v, unsigned width) {
	char tmp[10];
	unsigned n = 0;
	do {
		tmp[n++] = (char)('0' + v % 10u);
		v /= 10u;
	} while (v || n < width);
	while (n)
		*p++ = tmp[--n];
	return p;
}

size_t logfmt_stamp(uint32_t up_ms, uint32_t rt_s, char *out) {
	unsigned y, mo, d;
	char *p = out;
	uint32_t s = rt_s % 86400u;

	civil(rt_s / 86400u, &y, &mo, &d);
	p = dec(p, y, 4);
	*p++ = '-';
	p = dec(p, mo, 2);
	*p++ = '-';
	p = dec(p, d, 2);
	*p++ = ' ';
	p = dec(p, s / 3600u, 2);
	*p++ = ':';
	p = dec(p, s / 60u % 60u, 2);
	*p++ = ':';
	p = dec(p, s % 60u, 2);
	memcpy(p, " up=", 4);
	p += 4;
	p = dec(p, up_ms / 1000u, 1);
	*p++ = '.';
	p = dec(p, up_ms % 1000u, 3);
	*p++ = ' ';
	return (size_t)(p - out);
}

static uint32_t le32(const uint8_t *b) {
	return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

size_t logfmt_run(
        struct logfmt *f, const uint8_t *in, size_t n, char *out, size_t cap, size_t *used) {
	size_t o = 0, i = 0;

	for (; i < n && cap - o > LOGFMT_STAMP_MAX; i++) {
		uint8_t c = in[i];
		/* Stamp bytes may hold the mark's value; text never does (logring_put). */
		if (!f->in_stamp && c == LOGRING_MARK) {
			f->skip = false;
			f->in_stamp = true;
			f->have = 0;
			continue;
		}
		if (f->skip)
			continue;
		if (f->in_stamp) {
			f->stamp[f->have++] = c;
			if (f->have == 8) {
				f->in_stamp = false;
				o += logfmt_stamp(le32(f->stamp), le32(f->stamp + 4), out + o);
			}
			continue;
		}
		out[o++] = (char)c;
	}
	*used = i;
	return o;
}

/* "YYYY-MM-DD HH:MM:SS up=S.mmm ": the text after it, or NULL. */
static const char *after_stamp(const char *s, const char *end, uint32_t *up_ms) {
	static const char form[] = "dddd-dd-dd dd:dd:dd up=";
	uint32_t ms = 0;
	unsigned decimals = 0;
	bool point = false;

	for (const char *f = form; *f; f++, s++)
		if (s >= end || (*f == 'd' ? *s < '0' || *s > '9' : *s != *f))
			return NULL;
	for (; s < end && ((*s >= '0' && *s <= '9') || (*s == '.' && !point)); s++) {
		if (*s == '.') {
			point = true;
			continue;
		}
		ms = ms * 10 + (uint32_t)(*s - '0');
		decimals += point;
	}
	if (s >= end || *s != ' ' || decimals != 3)
		return NULL;
	*up_ms = ms;
	return s + 1;
}

enum logtail logtail_read(const char *s, size_t n, uint32_t *up_ms) {
	/* powerd's line before it saves everything, for a switch-off and a restart */
	static const char off[] = "powerd: sync\n";
	const char *end = s + n;
	enum logtail got = LOGTAIL_NONE;
	uint32_t last = 0;

	while (s < end) {
		uint32_t up;
		const char *next = memchr(s, '\n', (size_t)(end - s));
		next = next ? next + 1 : end;
		const char *text = after_stamp(s, next, &up);
		if (text) {
			bool is_off = (size_t)(next - text) == sizeof(off) - 1 && !memcmp(text, off, sizeof(off) - 1);
			/* A run whose lines follow another's switch-off starts at a lower uptime. */
			if (is_off)
				got = LOGTAIL_OFF;
			else if (got == LOGTAIL_NONE || up < last)
				got = LOGTAIL_CUT;
			last = up;
		}
		s = next;
	}
	*up_ms = last;
	return got;
}

uint32_t logring_crc32(uint32_t crc, const void *data, size_t n) {
	const uint8_t *p = data;

	crc = ~crc;
	while (n--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
	}
	return ~crc;
}
