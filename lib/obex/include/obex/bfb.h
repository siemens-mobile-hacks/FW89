/* SPDX-License-Identifier: MIT */
/*
 * BFB, the Siemens cable's frame layer that x35-x55 phones carry OBEX in after AT^SBFB=1
 * (doc/obex.md, "BFB"). A frame is <channel> <length> <channel ^ length> and up to 32 bytes. On
 * channel 0x16 a run of frames carries one data packet:
 *   <0x02 first | 0x03 later> <its complement> <sequence> <length, BE> <OBEX packet> <CRC, LE>
 * with CRC-16/X.25 over the sequence, the length and the packet; the receiver answers each whole
 * packet with the acknowledgement 01 FE on the same channel.
 */
#ifndef FW89_OBEX_BFB_H
#define FW89_OBEX_BFB_H

#include <stddef.h>
#include <stdint.h>

#define BFB_CH_CONFIG 0x01
#define BFB_CH_CORE   0x02
#define BFB_CH_AT     0x06
#define BFB_CH_DATA   0x16

#define BFB_FRAME_MAX 32

#define BFB_CORE_PING     0x14
#define BFB_CORE_PING_ACK 0xAA
#define BFB_SPEED         0xC0
#define BFB_SPEED_ACK     0xCC
#define BFB_SPEED_REFUSED 0xCF

#define BFB_PACKET_FIRST 0x02
#define BFB_PACKET_NEXT  0x03
/* What a data packet adds to the OBEX packet. */
#define BFB_PACKET_OVERHEAD 7

/* CRC-16/X.25: reflected 0x1021, initial 0xFFFF, complemented. */
uint16_t bfb_crc(const uint8_t *p, size_t n);
/* The CRC of what crc covers (0: nothing yet) and the n bytes after it. */
uint16_t bfb_crc_more(uint16_t crc, const uint8_t *p, size_t n);

struct bfb_frame_rx {
	uint8_t hdr[3];
	uint8_t nhdr;
	uint8_t payload[BFB_FRAME_MAX];
	uint8_t got;
};

void bfb_frame_rx_init(struct bfb_frame_rx *r);
/* One byte; 1 when it completes a frame (its channel, payload and length set), else 0. A header
   whose check byte is wrong, or that gives more than 32 bytes, loses its first byte. */
int bfb_frame_rx_byte(struct bfb_frame_rx *r, uint8_t byte, uint8_t *ch, const uint8_t **payload,
                      uint8_t *len);

enum bfb_packet_result {
	BFB_PKT_MORE,  /* part of a packet, or nothing */
	BFB_PKT_ACK,   /* the acknowledgement 01 FE */
	BFB_PKT_DONE,  /* a whole packet with a good CRC */
	BFB_PKT_BAD,   /* a packet with a bad CRC, or longer than the buffer: dropped */
	BFB_PKT_NOISE, /* a frame that starts no packet */
};

struct bfb_packet_rx {
	uint8_t *buf; /* the whole data packet, BFB_PACKET_OVERHEAD bytes more than its OBEX packet */
	size_t cap;
	size_t got;
	size_t need;
	int dropping;
};

void bfb_packet_rx_init(struct bfb_packet_rx *r, uint8_t *buf, size_t cap);
/* One channel-0x16 frame's payload. After BFB_PKT_DONE: buf[2] is the sequence number and
   buf[5..5 + obex length) the OBEX packet. */
enum bfb_packet_result bfb_packet_rx_frame(struct bfb_packet_rx *r, const uint8_t *p, size_t n);

/* One frame into out; its length, or 0 without room or for more than 32 bytes. */
size_t bfb_encode_frame(uint8_t ch, const uint8_t *payload, size_t n, uint8_t *out, size_t cap);
/* The frames that carry an OBEX packet; their length, or 0 without room. */
size_t bfb_encode_packet(uint8_t marker, uint8_t seq, const uint8_t *obex, size_t n, uint8_t *out,
                         size_t cap);
/* The length bfb_encode_packet() needs for n bytes of OBEX packet. */
size_t bfb_encoded_size(size_t n);

#endif
