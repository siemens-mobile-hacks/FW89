/* SPDX-License-Identifier: MIT */
/*
 * OBEX packets (IrOBEX 1.2): the opcodes, response codes and header ids the Siemens FlexMem
 * dialect uses (doc/obex.md), a header reader that never reads past the packet and a builder that
 * never writes past its buffer.
 */
#ifndef FW89_OBEX_PACKET_H
#define FW89_OBEX_PACKET_H

#include <stddef.h>
#include <stdint.h>

#define OBEX_FINAL 0x80

#define OBEX_OP_PUT        0x02
#define OBEX_OP_GET        0x03
#define OBEX_OP_CONNECT    0x80
#define OBEX_OP_DISCONNECT 0x81
#define OBEX_OP_SETPATH    0x85
#define OBEX_OP_ABORT      0xFF

#define OBEX_RSP_CONTINUE        0x90
#define OBEX_RSP_SUCCESS         0xA0
#define OBEX_RSP_BAD_REQUEST     0xC0
#define OBEX_RSP_FORBIDDEN       0xC3
#define OBEX_RSP_NOT_FOUND       0xC4
#define OBEX_RSP_NOT_ACCEPTABLE  0xC6
#define OBEX_RSP_CONFLICT        0xC9
#define OBEX_RSP_PRECONDITION    0xCC
#define OBEX_RSP_TOO_LARGE       0xCD
#define OBEX_RSP_INTERNAL        0xD0
#define OBEX_RSP_NOT_IMPLEMENTED 0xD1
#define OBEX_RSP_UNAVAILABLE     0xD3
#define OBEX_RSP_DATABASE_FULL   0xE0

#define OBEX_HDR_NAME       0x01
#define OBEX_HDR_TYPE       0x42
#define OBEX_HDR_TIME       0x44
#define OBEX_HDR_TARGET     0x46
#define OBEX_HDR_BODY       0x48
#define OBEX_HDR_END_BODY   0x49
#define OBEX_HDR_WHO        0x4A
#define OBEX_HDR_APP_PARAMS 0x4C
#define OBEX_HDR_LENGTH     0xC3
#define OBEX_HDR_CONN_ID    0xCB

/* The smallest packet every OBEX peer must take. */
#define OBEX_MIN_PACKET 255

struct obex_hdr {
	uint8_t id;
	const uint8_t *data; /* text and byte headers: the value without the 3-byte prefix */
	size_t len;
	uint32_t value; /* 1- and 4-byte headers */
};

/* The packet length its bytes 1-2 give, or 0 when fewer than 3 bytes are there. */
size_t obex_packet_length(const uint8_t *buf, size_t n);

/* A response code's name in the OBEX specification, "Internal Server Error"; the final bit is
   ignored. "Unknown" for a code FW89 doesn't send. */
const char *obex_rsp_name(uint8_t code);

/* The next header of buf[*off..n): 1 with *h filled and *off advanced, 0 at the end, -1 when a
   header runs past n or gives a length below its own prefix. */
int obex_hdr_next(const uint8_t *buf, size_t n, size_t *off, struct obex_hdr *h);

struct obex_builder {
	uint8_t *buf;
	size_t cap;
	size_t len;
	int overflow;
};

void obex_build_start(struct obex_builder *b, uint8_t *buf, size_t cap, uint8_t code);
void obex_build_bytes(struct obex_builder *b, const void *data, size_t n);
void obex_build_u8(struct obex_builder *b, uint8_t v);
void obex_build_u16(struct obex_builder *b, uint16_t v);
/* A text or byte header (ids 0x00-0x7F). */
void obex_build_hdr(struct obex_builder *b, uint8_t id, const void *data, size_t n);
/* A 4-byte header (ids 0xC0-0xFF). */
void obex_build_hdr_u32(struct obex_builder *b, uint8_t id, uint32_t v);
/* Room left for the value of one more text or byte header. */
size_t obex_build_room(const struct obex_builder *b);
/* Writes the length into bytes 1-2: the packet's length, or 0 when something did not fit. */
size_t obex_build_end(struct obex_builder *b);

/* UTF-16BE (a NAME header's value, its terminating 00 00 optional) to UTF-8 with a NUL. Returns
   the UTF-8 length, or -1 for an odd length, a lone surrogate, a NUL inside or no room. */
int obex_utf16_to_utf8(const uint8_t *src, size_t n, char *dst, size_t cap);
/* UTF-8 to UTF-16BE without a terminator. Returns the byte count, or -1 for invalid UTF-8 or no
   room. */
int obex_utf8_to_utf16(const char *src, uint8_t *dst, size_t cap);

#endif
