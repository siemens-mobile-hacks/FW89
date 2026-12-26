/* SPDX-License-Identifier: MIT */
#include <string.h>

#include <obex/bfb.h>

static uint16_t crc_update(uint16_t crc, const uint8_t *p, size_t n) {
	while (n--) {
		crc ^= *p++;
		for (int i = 0; i < 8; i++)
			crc = crc & 1 ? (uint16_t)(crc >> 1 ^ 0x8408) : (uint16_t)(crc >> 1);
	}
	return crc;
}

uint16_t bfb_crc_more(uint16_t crc, const uint8_t *p, size_t n) {
	return (uint16_t)~crc_update((uint16_t)~crc, p, n);
}

uint16_t bfb_crc(const uint8_t *p, size_t n) {
	return bfb_crc_more(0, p, n);
}

void bfb_frame_rx_init(struct bfb_frame_rx *r) {
	memset(r, 0, sizeof(*r));
}

int bfb_frame_rx_byte(struct bfb_frame_rx *r, uint8_t byte, uint8_t *ch, const uint8_t **payload,
                      uint8_t *len) {
	if (r->nhdr < 3) {
		r->hdr[r->nhdr++] = byte;
		while (r->nhdr == 3 && ((r->hdr[0] ^ r->hdr[1]) != r->hdr[2] || r->hdr[1] > BFB_FRAME_MAX)) {
			r->hdr[0] = r->hdr[1];
			r->hdr[1] = r->hdr[2];
			r->nhdr = 2;
		}
		r->got = 0;
		if (r->nhdr < 3 || r->hdr[1] > 0)
			return 0;
	} else
		r->payload[r->got++] = byte;
	if (r->got < r->hdr[1])
		return 0;
	*ch = r->hdr[0];
	*payload = r->payload;
	*len = r->hdr[1];
	r->nhdr = 0;
	return 1;
}

void bfb_packet_rx_init(struct bfb_packet_rx *r, uint8_t *buf, size_t cap) {
	r->buf = buf;
	r->cap = cap;
	r->got = r->need = 0;
	r->dropping = 0;
}

static int starts_packet(const uint8_t *p, size_t n) {
	return n >= 5 && (p[0] == BFB_PACKET_FIRST || p[0] == BFB_PACKET_NEXT) && (p[0] ^ p[1]) == 0xFF;
}

enum bfb_packet_result bfb_packet_rx_frame(struct bfb_packet_rx *r, const uint8_t *p, size_t n) {
	size_t take;

	if (r->need == 0) {
		if (n == 2 && p[0] == 0x01 && p[1] == 0xFE)
			return BFB_PKT_ACK;
		if (!starts_packet(p, n))
			return BFB_PKT_NOISE;
		r->need = ((size_t)p[3] << 8 | p[4]) + BFB_PACKET_OVERHEAD;
		r->got = 0;
		r->dropping = r->need > r->cap;
	}
	take = n < r->need - r->got ? n : r->need - r->got;
	if (!r->dropping)
		memcpy(r->buf + r->got, p, take);
	r->got += take;
	if (r->got < r->need)
		return BFB_PKT_MORE;
	r->need = 0;
	if (r->dropping)
		return BFB_PKT_BAD;
	{
		size_t len = r->got - BFB_PACKET_OVERHEAD;
		uint16_t crc = (uint16_t)(r->buf[len + 5] | r->buf[len + 6] << 8);
		return crc == bfb_crc(r->buf + 2, len + 3) ? BFB_PKT_DONE : BFB_PKT_BAD;
	}
}

size_t bfb_encode_frame(uint8_t ch, const uint8_t *payload, size_t n, uint8_t *out, size_t cap) {
	if (n > BFB_FRAME_MAX || cap < n + 3)
		return 0;
	out[0] = ch;
	out[1] = (uint8_t)n;
	out[2] = (uint8_t)(ch ^ n);
	if (n)
		memcpy(out + 3, payload, n);
	return n + 3;
}

size_t bfb_encoded_size(size_t n) {
	size_t data = n + BFB_PACKET_OVERHEAD;
	return data + 3 * ((data + BFB_FRAME_MAX - 1) / BFB_FRAME_MAX);
}

size_t bfb_encode_packet(uint8_t marker, uint8_t seq, const uint8_t *obex, size_t n, uint8_t *out,
                         size_t cap) {
	uint8_t head[5] = {marker, (uint8_t)~marker, seq, (uint8_t)(n >> 8), (uint8_t)n};
	size_t data = n + BFB_PACKET_OVERHEAD, pos = 0;
	uint16_t crc;

	if (n > 0xFFFF || cap < bfb_encoded_size(n))
		return 0;
	crc = (uint16_t)~crc_update(crc_update(0xFFFF, head + 2, 3), obex, n);
	for (size_t i = 0; i < data; i++) {
		uint8_t byte = i < 5 ? head[i] : i < 5 + n ? obex[i - 5] : i == 5 + n ? (uint8_t)crc : (uint8_t)(crc >> 8);
		if (i % BFB_FRAME_MAX == 0) {
			size_t len = data - i < BFB_FRAME_MAX ? data - i : BFB_FRAME_MAX;
			out[pos++] = BFB_CH_DATA;
			out[pos++] = (uint8_t)len;
			out[pos++] = (uint8_t)(BFB_CH_DATA ^ len);
		}
		out[pos++] = byte;
	}
	return pos;
}
