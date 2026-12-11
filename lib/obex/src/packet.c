/* SPDX-License-Identifier: MIT */
#include <string.h>

#include <obex/packet.h>
#include <text/text.h>

size_t obex_packet_length(const uint8_t *buf, size_t n) {
	return n < 3 ? 0 : (size_t)buf[1] << 8 | buf[2];
}

const char *obex_rsp_name(uint8_t code) {
	switch (code | OBEX_FINAL) {
	case OBEX_RSP_CONTINUE: return "Continue";
	case OBEX_RSP_SUCCESS: return "Success";
	case OBEX_RSP_BAD_REQUEST: return "Bad Request";
	case OBEX_RSP_FORBIDDEN: return "Forbidden";
	case OBEX_RSP_NOT_FOUND: return "Not Found";
	case OBEX_RSP_NOT_ACCEPTABLE: return "Not Acceptable";
	case OBEX_RSP_CONFLICT: return "Conflict";
	case OBEX_RSP_PRECONDITION: return "Precondition Failed";
	case OBEX_RSP_TOO_LARGE: return "Request Entity Too Large";
	case OBEX_RSP_INTERNAL: return "Internal Server Error";
	case OBEX_RSP_NOT_IMPLEMENTED: return "Not Implemented";
	case OBEX_RSP_UNAVAILABLE: return "Service Unavailable";
	case OBEX_RSP_DATABASE_FULL: return "Database Full";
	default: return "Unknown";
	}
}

int obex_hdr_next(const uint8_t *buf, size_t n, size_t *off, struct obex_hdr *h) {
	size_t p = *off;

	if (p >= n)
		return 0;
	h->id = buf[p];
	h->data = NULL;
	h->len = 0;
	h->value = 0;
	switch (h->id & 0xC0) {
	case 0x00:
	case 0x40: {
		size_t len;
		if (n - p < 3)
			return -1;
		len = (size_t)buf[p + 1] << 8 | buf[p + 2];
		if (len < 3 || len > n - p)
			return -1;
		h->data = buf + p + 3;
		h->len = len - 3;
		*off = p + len;
		return 1;
	}
	case 0x80:
		if (n - p < 2)
			return -1;
		h->value = buf[p + 1];
		*off = p + 2;
		return 1;
	default:
		if (n - p < 5)
			return -1;
		h->value = (uint32_t)buf[p + 1] << 24 | (uint32_t)buf[p + 2] << 16 |
		           (uint32_t)buf[p + 3] << 8 | buf[p + 4];
		*off = p + 5;
		return 1;
	}
}

void obex_build_start(struct obex_builder *b, uint8_t *buf, size_t cap, uint8_t code) {
	b->buf = buf;
	b->cap = cap;
	b->len = 0;
	b->overflow = cap < 3;
	if (!b->overflow) {
		buf[0] = code;
		buf[1] = buf[2] = 0;
		b->len = 3;
	}
}

void obex_build_bytes(struct obex_builder *b, const void *data, size_t n) {
	if (b->overflow || n > b->cap - b->len) {
		b->overflow = 1;
		return;
	}
	if (n)
		memcpy(b->buf + b->len, data, n);
	b->len += n;
}

void obex_build_u8(struct obex_builder *b, uint8_t v) {
	obex_build_bytes(b, &v, 1);
}

void obex_build_u16(struct obex_builder *b, uint16_t v) {
	uint8_t be[2] = {(uint8_t)(v >> 8), (uint8_t)v};
	obex_build_bytes(b, be, 2);
}

void obex_build_hdr(struct obex_builder *b, uint8_t id, const void *data, size_t n) {
	if (n > 0xFFFF - 3) {
		b->overflow = 1;
		return;
	}
	obex_build_u8(b, id);
	obex_build_u16(b, (uint16_t)(n + 3));
	obex_build_bytes(b, data, n);
}

void obex_build_hdr_u32(struct obex_builder *b, uint8_t id, uint32_t v) {
	uint8_t be[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
	obex_build_u8(b, id);
	obex_build_bytes(b, be, 4);
}

size_t obex_build_room(const struct obex_builder *b) {
	return b->overflow || b->cap - b->len < 3 ? 0 : b->cap - b->len - 3;
}

size_t obex_build_end(struct obex_builder *b) {
	if (b->overflow || b->len > 0xFFFF)
		return 0;
	b->buf[1] = (uint8_t)(b->len >> 8);
	b->buf[2] = (uint8_t)b->len;
	return b->len;
}

int obex_utf16_to_utf8(const uint8_t *src, size_t n, char *dst, size_t cap) {
	size_t out = 0;

	if (n % 2 || cap == 0)
		return -1;
	if (n >= 2 && src[n - 2] == 0 && src[n - 1] == 0)
		n -= 2;
	for (size_t i = 0; i < n; i += 2) {
		uint32_t cp = (uint32_t)src[i] << 8 | src[i + 1];
		char enc[4];
		size_t len;

		if (cp == 0)
			return -1;
		if (cp >= 0xD800 && cp <= 0xDBFF) {
			uint32_t lo;
			if (i + 4 > n)
				return -1;
			lo = (uint32_t)src[i + 2] << 8 | src[i + 3];
			if (lo < 0xDC00 || lo > 0xDFFF)
				return -1;
			cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
			i += 2;
		} else if (cp >= 0xDC00 && cp <= 0xDFFF)
			return -1;
		len = tx_utf8_encode(cp, enc);
		if (len == 0 || len >= cap - out)
			return -1;
		memcpy(dst + out, enc, len);
		out += len;
	}
	dst[out] = 0;
	return (int)out;
}

int obex_utf8_to_utf16(const char *src, uint8_t *dst, size_t cap) {
	const uint8_t *s = (const uint8_t *)src;
	size_t n = strlen(src), out = 0;

	if (!tx_utf8_valid(src, n))
		return -1;
	while (n) {
		size_t len;
		uint32_t cp = tx_utf8_decode(s, n, &len);

		s += len;
		n -= len;
		if (cp >= 0x10000) {
			cp -= 0x10000;
			if (cap - out < 4)
				return -1;
			dst[out++] = (uint8_t)((0xD800 | cp >> 10) >> 8);
			dst[out++] = (uint8_t)(0xD800 | cp >> 10);
			dst[out++] = (uint8_t)((0xDC00 | (cp & 0x3FF)) >> 8);
			dst[out++] = (uint8_t)(0xDC00 | (cp & 0x3FF));
		} else {
			if (cap - out < 2)
				return -1;
			dst[out++] = (uint8_t)(cp >> 8);
			dst[out++] = (uint8_t)cp;
		}
	}
	return (int)out;
}
