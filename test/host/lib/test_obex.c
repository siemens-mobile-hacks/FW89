/* SPDX-License-Identifier: MIT */
/*
 * lib/obex on the host: the OBEX packet reader and builder, BFB framing, the FlexMem server over a
 * temporary directory and the link (AT interpreter, echo, mode switches, the "+++" escape, BFB).
 * The expected bytes are what the stock EL71 and S75 firmware answer (doc/obex.md). Malformed,
 * truncated and random input runs under ASan and UBSan: nothing may crash or read out of bounds.
 *
 *   test_obex WORKDIR
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <obex/bfb.h>
#include <obex/link.h>
#include <obex/packet.h>
#include <obex/server.h>

#include "check.h"

static const uint8_t folder_browsing[16] = {0xF9, 0xEC, 0x7B, 0xC4, 0x95, 0x3C, 0x11, 0xD2,
                                            0x98, 0x4E, 0x52, 0x54, 0x00, 0xDC, 0x9E, 0x09};
static const uint8_t flexmem[16] = {0x6B, 0x01, 0xCB, 0x31, 0x41, 0x06, 0x11, 0xD4,
                                    0x9A, 0x77, 0x00, 0x50, 0xDA, 0x3F, 0x47, 0x1F};

static char work[256], data_dir[300], card_dir[300];
static int card_present = 1;

static int space(void *ctx, const char *path, uint64_t *total, uint64_t *avail) {
	(void)ctx;
	if (!strcmp(path, data_dir)) {
		*total = 17573880;
		*avail = 6313788;
		return 0;
	}
	if (!strcmp(path, card_dir) && card_present) {
		*total = 0x1F800000;
		*avail = 0x1F7A6000;
		return 0;
	}
	return -1;
}

int __real_chmod(const char *path, mode_t mode);
static int chmod_ignored;

int __wrap_chmod(const char *path, mode_t mode) {
	return chmod_ignored ? 0 : __real_chmod(path, mode);
}

/* NuttX's rename() leaves an existing destination alone. A power cut is the failure of this and every
   later call. */
int __real_rename(const char *from, const char *to);
static int renames_left = -1; /* before the cut; -1: none */

/* The card is another volume, and what is written to it can't be stored. */
static int two_volumes, sync_fails;

int __real_fsync(int fd);
int __wrap_fsync(int fd) {
	if (!sync_fails)
		return __real_fsync(fd);
	errno = EIO;
	return -1;
}

int __wrap_rename(const char *from, const char *to) {
	struct stat st;
	if (two_volumes) {
		errno = EXDEV;
		return -1;
	}
	if (renames_left == 0) {
		errno = EIO;
		return -1;
	}
	if (renames_left > 0)
		renames_left--;
	if (stat(to, &st) == 0) {
		errno = EEXIST;
		return -1;
	}
	return __real_rename(from, to);
}

/* An hour more from 27 December 2025 on. */
static time_t local_time(time_t utc) {
	return utc + (utc < 1766800000 ? 3 : 4) * 3600;
}

static const struct obex_root roots[] = {
        {"Data", data_dir, "W", ""},
        {"Cache", "/nonexistent-cache", "W", ""},
        {"MMCard", card_dir, "RW", "R"},
};

static struct obex_server_config server_cfg(uint16_t max) {
	struct obex_server_config c = {
	        .roots = roots,
	        .nroots = 3,
	        .max_packet = max,
	        .body_chunk = 8192,
	        .listing_max = 65536,
	        .ops = {.space = space},
	};
	return c;
}

/* --- request building ---------------------------------------------------------------------------- */

static uint8_t req[70000], rsp[70000];
static size_t req_len;

static struct obex_builder rb;

static void begin(uint8_t op) {
	obex_build_start(&rb, req, sizeof(req), op);
}

static void name_hdr(const char *name) {
	uint8_t u[1024];
	int n = obex_utf8_to_utf16(name, u, sizeof(u) - 2);
	CHECK(n >= 0);
	if (n > 0) {
		u[n] = u[n + 1] = 0;
		n += 2;
	}
	obex_build_hdr(&rb, OBEX_HDR_NAME, u, (size_t)(n < 0 ? 0 : n));
}

static size_t finish(void) {
	req_len = obex_build_end(&rb);
	CHECK(req_len > 0);
	return req_len;
}

static size_t call(struct obex_server *s) {
	return obex_server_request(s, req, req_len, rsp, s->cfg.max_packet);
}

static uint8_t code(struct obex_server *s) {
	size_t n = call(s);
	CHECK(n >= 3);
	CHECK_INT(obex_packet_length(rsp, n), n);
	return rsp[0];
}

static void connect_to(const uint8_t target[16], uint16_t peer) {
	begin(OBEX_OP_CONNECT);
	obex_build_u8(&rb, 0x10);
	obex_build_u8(&rb, 0);
	obex_build_u16(&rb, peer);
	obex_build_hdr(&rb, OBEX_HDR_TARGET, target, 16);
	finish();
}

static void connect_flexmem(uint16_t peer) {
	connect_to(flexmem, peer);
}

static uint8_t setpath(struct obex_server *s, uint8_t flags, const char *name) {
	begin(OBEX_OP_SETPATH);
	obex_build_u8(&rb, flags);
	obex_build_u8(&rb, 0);
	if (name)
		name_hdr(name);
	finish();
	return code(s);
}

/* A whole GET using the given response buffer size on every packet. */
static size_t get_limited(struct obex_server *s, uint8_t *out, size_t cap, uint32_t *length,
        int *packets, size_t limit) {
	size_t got = 0, n = obex_server_request(s, req, req_len, rsp, limit);
	*packets = 0;
	*length = 0xFFFFFFFF;
	for (;;) {
		size_t off = 3;
		struct obex_hdr h;
		(*packets)++;
		CHECK(n >= 3 && n <= limit);
		if (n < 3 || (rsp[0] != OBEX_RSP_CONTINUE && rsp[0] != OBEX_RSP_SUCCESS))
			return (size_t)-1;
		while (obex_hdr_next(rsp, n, &off, &h) > 0) {
			if (h.id == OBEX_HDR_LENGTH)
				*length = h.value;
			if ((h.id == OBEX_HDR_BODY || h.id == OBEX_HDR_END_BODY) && got + h.len <= cap) {
				memcpy(out + got, h.data, h.len);
				got += h.len;
			}
		}
		if (rsp[0] == OBEX_RSP_SUCCESS)
			return got;
		begin(OBEX_OP_GET | OBEX_FINAL);
		finish();
		n = obex_server_request(s, req, req_len, rsp, limit);
	}
}

static size_t get_all(struct obex_server *s, uint8_t *out, size_t cap, uint32_t *length, int *packets) {
	return get_limited(s, out, cap, length, packets, s->cfg.max_packet);
}

static char listing[70000];

static const char *list(struct obex_server *s) {
	uint32_t len;
	int packets;
	size_t n;
	begin(OBEX_OP_GET | OBEX_FINAL);
	obex_build_hdr(&rb, OBEX_HDR_TYPE, "x-obex/folder-listing", 22);
	finish();
	n = get_all(s, (uint8_t *)listing, sizeof(listing) - 1, &len, &packets);
	if (n == (size_t)-1)
		return "";
	listing[n] = 0;
	CHECK_INT(len, n);
	CHECK(packets >= 2); /* the data, then an empty END-OF-BODY, as the stock firmware sends it */
	return listing;
}

static uint8_t put_file(struct obex_server *s, const char *name, const uint8_t *data, size_t n, size_t piece) {
	size_t off = 0;
	begin(OBEX_OP_PUT);
	name_hdr(name);
	finish();
	if (code(s) != OBEX_RSP_CONTINUE)
		return rsp[0];
	do {
		size_t take = n - off < piece ? n - off : piece;
		int last = off + take == n;
		begin(last ? OBEX_OP_PUT | OBEX_FINAL : OBEX_OP_PUT);
		obex_build_hdr(&rb, last ? OBEX_HDR_END_BODY : OBEX_HDR_BODY, data + off, take);
		finish();
		off += take;
		if (code(s) != (last ? OBEX_RSP_SUCCESS : OBEX_RSP_CONTINUE))
			return rsp[0];
	} while (off < n);
	return OBEX_RSP_SUCCESS;
}

static uint8_t delete(struct obex_server *s, const char *name) {
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr(name);
	finish();
	return code(s);
}

static uint32_t info(struct obex_server *s, uint8_t kind, const char *partition) {
	uint8_t tlv[80];
	size_t n = 0, off = 3;
	struct obex_hdr h;
	tlv[n++] = 0x32;
	if (!partition) {
		tlv[n++] = 1;
		tlv[n++] = kind;
	} else {
		int u = obex_utf8_to_utf16(partition, tlv + 4, sizeof(tlv) - 6);
		tlv[4 + u] = tlv[5 + u] = 0;
		tlv[1] = (uint8_t)(u + 4);
		tlv[2] = kind;
		tlv[3] = (uint8_t)(u + 2);
		n = (size_t)u + 6;
	}
	begin(OBEX_OP_GET | OBEX_FINAL);
	obex_build_hdr(&rb, OBEX_HDR_APP_PARAMS, tlv, n);
	finish();
	n = call(s);
	CHECK_INT(rsp[0], OBEX_RSP_SUCCESS);
	CHECK_INT(n, 12);
	if (obex_hdr_next(rsp, n, &off, &h) <= 0 || h.id != OBEX_HDR_APP_PARAMS || h.len != 6 || h.data[0] != 0x32)
		return 0xDEAD;
	return (uint32_t)h.data[2] << 24 | (uint32_t)h.data[3] << 16 | (uint32_t)h.data[4] << 8 | h.data[5];
}

static uint8_t move(struct obex_server *s, const char *op, const char *src, const char *dst) {
	uint8_t tlv[600];
	size_t n = 0;
	int u;
	tlv[n++] = 0x34;
	tlv[n++] = 4;
	memcpy(tlv + n, op, 4);
	n += 4;
	tlv[n++] = 0x35;
	u = obex_utf8_to_utf16(src, tlv + n + 1, 255);
	tlv[n] = (uint8_t)u;
	n += 1 + (size_t)u;
	tlv[n++] = 0x36;
	u = obex_utf8_to_utf16(dst, tlv + n + 1, 255);
	tlv[n] = (uint8_t)u;
	n += 1 + (size_t)u;
	begin(OBEX_OP_PUT | OBEX_FINAL);
	obex_build_hdr(&rb, OBEX_HDR_APP_PARAMS, tlv, n);
	finish();
	return code(s);
}

/* --- packet ------------------------------------------------------------------------------------- */

static void test_packet(void) {
	struct obex_hdr h;
	size_t off;
	uint8_t buf[16];
	char utf8[32];
	struct obex_builder b;

	/* A header that runs past the packet, or says it is shorter than its prefix. */
	const uint8_t trunc[] = {0x83, 0x00, 0x08, 0x01, 0x00, 0x09, 0x00, 0x41};
	off = 3;
	CHECK_INT(obex_hdr_next(trunc, sizeof(trunc), &off, &h), -1);
	const uint8_t short_len[] = {0x83, 0x00, 0x06, 0x42, 0x00, 0x02};
	off = 3;
	CHECK_INT(obex_hdr_next(short_len, sizeof(short_len), &off, &h), -1);
	const uint8_t u32_cut[] = {0x83, 0x00, 0x06, 0xCB, 0x00, 0x00};
	off = 3;
	CHECK_INT(obex_hdr_next(u32_cut, sizeof(u32_cut), &off, &h), -1);
	const uint8_t ok[] = {0x83, 0x00, 0x0B, 0xCB, 0x00, 0x00, 0x04, 0x00, 0x49, 0x00, 0x03};
	off = 3;
	CHECK_INT(obex_hdr_next(ok, sizeof(ok), &off, &h), 1);
	CHECK_INT(h.value, 0x400);
	CHECK_INT(obex_hdr_next(ok, sizeof(ok), &off, &h), 1);
	CHECK_INT(h.id, 0x49);
	CHECK_INT(h.len, 0);
	CHECK_INT(obex_hdr_next(ok, sizeof(ok), &off, &h), 0);
	CHECK_INT(obex_packet_length(ok, 2), 0);

	obex_build_start(&b, buf, sizeof(buf), 0xA0);
	obex_build_hdr(&b, OBEX_HDR_BODY, "0123456789", 10);
	CHECK_INT(obex_build_end(&b), 16);
	obex_build_start(&b, buf, sizeof(buf), 0xA0);
	obex_build_hdr(&b, OBEX_HDR_BODY, "0123456789A", 11);
	CHECK_INT(obex_build_end(&b), 0);
	obex_build_start(&b, buf, 2, 0xA0);
	CHECK_INT(obex_build_end(&b), 0);

	/* UTF-16BE names: with and without the terminator, surrogate pairs, bad ones. */
	const uint8_t data[] = {0x00, 'D', 0x00, 'a', 0x00, 0x00};
	CHECK_INT(obex_utf16_to_utf8(data, 6, utf8, sizeof(utf8)), 2);
	CHECK_STR(utf8, "Da");
	CHECK_INT(obex_utf16_to_utf8(data, 4, utf8, sizeof(utf8)), 2);
	CHECK_INT(obex_utf16_to_utf8(data, 5, utf8, sizeof(utf8)), -1);
	const uint8_t pair[] = {0xD8, 0x3D, 0xDE, 0x00};
	CHECK_INT(obex_utf16_to_utf8(pair, 4, utf8, sizeof(utf8)), 4);
	CHECK_STR(utf8, "\xF0\x9F\x98\x80");
	CHECK_INT(obex_utf16_to_utf8(pair, 2, utf8, sizeof(utf8)), -1);
	CHECK_INT(obex_utf16_to_utf8(pair + 2, 2, utf8, sizeof(utf8)), -1);
	const uint8_t nul[] = {0x00, 'a', 0x00, 0x00, 0x00, 'b'};
	CHECK_INT(obex_utf16_to_utf8(nul, 6, utf8, sizeof(utf8)), -1);
	CHECK_INT(obex_utf16_to_utf8(data, 6, utf8, 2), -1);
	CHECK_INT(obex_utf8_to_utf16("\xF0\x9F\x98\x80", buf, sizeof(buf)), 4);
	CHECK(!memcmp(buf, pair, 4));
	CHECK_INT(obex_utf8_to_utf16("\xC3", buf, sizeof(buf)), -1);
	CHECK_INT(obex_utf8_to_utf16("abc", buf, 4), -1);
}

/* --- BFB ---------------------------------------------------------------------------------------- */

static void test_bfb(void) {
	struct bfb_frame_rx fr;
	struct bfb_packet_rx pr;
	uint8_t wire[4096], pkt[600], obex[512], ch, len;
	const uint8_t *payload;
	size_t n, frames = 0;

	CHECK_INT(bfb_crc((const uint8_t *)"123456789", 9), 0x906E);

	/* The link probe and its answer (doc/obex.md, BFB). */
	n = bfb_encode_frame(BFB_CH_CORE, (const uint8_t[]){0x14}, 1, wire, sizeof(wire));
	CHECK_INT(n, 4);
	CHECK(!memcmp(wire, "\x02\x01\x03\x14", 4));
	n = bfb_encode_frame(BFB_CH_DATA, (const uint8_t[]){0x01, 0xFE}, 2, wire, sizeof(wire));
	CHECK(!memcmp(wire, "\x16\x02\x14\x01\xFE", 5));
	CHECK_INT(bfb_encode_frame(1, wire, 33, wire, sizeof(wire)), 0);

	/* Noise before a frame, and a header with a wrong check byte, are skipped. */
	bfb_frame_rx_init(&fr);
	const uint8_t noisy[] = {0x55, 0x02, 0x01, 0x04, 0x02, 0x01, 0x03, 0x14, 0x06, 0x00, 0x06};
	for (size_t i = 0; i < sizeof(noisy); i++)
		if (bfb_frame_rx_byte(&fr, noisy[i], &ch, &payload, &len)) {
			frames++;
			if (frames == 1) {
				CHECK_INT(ch, 2);
				CHECK_INT(len, 1);
				CHECK_INT(payload[0], 0x14);
			} else {
				CHECK_INT(ch, 6);
				CHECK_INT(len, 0);
			}
		}
	CHECK_INT(frames, 2);

	/* A packet over several frames comes back whole; a flipped bit fails its CRC. */
	for (size_t i = 0; i < sizeof(obex); i++)
		obex[i] = (uint8_t)(i * 7 + 1);
	n = bfb_encode_packet(BFB_PACKET_FIRST, 5, obex, 200, wire, sizeof(wire));
	CHECK_INT(n, bfb_encoded_size(200));
	for (int flip = 0; flip < 2; flip++) {
		enum bfb_packet_result last = BFB_PKT_MORE;
		if (flip)
			wire[40] ^= 0x10;
		bfb_frame_rx_init(&fr);
		bfb_packet_rx_init(&pr, pkt, sizeof(pkt));
		for (size_t i = 0; i < n; i++)
			if (bfb_frame_rx_byte(&fr, wire[i], &ch, &payload, &len)) {
				CHECK_INT(ch, BFB_CH_DATA);
				last = bfb_packet_rx_frame(&pr, payload, len);
			}
		CHECK_INT(last, flip ? BFB_PKT_BAD : BFB_PKT_DONE);
		if (!flip) {
			CHECK_INT(pkt[2], 5);
			CHECK(!memcmp(pkt + 5, obex, 200));
		}
	}
	/* Too long for the buffer: dropped whole, the next packet is taken again. */
	bfb_packet_rx_init(&pr, pkt, 100);
	n = bfb_encode_packet(BFB_PACKET_NEXT, 1, obex, 200, wire, sizeof(wire));
	{
		enum bfb_packet_result last = BFB_PKT_MORE;
		bfb_frame_rx_init(&fr);
		for (size_t i = 0; i < n; i++)
			if (bfb_frame_rx_byte(&fr, wire[i], &ch, &payload, &len))
				last = bfb_packet_rx_frame(&pr, payload, len);
		CHECK_INT(last, BFB_PKT_BAD);
	}
	CHECK_INT(bfb_packet_rx_frame(&pr, (const uint8_t[]){0x01, 0xFE}, 2), BFB_PKT_ACK);
	CHECK_INT(bfb_packet_rx_frame(&pr, (const uint8_t[]){0x09, 0x09}, 2), BFB_PKT_NOISE);
	CHECK_INT(bfb_encode_packet(2, 0, obex, 200, wire, 10), 0);
}

/* --- server ------------------------------------------------------------------------------------- */

static void test_server(void) {
	struct obex_server s;
	struct obex_server_config cfg = server_cfg(0x200B);
	static uint8_t big[20000], back[20000];
	uint32_t length;
	int packets;
	size_t n;
	struct stat st;
	const char *l;
	char path[400];

	obex_server_init(&s, &cfg);

	/* Before CONNECT: Forbidden, as the stock firmware answers. ABORT is always answered. */
	CHECK_INT(setpath(&s, 2, ""), OBEX_RSP_FORBIDDEN);
	begin(OBEX_OP_ABORT);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);

	/* CONNECT: the stock EL71's answer, max packet 0x200B, id 0x400, WHO = the target. */
	connect_flexmem(0x4006);
	n = call(&s);
	const uint8_t expect[] = {0xA0, 0x00, 0x1F, 0x10, 0x00, 0x20, 0x0B, 0xCB, 0x00, 0x00, 0x04, 0x00, 0x4A, 0x00, 0x13};
	CHECK_INT(n, 0x1F);
	CHECK(!memcmp(rsp, expect, sizeof(expect)));
	CHECK(!memcmp(rsp + 15, flexmem, 16));
	CHECK_INT(s.peer_max, 0x200B);
	/* A second CONNECT without DISCONNECT counts on, as on the stock firmware. */
	connect_flexmem(0x0806);
	call(&s);
	CHECK_INT(rsp[9], 0x01);
	CHECK_INT(s.peer_max, 0x0806);
	begin(OBEX_OP_DISCONNECT);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	connect_flexmem(0x4006);
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);

	/* Unknown target: refused. No target: accepted without id or WHO. */
	begin(OBEX_OP_CONNECT);
	obex_build_u8(&rb, 0x10);
	obex_build_u8(&rb, 0);
	obex_build_u16(&rb, 0x4006);
	obex_build_hdr(&rb, OBEX_HDR_TARGET, "nonsense", 8);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_FORBIDDEN);
	begin(OBEX_OP_CONNECT);
	obex_build_u8(&rb, 0x10);
	obex_build_u8(&rb, 0);
	obex_build_u16(&rb, 0x4006);
	finish();
	CHECK_INT(call(&s), 7);
	connect_flexmem(0x4006);
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);

	/* Unknown opcodes: Not implemented (0x86, 0x04 on the stock S75). */
	begin(0x86);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_NOT_IMPLEMENTED);

	/* SETPATH back to the virtual root with a terminator-only Unicode Name. */
	CHECK_INT(setpath(&s, 2, "Data"), OBEX_RSP_SUCCESS);
	begin(OBEX_OP_SETPATH);
	obex_build_u16(&rb, 0x0200);
	obex_build_hdr(&rb, OBEX_HDR_NAME, (uint8_t[]){0, 0}, 2);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	CHECK_INT(s.root, -1);

	/* The root: the partitions that are there, as the stock firmware lists them. */
	CHECK_INT(setpath(&s, 2, ""), OBEX_RSP_SUCCESS);
	l = list(&s);
	CHECK_STR(l, "<?xml version=\"1.0\"?>\r\n"
	             "<!DOCTYPE folder-listing SYSTEM \"obex-folder-listing.dtd\">\r\n"
	             "<folder-listing version=\"1.0\">\r\n"
	             "<folder name=\"Data\" modified=\"19970101T000000\" user-perm=\"W\" group-perm=\"W\" />\r\n"
	             "<folder name=\"MMCard\" modified=\"19970101T000000\" user-perm=\"W\" group-perm=\"RW\" />\r\n"
	             "</folder-listing>\r\n");
	/* The caller may offer less space than the peer negotiated at CONNECT. */
	begin(OBEX_OP_GET | OBEX_FINAL);
	obex_build_hdr(&rb, OBEX_HDR_TYPE, "x-obex/folder-listing", 22);
	finish();
	n = get_limited(&s, back, sizeof(back), &length, &packets, OBEX_MIN_PACKET);
	CHECK_INT(n, strlen(l));
	CHECK_INT(length, strlen(l));
	CHECK(packets >= 3);
	CHECK(!memcmp(back, l, strlen(l)));
	s.cfg.read_only = 1;
	l = list(&s);
	CHECK(strstr(l, "user-perm=\"R\" group-perm=\"\"") != NULL);
	CHECK(!strstr(l, "perm=\"W") && !strstr(l, "perm=\"RW"));
	s.cfg.read_only = 0;
	CHECK_INT(setpath(&s, 2, "Cache"), OBEX_RSP_NOT_FOUND);
	CHECK_INT(setpath(&s, 0, "NewRoot"), OBEX_RSP_NOT_FOUND);
	CHECK_INT(delete(&s, "Data"), OBEX_RSP_NOT_FOUND);
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr("r.txt");
	obex_build_hdr(&rb, OBEX_HDR_END_BODY, "x", 1);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_FORBIDDEN);
	CHECK_INT(setpath(&s, 3, NULL), OBEX_RSP_SUCCESS);

	/* Capacity and free space: the partition-less form asks about Data. */
	CHECK_INT(info(&s, 1, NULL), 17573880);
	CHECK_INT(info(&s, 2, NULL), 6313788);
	CHECK_INT(info(&s, 1, "\\Data"), 17573880);
	CHECK_INT(info(&s, 1, "\\MMCard"), 0x1F800000);
	CHECK_INT(info(&s, 2, "\\mmcard"), 0x1F7A6000);
	CHECK_INT(info(&s, 1, "MMCard"), 17573880);
	CHECK_INT(info(&s, 1, "\\Cache"), 0);
	CHECK_INT(info(&s, 2, "\\Cache"), 0xFFFFFFFF);
	card_present = 0;
	CHECK_INT(info(&s, 2, "\\MMCard"), 0xFFFFFFFF);
	CHECK(!strstr(list(&s), "MMCard"));
	card_present = 1;

	/* Folders: enter, make, not found. */
	CHECK_INT(setpath(&s, 2, "data"), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 2, "NoSuch"), OBEX_RSP_NOT_FOUND);
	CHECK_INT(setpath(&s, 0, "Misc"), OBEX_RSP_SUCCESS);
	snprintf(path, sizeof(path), "%s/Misc", data_dir);
	CHECK(stat(path, &st) == 0 && S_ISDIR(st.st_mode));
	CHECK_INT(setpath(&s, 3, NULL), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 0, "Misc"), OBEX_RSP_SUCCESS); /* there already: entered */
	CHECK_INT(setpath(&s, 2, ".."), OBEX_RSP_NOT_FOUND);
	CHECK_INT(setpath(&s, 0, "a/b"), OBEX_RSP_NOT_FOUND);
	CHECK_STR(s.cwd, path);

	/* An empty folder still gets its listing. */
	l = list(&s);
	CHECK(strstr(l, "<folder-listing version=\"1.0\">\r\n</folder-listing>\r\n") != NULL);

	/* PUT in pieces, GET in the stock firmware's packets: 8192 bytes of body each. */
	for (size_t i = 0; i < sizeof(big); i++)
		big[i] = (uint8_t)(i * 7 + 3);
	CHECK_INT(put_file(&s, "big.bin", big, sizeof(big), 8000), OBEX_RSP_SUCCESS);
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("big.bin");
	finish();
	n = get_all(&s, back, sizeof(back), &length, &packets);
	CHECK_INT(n, sizeof(big));
	CHECK_INT(length, sizeof(big));
	CHECK_INT(packets, 3);
	CHECK(!memcmp(back, big, sizeof(big)));
	memset(back, 0, sizeof(back));
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("big.bin");
	finish();
	n = get_limited(&s, back, sizeof(back), &length, &packets, OBEX_MIN_PACKET);
	CHECK_INT(n, sizeof(big));
	CHECK_INT(length, sizeof(big));
	CHECK(packets > 3);
	CHECK(!memcmp(back, big, sizeof(big)));
	/* From an offset (S75: any offset), and past the end: empty. */
	{
		uint8_t off[6] = {0x37, 4, 0, 0, 0x10, 0x00};
		begin(OBEX_OP_GET | OBEX_FINAL);
		name_hdr("big.bin");
		obex_build_hdr(&rb, OBEX_HDR_APP_PARAMS, off, 6);
		finish();
		n = get_all(&s, back, sizeof(back), &length, &packets);
		CHECK_INT(n, sizeof(big) - 4096);
		CHECK_INT(length, sizeof(big) - 4096);
		CHECK(!memcmp(back, big + 4096, n));
		off[4] = 0xA0;
		begin(OBEX_OP_GET | OBEX_FINAL);
		name_hdr("big.bin");
		obex_build_hdr(&rb, OBEX_HDR_APP_PARAMS, off, 6);
		finish();
		n = get_all(&s, back, sizeof(back), &length, &packets);
		CHECK_INT(n, 0);
		CHECK_INT(packets, 1);
	}
	/* A small file is one SUCCESS packet with LENGTH and END-OF-BODY. */
	CHECK_INT(put_file(&s, "a.txt", (const uint8_t *)"hello", 5, 100), OBEX_RSP_SUCCESS);
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("a.txt");
	finish();
	n = call(&s);
	CHECK_INT(n, 16);
	CHECK(!memcmp(rsp, "\xA0\x00\x10\xC3\x00\x00\x00\x05\x49\x00\x08hello", 16));
	/* A PUT replaces the file; an empty END-OF-BODY makes an empty file. */
	CHECK_INT(put_file(&s, "a.txt", (const uint8_t *)"XY", 2, 100), OBEX_RSP_SUCCESS);
	snprintf(path, sizeof(path), "%s/Misc/a.txt", data_dir);
	CHECK(stat(path, &st) == 0 && st.st_size == 2);
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr("e.bin");
	obex_build_hdr(&rb, OBEX_HDR_END_BODY, NULL, 0);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	/* Errors: missing file, a folder, a bad name, PUT without NAME, an unknown TYPE. */
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("zzz.txt");
	finish();
	CHECK_INT(code(&s), OBEX_RSP_NOT_FOUND);
	CHECK_INT(setpath(&s, 0, "sub"), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 1, NULL), OBEX_RSP_SUCCESS);
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("sub");
	finish();
	CHECK_INT(code(&s), OBEX_RSP_FORBIDDEN);
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr("a:b.txt");
	obex_build_hdr(&rb, OBEX_HDR_END_BODY, "u", 1);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_NOT_FOUND);
	begin(OBEX_OP_PUT | OBEX_FINAL);
	obex_build_hdr(&rb, OBEX_HDR_END_BODY, "abc", 3);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_FORBIDDEN);
	begin(OBEX_OP_GET | OBEX_FINAL);
	obex_build_hdr(&rb, OBEX_HDR_TYPE, "x-obex/capability", 18);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_FORBIDDEN);
	begin(OBEX_OP_GET | OBEX_FINAL);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);

	/* Names the XML must escape, and non-ASCII ones. */
	CHECK_INT(put_file(&s, "a&b<c>\"d'.txt", (const uint8_t *)"u", 1, 100), OBEX_RSP_SUCCESS);
	CHECK_INT(put_file(&s, "\xD0\x9F\xD1\x80\xD0\xB8 \xC3\xBC.txt", (const uint8_t *)"u", 1, 100), OBEX_RSP_SUCCESS);
	l = list(&s);
	CHECK(strstr(l, "<file name=\"a&amp;b&lt;c&gt;&quot;d&apos;.txt\" size=\"1\" modified=\"") != NULL);
	CHECK(strstr(l, "<file name=\"\xD0\x9F\xD1\x80\xD0\xB8 \xC3\xBC.txt\" size=\"1\"") != NULL);
	CHECK(strstr(l, "<file name=\"big.bin\" size=\"20000\" modified=\"") != NULL);
	CHECK(strstr(l, "user-perm=\"RWD\" group-perm=\"\" />\r\n") != NULL);
	CHECK(strstr(l, "<folder name=\"sub\" modified=\"") != NULL);
	/* Times are the phone's local time. */
	snprintf(path, sizeof(path), "%s/Misc/big.bin", data_dir);
	CHECK(!utimensat(AT_FDCWD, path, (const struct timespec[]){{.tv_sec = 1766700000}, {.tv_sec = 1766700000}}, 0));
	CHECK(strstr(list(&s), "<file name=\"big.bin\" size=\"20000\" modified=\"20251225T220000\"") != NULL);
	s.cfg.ops.local_time = local_time;
	CHECK(strstr(list(&s), "<file name=\"big.bin\" size=\"20000\" modified=\"20251226T010000\"") != NULL);
	CHECK(!utimensat(AT_FDCWD, path, (const struct timespec[]){{.tv_sec = 1766872800}, {.tv_sec = 1766872800}}, 0));
	CHECK(strstr(list(&s), "<file name=\"big.bin\" size=\"20000\" modified=\"20251228T020000\"") != NULL);
	s.cfg.ops.local_time = NULL;

	/* Delete: a missing file, a folder with something in it, an empty folder. */
	CHECK_INT(delete(&s, "nosuch"), OBEX_RSP_NOT_FOUND);
	CHECK_INT(setpath(&s, 2, "sub"), OBEX_RSP_SUCCESS);
	CHECK_INT(put_file(&s, "x", (const uint8_t *)"1", 1, 100), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 3, NULL), OBEX_RSP_SUCCESS);
	CHECK_INT(delete(&s, "sub"), OBEX_RSP_PRECONDITION);
	CHECK_INT(setpath(&s, 2, "sub"), OBEX_RSP_SUCCESS);
	CHECK_INT(delete(&s, "x"), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 3, NULL), OBEX_RSP_SUCCESS);
	CHECK_INT(delete(&s, "sub"), OBEX_RSP_SUCCESS);

	/* Move and copy: absolute paths only; onto an existing name is Forbidden. */
	CHECK_INT(move(&s, "move", "big.bin", "big2.bin"), OBEX_RSP_NOT_FOUND);
	CHECK_INT(move(&s, "move", "/Data/Misc/big.bin", "/Data/Misc/big2.bin"), OBEX_RSP_SUCCESS);
	CHECK_INT(move(&s, "copy", "/Data/Misc/big2.bin", "/Data/big3.bin"), OBEX_RSP_SUCCESS);
	CHECK_INT(move(&s, "move", "/Data/big3.bin", "/Data/Misc/big2.bin"), OBEX_RSP_FORBIDDEN);
	CHECK_INT(move(&s, "move", "/Data/Misc/nosuch", "/Data/Misc/nosuch2"), OBEX_RSP_NOT_FOUND);
	/* To the other volume: the original goes only once the copy is stored. */
	two_volumes = sync_fails = 1;
	CHECK(move(&s, "move", "/Data/big3.bin", "/MMCard/big3.bin") != OBEX_RSP_SUCCESS);
	snprintf(path, sizeof(path), "%s/big3.bin", data_dir);
	CHECK(stat(path, &st) == 0 && st.st_size == sizeof(big));
	snprintf(path, sizeof(path), "%s/big3.bin", card_dir);
	CHECK(stat(path, &st) != 0);
	sync_fails = 0;
	CHECK_INT(move(&s, "move", "/Data/big3.bin", "/MMCard/big3.bin"), OBEX_RSP_SUCCESS);
	two_volumes = 0;
	CHECK_INT(move(&s, "move", "/Data/Misc/../x", "/Data/y"), OBEX_RSP_NOT_FOUND);
	CHECK_INT(move(&s, "frob", "/Data/Misc/a.txt", "/Data/y"), OBEX_RSP_NOT_IMPLEMENTED);
	snprintf(path, sizeof(path), "%s/big3.bin", card_dir);
	CHECK(stat(path, &st) == 0 && st.st_size == sizeof(big));
	/* The card's files have group-perm R, as on the stock firmware. */
	CHECK_INT(setpath(&s, 2, ""), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 2, "MMCard"), OBEX_RSP_SUCCESS);
	CHECK(strstr(list(&s), "<file name=\"big3.bin\" size=\"20000\" modified=\"") != NULL);
	CHECK(strstr(listing, "user-perm=\"RWD\" group-perm=\"R\" />") != NULL);
	s.cfg.read_only = 1;
	CHECK(strstr(list(&s), "user-perm=\"R\" group-perm=\"\" />") != NULL);
	s.cfg.read_only = 0;

	/* ABORT in a GET: the next request starts afresh. */
	CHECK_INT(setpath(&s, 2, ""), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 2, "Data"), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 2, "Misc"), OBEX_RSP_SUCCESS);
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("big2.bin");
	finish();
	CHECK_INT(code(&s), OBEX_RSP_CONTINUE);
	begin(OBEX_OP_ABORT);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	CHECK_INT(s.xfer, OBEX_XFER_NONE);
	/* ABORT in a PUT keeps what was written, as the stock firmware does. */
	begin(OBEX_OP_PUT);
	name_hdr("half.bin");
	finish();
	CHECK_INT(code(&s), OBEX_RSP_CONTINUE);
	begin(OBEX_OP_ABORT);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	snprintf(path, sizeof(path), "%s/Misc/half.bin", data_dir);
	CHECK(stat(path, &st) == 0);

	/* The attributes parameter: done, or an error, never a wrong success. */
	static const struct {
		const char *perm;
		uint8_t want;
		int writable;
	} attr[] = {{"\"RWD\"\"R\"", OBEX_RSP_SUCCESS, 1}, {"\"RD\"\"\"", OBEX_RSP_SUCCESS, 0},
	            {"\"RWD\"", OBEX_RSP_SUCCESS, 1}, {"\"WD\"\"R\"", OBEX_RSP_NOT_FOUND, 1},
	            {"\"RW\"\"R\"", OBEX_RSP_NOT_FOUND, 1}, {"RWD", OBEX_RSP_NOT_FOUND, 1}};
	for (unsigned i = 0; i < sizeof(attr) / sizeof(attr[0]); i++) {
		uint8_t tlv[16] = {0x38, (uint8_t)strlen(attr[i].perm)};
		memcpy(tlv + 2, attr[i].perm, tlv[1]);
		begin(OBEX_OP_PUT | OBEX_FINAL);
		name_hdr("half.bin");
		obex_build_hdr(&rb, OBEX_HDR_APP_PARAMS, tlv, 2u + tlv[1]);
		finish();
		CHECK_INT(code(&s), attr[i].want);
		CHECK(stat(path, &st) == 0 && !!(st.st_mode & S_IWUSR) == attr[i].writable);
	}
	/* A file system that ignores chmod(). */
	chmod_ignored = 1;
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr("half.bin");
	obex_build_hdr(&rb, OBEX_HDR_APP_PARAMS, "\x38\x04\"RD\"", 6);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_NOT_FOUND);
	chmod_ignored = 0;
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr("nothing.bin");
	obex_build_hdr(&rb, OBEX_HDR_APP_PARAMS, "\x38\x05\"RWD\"", 7);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_NOT_FOUND);

	/* Only a plain request deletes: none with a parameter, served or not, whole or cut short. */
	static const struct {
		const char *params;
		uint8_t len;
	} odd[] = {{"\x37\x04\0\0\0\0", 6}, {"\x39\x04\0\0\0\x10", 6}, {"\x32\x01\x02", 3},
	           {"\x31\x00", 2}, {"\x35\x02\0a", 4}, {"\x99\x01\x01", 3}, {"\x34\x04mo", 4},
	           {"\x38\x05\"R", 4}, {"\x37", 1}, {"", 0}};
	for (unsigned i = 0; i < 2 * sizeof(odd) / sizeof(odd[0]); i++) {
		const char *params = odd[i / 2].params;
		begin(OBEX_OP_PUT | OBEX_FINAL);
		name_hdr("half.bin");
		obex_build_hdr(&rb, OBEX_HDR_APP_PARAMS, params, odd[i / 2].len);
		if (i % 2)
			obex_build_hdr(&rb, OBEX_HDR_END_BODY, "new", 3);
		finish();
		CHECK_INT(code(&s), OBEX_RSP_NOT_FOUND);
		CHECK(stat(path, &st) == 0 && st.st_size == 0);
	}
	/* A move while a file is open is a move, not that file's end. */
	begin(OBEX_OP_PUT);
	name_hdr("open.bin");
	obex_build_hdr(&rb, OBEX_HDR_BODY, "part", 4);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_CONTINUE);
	CHECK_INT(move(&s, "move", "/Data/Misc/open.bin", "/Data/Misc/open2.bin"), OBEX_RSP_SUCCESS);
	CHECK_INT(delete(&s, "open.bin"), OBEX_RSP_NOT_FOUND);
	CHECK_INT(delete(&s, "open2.bin"), OBEX_RSP_SUCCESS);
	/* Nor one that says there is content, or that isn't about a file. */
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr("half.bin");
	obex_build_hdr_u32(&rb, OBEX_HDR_LENGTH, 5);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_BAD_REQUEST);
	for (int body = 0; body < 2; body++) {
		begin(OBEX_OP_PUT | OBEX_FINAL);
		name_hdr("half.bin");
		obex_build_hdr(&rb, OBEX_HDR_TYPE, "x-obex/object-profile", 22);
		if (body)
			obex_build_hdr(&rb, OBEX_HDR_END_BODY, "new", 3);
		finish();
		CHECK_INT(code(&s), OBEX_RSP_FORBIDDEN);
	}
	CHECK(stat(path, &st) == 0 && st.st_size == 0);

	/* A checksum over the first bytes of a file, CRC-16/X.25, as the stock answers it. */
	CHECK_INT(put_file(&s, "crc.txt", (const uint8_t *)"123456789", 9, 100), OBEX_RSP_SUCCESS);
	const struct {
		const char *name, *params;
		uint8_t len, want;
		uint16_t crc;
	} sum[] = {{"crc.txt", "\x39\x04\0\0\0\x09", 6, OBEX_RSP_SUCCESS, 0x906E},
	           {"crc.txt", "\x39\x04\0\x01\0\0", 6, OBEX_RSP_SUCCESS, 0x906E},
	           {"crc.txt", "\x39\x04\0\0\0\x01", 6, OBEX_RSP_SUCCESS, 0xD072},
	           {"crc.txt", "\x39\x04\0\0\0\0", 6, OBEX_RSP_SUCCESS, 0},
	           {"big2.bin", "\x39\x04\0\0\x4E\x20", 6, OBEX_RSP_SUCCESS, bfb_crc(big, sizeof(big))},
	           {"nothing.bin", "\x39\x04\0\0\0\x09", 6, OBEX_RSP_NOT_FOUND, 0},
	           {"crc.txt", "\x39\x02\0\x09", 4, OBEX_RSP_BAD_REQUEST, 0}};
	for (unsigned i = 0; i < sizeof(sum) / sizeof(sum[0]); i++) {
		begin(OBEX_OP_GET | OBEX_FINAL);
		name_hdr(sum[i].name);
		obex_build_hdr(&rb, OBEX_HDR_APP_PARAMS, sum[i].params, sum[i].len);
		finish();
		n = call(&s);
		CHECK_INT(rsp[0], sum[i].want);
		const uint8_t want[] = {0x4C, 0, 7, 0x39, 2, (uint8_t)(sum[i].crc >> 8), (uint8_t)sum[i].crc};
		CHECK(rsp[0] != OBEX_RSP_SUCCESS || (n == 10 && !memcmp(rsp + 3, want, sizeof(want))));
	}
	CHECK_INT(s.xfer, OBEX_XFER_NONE);
	CHECK_INT(delete(&s, "crc.txt"), OBEX_RSP_SUCCESS);

	/* Folder browsing: an ABORT, a DISCONNECT and a dropped cable in a PUT leave nothing. */
	for (int end = 0; end < 3; end++) {
		connect_to(folder_browsing, 0x4006);
		CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
		CHECK_INT(setpath(&s, 2, "Data"), OBEX_RSP_SUCCESS);
		CHECK_INT(setpath(&s, 2, "Misc"), OBEX_RSP_SUCCESS);
		begin(OBEX_OP_PUT);
		name_hdr("cut.bin");
		obex_build_hdr(&rb, OBEX_HDR_BODY, "part", 4);
		finish();
		CHECK_INT(code(&s), OBEX_RSP_CONTINUE);
		snprintf(path, sizeof(path), "%s/Misc/cut.bin", data_dir);
		CHECK(stat(path, &st) == 0);
		if (end == 2) {
			obex_server_reset(&s);
		} else {
			begin(end ? OBEX_OP_DISCONNECT : OBEX_OP_ABORT);
			finish();
			CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
		}
		CHECK(stat(path, &st) != 0);
	}

	/* A small peer: every response fits its 255 bytes. */
	connect_flexmem(100);
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	CHECK_INT(s.peer_max, 255);
	CHECK_INT(setpath(&s, 2, "Data"), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 2, "Misc"), OBEX_RSP_SUCCESS);
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("big2.bin");
	finish();
	packets = 0;
	while ((n = call(&s)) >= 3 && rsp[0] == OBEX_RSP_CONTINUE && packets < 200) {
		CHECK(n <= 255);
		packets++;
		begin(OBEX_OP_GET | OBEX_FINAL);
		finish();
	}
	CHECK_INT(rsp[0], OBEX_RSP_SUCCESS);
	CHECK_INT(packets, 81); /* 20000 bytes, 244 a packet: 81 and the last */
	obex_server_free(&s);
}

/* --- failures: what obexd keeps and prints (doc/obex.md, "When a request fails") --------------- */

static struct {
	int calls;
	char op[16], path[400];
	int err;
	uint8_t rsp;
} failed;

static void on_failed(void *ctx, const char *op, const char *path, int err, uint8_t answer) {
	(void)ctx;
	failed.calls++;
	snprintf(failed.op, sizeof(failed.op), "%s", op);
	snprintf(failed.path, sizeof(failed.path), "%s", path);
	failed.err = err;
	failed.rsp = answer;
}

static int dev_space(void *ctx, const char *path, uint64_t *total, uint64_t *avail) {
	if (!strcmp(path, "/dev")) {
		*total = *avail = 1;
		return 0;
	}
	return space(ctx, path, total, avail);
}

static void test_server_failures(void) {
	const struct obex_root froots[] = {
	        {"Data", data_dir, "W", ""},
	        {"MMCard", card_dir, "RW", "R"},
	        {"Dev", "/dev", "W", ""},
	};
	struct obex_server_config cfg = server_cfg(0x200B);
	struct obex_server s;
	char path[400];

	cfg.roots = froots;
	cfg.nroots = 3;
	cfg.ops.space = dev_space;
	cfg.ops.failed = on_failed;
	obex_server_init(&s, &cfg);

	/* ENOMEM from writing a file is the volume's room (sieffs reports an MTD without room as ENOMEM);
	   elsewhere it is the server's own. */
	CHECK_INT(obex_errno_rsp(ENOMEM, 1), OBEX_RSP_DATABASE_FULL);
	CHECK_INT(obex_errno_rsp(ENOMEM, 0), OBEX_RSP_INTERNAL);
	CHECK_INT(obex_errno_rsp(ENOSPC, 0), OBEX_RSP_DATABASE_FULL);
	CHECK_INT(obex_errno_rsp(EIO, 1), OBEX_RSP_INTERNAL);
	CHECK_INT(obex_errno_rsp(EROFS, 1), OBEX_RSP_FORBIDDEN);
	CHECK_INT(obex_errno_rsp(0, 0), OBEX_RSP_INTERNAL);
	CHECK_STR(obex_rsp_name(OBEX_RSP_INTERNAL), "Internal Server Error");
	CHECK_STR(obex_rsp_name(OBEX_RSP_DATABASE_FULL & 0x7F), "Database Full");
	CHECK_STR(obex_rsp_name(0x7E), "Unknown");

	connect_flexmem(0x4006);
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 2, "Data"), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 0, "Full"), OBEX_RSP_SUCCESS);
	CHECK_INT(put_file(&s, "a.txt", (const uint8_t *)"a", 1, 1), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 1, NULL), OBEX_RSP_SUCCESS);
	/* Outcomes a client expects are not failures: a missing file, a missing folder. */
	CHECK_INT(delete(&s, "missing"), OBEX_RSP_NOT_FOUND);
	CHECK_INT(setpath(&s, 2, "missing"), OBEX_RSP_NOT_FOUND);
	CHECK_INT(failed.calls, 0);
	CHECK_INT(delete(&s, "Full"), OBEX_RSP_PRECONDITION);
	CHECK_INT(failed.calls, 1);
	CHECK_STR(failed.op, "DELETE");
	snprintf(path, sizeof(path), "%s/Full", data_dir);
	CHECK_STR(failed.path, path);
	CHECK_INT(failed.err, ENOTEMPTY);
	CHECK_INT(failed.rsp, OBEX_RSP_PRECONDITION);

	/* A PUT whose LENGTH is more than the volume has free (6313788 bytes) is refused before the
	   file is made; one that fits goes ahead. */
	begin(OBEX_OP_PUT);
	name_hdr("toobig.bin");
	obex_build_hdr_u32(&rb, OBEX_HDR_LENGTH, 6313789);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_DATABASE_FULL);
	CHECK_STR(failed.op, "PUT");
	snprintf(path, sizeof(path), "%s/toobig.bin", data_dir);
	CHECK_STR(failed.path, path);
	CHECK_INT(failed.err, ENOSPC);
	CHECK_INT(access(path, F_OK), -1);
	CHECK_INT(s.xfer, OBEX_XFER_NONE);
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr("fits.bin");
	obex_build_hdr_u32(&rb, OBEX_HDR_LENGTH, 2);
	obex_build_hdr(&rb, OBEX_HDR_END_BODY, (const uint8_t *)"ok", 2);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	CHECK_INT(delete(&s, "fits.bin"), OBEX_RSP_SUCCESS);

	uint8_t back[16];
	uint32_t length;
	int packets;
	/* A BODY and END-OF-BODY in the same PUT must both reach the file. */
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr("parts.bin");
	obex_build_hdr_u32(&rb, OBEX_HDR_LENGTH, 5);
	obex_build_hdr(&rb, OBEX_HDR_BODY, (const uint8_t *)"he", 2);
	obex_build_hdr(&rb, OBEX_HDR_END_BODY, (const uint8_t *)"llo", 3);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("parts.bin");
	finish();
	CHECK_INT(get_all(&s, back, sizeof(back), &length, &packets), 5);
	CHECK(!memcmp(back, "hello", 5));
	/* Reject a bad first packet before truncating a file already on disk. */
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr("parts.bin");
	obex_build_hdr_u32(&rb, OBEX_HDR_LENGTH, 6);
	obex_build_hdr(&rb, OBEX_HDR_END_BODY, (const uint8_t *)"oops", 4);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_BAD_REQUEST);
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("parts.bin");
	finish();
	CHECK_INT(get_all(&s, back, sizeof(back), &length, &packets), 5);
	CHECK(!memcmp(back, "hello", 5));
	CHECK_INT(delete(&s, "parts.bin"), OBEX_RSP_SUCCESS);

	/* A later LENGTH covers all packets, including earlier bodies. */
	begin(OBEX_OP_PUT);
	name_hdr("late.bin");
	obex_build_hdr(&rb, OBEX_HDR_BODY, (const uint8_t *)"ab", 2);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_CONTINUE);
	begin(OBEX_OP_PUT | OBEX_FINAL);
	obex_build_hdr_u32(&rb, OBEX_HDR_LENGTH, 2);
	obex_build_hdr(&rb, OBEX_HDR_END_BODY, NULL, 0);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	CHECK_INT(delete(&s, "late.bin"), OBEX_RSP_SUCCESS);

	/* A short final packet or an overrun must not acknowledge or keep a partial file. */
	for (int size = 3; size <= 5; size += 2) {
		begin(OBEX_OP_PUT);
		name_hdr("partial.bin");
		obex_build_hdr_u32(&rb, OBEX_HDR_LENGTH, (uint32_t)size);
		obex_build_hdr(&rb, OBEX_HDR_BODY, (const uint8_t *)"ab", 2);
		finish();
		CHECK_INT(code(&s), OBEX_RSP_CONTINUE);
		begin(OBEX_OP_PUT | OBEX_FINAL);
		obex_build_hdr(&rb, OBEX_HDR_END_BODY, (const uint8_t *)"cd", 2);
		finish();
		CHECK_INT(code(&s), OBEX_RSP_BAD_REQUEST);
		CHECK_INT(s.xfer, OBEX_XFER_NONE);
		snprintf(path, sizeof(path), "%s/partial.bin", data_dir);
		CHECK_INT(access(path, F_OK), -1);
	}

	/* A PUT whose write fails: /dev/full gives ENOSPC. */
	if (access("/dev/full", W_OK) == 0) {
		static uint8_t body[3000];
		CHECK_INT(setpath(&s, 2, ""), OBEX_RSP_SUCCESS);
		CHECK_INT(setpath(&s, 2, "Dev"), OBEX_RSP_SUCCESS);
		CHECK_INT(put_file(&s, "full", body, sizeof(body), 1000), OBEX_RSP_DATABASE_FULL);
		CHECK_STR(failed.op, "PUT");
		CHECK_STR(failed.path, "/dev/full");
		CHECK_INT(failed.err, ENOSPC);
		CHECK_INT(failed.rsp, OBEX_RSP_DATABASE_FULL);
		CHECK_INT(s.xfer, OBEX_XFER_NONE);
	}

	/* A PUT whose write fails part-way leaves no file: the file size limit refuses the second
	   packet with EFBIG. */
	{
		static uint8_t body[3000];
		struct rlimit old, lim;
		CHECK_INT(setpath(&s, 2, ""), OBEX_RSP_SUCCESS);
		CHECK_INT(setpath(&s, 2, "Data"), OBEX_RSP_SUCCESS);
		signal(SIGXFSZ, SIG_IGN);
		CHECK_INT(getrlimit(RLIMIT_FSIZE, &old), 0);
		lim = old;
		lim.rlim_cur = 1000;
		CHECK_INT(setrlimit(RLIMIT_FSIZE, &lim), 0);
		uint8_t got = put_file(&s, "cut.bin", body, sizeof(body), 1000);
		CHECK_INT(setrlimit(RLIMIT_FSIZE, &old), 0);
		CHECK(got != OBEX_RSP_SUCCESS && got != OBEX_RSP_CONTINUE);
		CHECK_STR(failed.op, "PUT");
		CHECK_INT(failed.err, EFBIG);
		snprintf(path, sizeof(path), "%s/cut.bin", data_dir);
		CHECK_INT(access(path, F_OK), -1);
		CHECK_INT(s.xfer, OBEX_XFER_NONE);
	}
	obex_server_free(&s);
}

/* Random and truncated requests: answered, never a crash. */
static void test_server_fuzz(void) {
	struct obex_server s;
	struct obex_server_config cfg = server_cfg(600);
	static const uint8_t ops[] = {0x80, 0x81, 0x02, 0x82, 0x03, 0x83, 0x85, 0xFF, 0x86, 0x00};
	uint32_t seed = 12345;

	obex_server_init(&s, &cfg);
	connect_flexmem(0x4006);
	code(&s);
	for (int round = 0; round < 20000; round++) {
		size_t n;
		seed = seed * 1103515245 + 12345;
		n = 3 + (seed >> 16) % 80;
		req[0] = ops[(seed >> 8) % sizeof(ops)];
		for (size_t i = 3; i < n; i++) {
			seed = seed * 1103515245 + 12345;
			/* Mostly header ids and lengths that almost fit. */
			uint8_t r = (uint8_t)(seed >> 16);
			req[i] = i % 5 == 3 ? (uint8_t[]){0x01, 0x42, 0x48, 0x49, 0x4C, 0xC3, 0xCB, r}[r % 8] : r % 3 ? (uint8_t)(r % 12) : r;
		}
		req[1] = (uint8_t)(n >> 8);
		req[2] = (uint8_t)n;
		if (round % 7 == 0)
			req[2] ^= 1; /* a length that does not match */
		size_t len = obex_server_request(&s, req, n, rsp, cfg.max_packet);
		CHECK(len >= 3 && len <= cfg.max_packet);
		if (round % 50 == 0) {
			setpath(&s, 2, "");
			setpath(&s, 2, "Data");
		}
	}
	/* Truncated versions of real requests. */
	connect_flexmem(0x4006);
	for (size_t cut = 0; cut <= req_len; cut++)
		CHECK(obex_server_request(&s, req, cut, rsp, cfg.max_packet) >= 3);
	obex_server_free(&s);
}

/* --- link --------------------------------------------------------------------------------------- */

static uint8_t port[200000];
static size_t port_len;
static int data_mode;

static void port_write(void *ctx, const uint8_t *p, size_t n) {
	(void)ctx;
	CHECK(port_len + n <= sizeof(port));
	if (port_len + n <= sizeof(port)) {
		memcpy(port + port_len, p, n);
		port_len += n;
	}
}

static void port_mode(void *ctx, int on) {
	(void)ctx;
	data_mode = on;
}

/* The speed the link last switched the port to (0: none since reset) and how much had been
   written to the port by then. */
static uint32_t port_baud;
static size_t port_len_at_switch;

static void port_speed(void *ctx, uint32_t baud) {
	(void)ctx;
	port_baud = baud;
	port_len_at_switch = port_len;
}

/* What the stock NewSGold firmware lists for AT+IPR=?, without the 0 (doc/hw/usart-speed.md). */
static const uint32_t speeds[] = {1200,   2400,   4800,   9600,   19200,  38400,
                                  57600,  115200, 200000, 230400, 400000, 460800,
                                  526600, 614400, 737300, 812500, 921600};

static const char *feed(struct obex_link *l, const void *p, size_t n, uint32_t now) {
	static char got[OBEX_LINE_MAX + 1];
	const char *line;
	size_t used = 0;
	got[0] = 0;
	while (used < n) {
		used += obex_link_input(l, (const uint8_t *)p + used, n - used, now, &line);
		if (line)
			snprintf(got, sizeof(got), "%s", line);
	}
	return got;
}

static const char *feeds(struct obex_link *l, const char *s, uint32_t now) {
	return feed(l, s, strlen(s), now);
}

static int port_is_n(const char *expect, size_t n) {
	int ok = port_len == n && !memcmp(port, expect, n);
	if (!ok)
		fprintf(stderr, "port: \"%.*s\" (%zu bytes), expected %zu bytes\n", (int)port_len, port, port_len, n);
	port_len = 0;
	return ok;
}

#define port_is(lit) port_is_n(lit, sizeof(lit) - 1)

static void link_init(struct obex_link *l, struct obex_server *s) {
	struct obex_server_config cfg = server_cfg(0x200B);
	struct obex_link_config lc = {
	        .ident = {"SIEMENS", "EL71", "FW89", NULL},
	        .server = s,
	        .ops = {.write = port_write, .data_mode = port_mode, .speed = port_speed},
	        .baud = 115200,
	        .speeds = speeds,
	        .nspeeds = sizeof(speeds) / sizeof(speeds[0]),
	};
	obex_server_init(s, &cfg);
	port_baud = 0;
	CHECK_INT(obex_link_init(l, &lc), 0);
	port_len = 0;
	data_mode = 0;
}

/* The response packets in port[], one after another. */
static int port_packet(size_t *off, uint8_t *code_out, size_t *len) {
	if (*off + 3 > port_len)
		return 0;
	*code_out = port[*off];
	*len = obex_packet_length(port + *off, port_len - *off);
	if (*len < 3 || *off + *len > port_len)
		return 0;
	*off += *len;
	return 1;
}

static void test_link_at(void) {
	struct obex_server s;
	struct obex_link l;

	link_init(&l, &s);
	/* As the stock EL71 answers, echo included. */
	CHECK_STR(feeds(&l, "AT\r", 0), "");
	CHECK(port_is("AT\r\r\nOK\r\n"));
	CHECK_STR(feeds(&l, "AT+CGMI;+CGMM\r", 0), "");
	CHECK(port_is("AT+CGMI;+CGMM\r\r\nSIEMENS\r\n\r\nEL71\r\n\r\nOK\r\n"));
	CHECK_STR(feeds(&l, "AT+FOO\r", 0), "");
	CHECK(port_is("AT+FOO\r\r\nERROR\r\n"));
	CHECK_STR(feeds(&l, "AT^SQWE?\r", 0), "");
	CHECK(port_is("AT^SQWE?\r\r\n^SQWE: 2\r\n\r\nOK\r\n"));
	feeds(&l, "AT^SQWE=?\r", 0);
	CHECK(port_is("AT^SQWE=?\r\r\n^SQWE: (0-3,5)\r\n\r\nOK\r\n"));
	feeds(&l, "AT^SBFB=?\r", 0);
	CHECK(port_is("AT^SBFB=?\r\r\n^SBFB: (0-3,5)\r\n\r\nOK\r\n"));
	feeds(&l, "AT^SIFS\r", 0);
	CHECK(port_is("AT^SIFS\r\r\n^SIFS: WIRE\r\n\r\nOK\r\n"));
	feeds(&l, "AT+CGSN\r", 0);
	CHECK(port_is("AT+CGSN\r\r\nERROR\r\n"));
	/* obexftp's probe: the binary bytes in front are not echoed. */
	feed(&l, "\xFF\x00\x08\xCB" "ATZ\r", 8, 0);
	CHECK(port_is("ATZ\r\r\nOK\r\n"));
	/* Backspace edits the line. */
	feeds(&l, "A\bAT\r", 0);
	CHECK(port_is("A\b \bAT\r\r\nOK\r\n"));
	/* node-sie-serial's handshake: echo off, then no echo. */
	feeds(&l, "ATQ0 V1 E0\r", 0);
	CHECK(port_is("ATQ0 V1 E0\r\r\nOK\r\n"));
	feeds(&l, "AT+CGMM\r", 0);
	CHECK(port_is("\r\nEL71\r\n\r\nOK\r\n"));
	feeds(&l, "ATV0\r", 0);
	CHECK(port_is("0\r"));
	feeds(&l, "AT+FOO\r", 0);
	CHECK(port_is("4\r"));
	feeds(&l, "ATZ\r", 0);
	CHECK(port_is("\r\nOK\r\n"));
	feeds(&l, "AT\r", 0);
	CHECK(port_is("AT\r\r\nOK\r\n"));
	/* The console's lines: handed back, with a line feed after the echo; CR LF is one end. */
	CHECK_STR(feeds(&l, "fw89 fs ls /data\r\n", 0), "fw89 fs ls /data");
	CHECK(port_is("fw89 fs ls /data\r\n"));
	CHECK_STR(feeds(&l, "data-test\n", 0), "data-test");
	port_len = 0;
	CHECK_STR(feeds(&l, "   \r", 0), "");
	port_len = 0;
	/* Ctrl-C drops the line; the up arrow brings back the last line, the down arrow clears it;
	   other escape sequences are skipped. */
	CHECK_STR(feeds(&l, "ls\x03", 0), "");
	CHECK(port_is("ls^C\r\n"));
	CHECK_STR(feeds(&l, "x\x1b[A\r", 0), "data-test");
	CHECK(port_is("x\b \bdata-test\r\n"));
	CHECK_STR(feeds(&l, "ab\x1b[B\x1b[1;5Cc\x1bOD\r", 0), "c");
	CHECK(port_is("ab\b \b\b \bc\r\n"));
	/* "+++" left over in front of an AT command, as after an escape the phone missed. */
	feeds(&l, "+++AT\r", 0);
	CHECK(port_is("+++AT\r\r\nOK\r\n"));
	/* Two lines in one input: the first non-AT line stops it, the rest comes next. */
	{
		const char *two = "help\rAT\r";
		const char *line;
		size_t used = obex_link_input(&l, (const uint8_t *)two, strlen(two), 0, &line);
		CHECK_INT(used, 5);
		CHECK(line && !strcmp(line, "help"));
		used = obex_link_input(&l, (const uint8_t *)two + used, strlen(two) - used, 0, &line);
		CHECK(!line);
		port_len = 0;
	}
	/* A line longer than the buffer is dropped, not cut. */
	{
		char lng[600];
		memset(lng, 'x', sizeof(lng));
		lng[sizeof(lng) - 1] = '\r';
		CHECK_STR(feed(&l, lng, sizeof(lng), 0), "");
		port_len = 0;
	}
	/* The console must be quiet before the A is echoed, even on a split read. */
	{
#define COMING(s) obex_link_at_coming(&l, (const uint8_t *)(s), sizeof(s) - 1)
		CHECK_INT(COMING("AT\r"), OBEX_AT_COMMAND);
		CHECK_INT(COMING("\xFF\x00\x08\xCB" "ATZ\r"), OBEX_AT_COMMAND);
		CHECK_INT(COMING("+++at"), OBEX_AT_COMMAND);
		CHECK_INT(COMING("A"), OBEX_AT_PREFIX);
		CHECK_INT(COMING("+++a"), OBEX_AT_PREFIX);
		CHECK_INT(COMING("A\r"), OBEX_AT_NONE);
		CHECK_INT(COMING("fw89 fs ls\r"), OBEX_AT_NONE);
		CHECK_INT(COMING("help\rAT\r"), OBEX_AT_NONE);
		CHECK_INT(COMING("AX\bT"), OBEX_AT_COMMAND);
		feeds(&l, "A", 0);
		CHECK_INT(COMING(""), OBEX_AT_NONE);
		CHECK_INT(COMING("T"), OBEX_AT_COMMAND);
		CHECK_INT(COMING("\b"), OBEX_AT_NONE);
		feeds(&l, "T\r", 0);
		CHECK(port_is("AT\r\r\nOK\r\n"));
		feeds(&l, "a", 0);
		CHECK_INT(COMING("p"), OBEX_AT_NONE);
		CHECK_STR(feeds(&l, "pps\r", 0), "apps");
		CHECK(port_is("apps\r\n"));
#undef COMING
	}
	CHECK_INT(l.mode, OBEX_LINK_AT);
	obex_link_free(&l);
	obex_server_free(&s);
}

static void test_link_raw(void) {
	struct obex_server s;
	struct obex_link l;
	uint8_t c;
	size_t off = 0, len;
	uint32_t t = 1000;

	link_init(&l, &s);
	feeds(&l, "AT^SQWE=3\r", t);
	CHECK(port_is("AT^SQWE=3\r\r\nOK\r\n"));
	CHECK_INT(l.mode, OBEX_LINK_RAW);
	CHECK_INT(data_mode, 1);
	/* CONNECT a byte at a time. */
	connect_flexmem(0x4006);
	for (size_t i = 0; i < req_len; i++)
		feed(&l, req + i, 1, t += 10);
	CHECK(port_packet(&off, &c, &len) && c == OBEX_RSP_SUCCESS && len == 0x1F);
	/* Noise before a packet: bytes that are no request opcode are skipped. */
	port_len = 0;
	off = 0;
	feed(&l, "AT\r\xFF\x00\x03", 6, t += 10);
	CHECK(port_packet(&off, &c, &len) && c == OBEX_RSP_SUCCESS);
	/* '+' as data: no silence before it. A SETPATH with a NAME of "+++". */
	port_len = 0;
	off = 0;
	begin(OBEX_OP_SETPATH);
	obex_build_u8(&rb, 2);
	obex_build_u8(&rb, 0);
	obex_build_hdr(&rb, OBEX_HDR_NAME, "\x00+\x00+\x00+\x00\x00", 8);
	finish();
	feed(&l, req, req_len, t += 10);
	CHECK(port_packet(&off, &c, &len) && c == OBEX_RSP_NOT_FOUND);
	/* "+++" after a second of silence but followed by more: data, the packet goes on. */
	port_len = 0;
	off = 0;
	feed(&l, "+++", 3, t += 2000);
	CHECK_INT(obex_link_poll(&l, t + 500), 500);
	feed(&l, "\x82", 1, t += 600); /* a packet that stops there, which a stall drops */
	CHECK_INT(l.mode, OBEX_LINK_RAW);
	CHECK(obex_link_poll(&l, t + 100) > 0);
	CHECK_INT(obex_link_poll(&l, t + 5000), -1);
	CHECK_INT(l.got, 0);
	/* DISCONNECT leaves the port in OBEX mode, as on the stock firmware. */
	feed(&l, "\x81\x00\x03", 3, t += 100);
	CHECK(port_packet(&off, &c, &len) && c == OBEX_RSP_SUCCESS);
	CHECK_INT(l.mode, OBEX_LINK_RAW);
	/* Without a session a console line takes the port back (the stock firmware waits for a
	   packet of 0x540D bytes instead): a client that left without "+++". */
	port_len = 0;
	feeds(&l, "AT\r", t += 100);
	CHECK_INT(l.mode, OBEX_LINK_AT);
	CHECK_INT(data_mode, 0);
	CHECK(port_is("AT\r\r\nOK\r\n"));
	/* In a session letters are data; "+++" between silences takes the port back. */
	feeds(&l, "AT^SQWE=3\r", t += 10);
	connect_flexmem(0x4006);
	feed(&l, req, req_len, t += 10);
	feeds(&l, "AT\r", t += 100);
	CHECK_INT(l.mode, OBEX_LINK_RAW);
	feed(&l, "+++", 3, t += 1200);
	CHECK_INT(obex_link_poll(&l, t + 999), 1);
	CHECK_INT(obex_link_poll(&l, t + 1000), -1);
	CHECK_INT(l.mode, OBEX_LINK_AT);
	CHECK_INT(data_mode, 0);
	port_len = 0;
	feeds(&l, "AT\r", t += 2000);
	CHECK(port_is("AT\r\r\nOK\r\n"));

	/* A packet longer than the buffer: read to its end and answered "too large". */
	feeds(&l, "AT^SQWE=3\r", t += 10);
	port_len = 0;
	{
		static uint8_t huge[0x3000];
		memset(huge, 0, sizeof(huge));
		huge[0] = 0x82;
		huge[1] = 0x30;
		huge[2] = 0x00;
		feed(&l, huge, sizeof(huge), t += 10);
		CHECK(port_is("\xCD\x00\x03"));
	}
	obex_link_free(&l);
	obex_server_free(&s);
}

/* Characters a cut or waking line adds between the answer to AT^SQWE=3 and the CONNECT. */
static void test_link_noise(void) {
	static const struct {
		const char *bytes;
		size_t n;
	} noise[] = {{"\x00", 1}, {"\x00\x00\x00", 3}, {"\x01", 1}, {"\x80", 1}, {"\x02\x81", 2},
	             {"\x83\x00", 2}, {"\x82\x7F\xFF", 3}, {"\x82\x20\x00\x95\x3C", 5}, {"\xFE\x07", 2}};
	struct obex_server s;
	struct obex_link l;
	uint32_t t = 1000;

	link_init(&l, &s);
	for (size_t i = 0; i < sizeof(noise) / sizeof(noise[0]); i++) {
		uint8_t c = 0;
		size_t off = 0, len = 0;

		feeds(&l, "AT^SQWE=3\r", t += 1000);
		feed(&l, noise[i].bytes, noise[i].n, t += 5);
		port_len = 0;
		connect_flexmem(0x4006);
		/* In two reads, the second held up: no pause of the client's. */
		feed(&l, req, 5, t += 300);
		feed(&l, req + 5, req_len - 5, t += 400);
		if (!port_packet(&off, &c, &len) || c != OBEX_RSP_SUCCESS || len != 0x1F) {
			fprintf(stderr, "CONNECT after noise %zu: %02x, %zu bytes\n", i, c, len);
			failures++;
		}
		/* In a session a stray 00 between requests costs nothing either. */
		port_len = off = 0;
		feed(&l, "\x00", 1, t += 10);
		feed(&l, "\x81\x00\x03", 3, t += 10);
		CHECK(port_packet(&off, &c, &len) && c == OBEX_RSP_SUCCESS);
		obex_link_unplugged(&l);
	}
	obex_link_free(&l);
	obex_server_free(&s);
}

#define IPR_LIST                                                                              \
	"+IPR: (0,1200,2400,4800,9600,19200,38400,57600,115200,200000,230400,400000,460800,526600," \
	"614400,737300,812500,921600)"

static void test_link_bfb(void) {
	struct obex_server s;
	struct obex_link l;
	struct bfb_frame_rx fr;
	struct bfb_packet_rx pr;
	uint8_t wire[4096], pkt[9000], ch, len;
	const uint8_t *payload;
	size_t n;
	uint32_t t = 100;
	int acks = 0, done = 0;

	link_init(&l, &s);
	feeds(&l, "AT^SBFB=1\r", t);
	CHECK(port_is("AT^SBFB=1\r\r\nOK\r\n"));
	CHECK_INT(l.mode, OBEX_LINK_BFB);
	/* The hello and the speed frames of siefs and SiMoCo. */
	feed(&l, "\x02\x01\x03\x14", 4, t);
	CHECK(port_is("\x02\x02\x00\x14\xAA"));
	/* The speed it runs at: acknowledged with the request repeated, as node-sie-serial checks. */
	feed(&l, "\x01\x0A\x0B\xC0" "115200" "\x0D\xD2\x2B", 13, t);
	CHECK(port_is("\x01\x0A\x0B\xCC" "115200" "\x0D\xD2\x2B"));
	CHECK_INT(port_baud, 0);
	/* A speed nobody offers: refused. */
	feed(&l, "\x01\x07\x06\xC0" "300" "\x01\x02\x03", 10, t);
	CHECK(port_is("\x01\x01\x00\xCF"));
	CHECK_INT(port_baud, 0);
	/* CONNECT in a data packet: acknowledged, answered in a packet of its own. */
	connect_flexmem(0x0806);
	n = bfb_encode_packet(BFB_PACKET_FIRST, 0, req, req_len, wire, sizeof(wire));
	feed(&l, wire, n, t);
	bfb_frame_rx_init(&fr);
	bfb_packet_rx_init(&pr, pkt, sizeof(pkt));
	for (size_t i = 0; i < port_len; i++)
		if (bfb_frame_rx_byte(&fr, port[i], &ch, &payload, &len) && ch == BFB_CH_DATA) {
			enum bfb_packet_result r = bfb_packet_rx_frame(&pr, payload, len);
			acks += r == BFB_PKT_ACK;
			if (r == BFB_PKT_DONE) {
				done++;
				CHECK_INT(pkt[0], BFB_PACKET_FIRST);
				CHECK_INT(pkt[5], OBEX_RSP_SUCCESS);
			}
		}
	CHECK_INT(acks, 1);
	CHECK_INT(done, 1);
	/* Unacknowledged: sent again after ack_ms, at most three times in all. */
	n = port_len;
	port_len = 0;
	CHECK_INT(obex_link_poll(&l, t), 1000);
	CHECK_INT(obex_link_poll(&l, t + 999), 1);
	CHECK_INT(obex_link_poll(&l, t + 1000), 1000);
	CHECK(port_len == n - 5);
	port_len = 0;
	obex_link_poll(&l, t + 2000);
	CHECK_INT(obex_link_poll(&l, t + 3000), -1);
	/* A request that took longer than ack_ms: the time runs from the first poll after its answer,
	   however late that comes. */
	port_len = 0;
	connect_flexmem(0x0806);
	n = bfb_encode_packet(BFB_PACKET_NEXT, 9, req, req_len, wire, sizeof(wire));
	feed(&l, wire, n, t);
	n = port_len;
	port_len = 0;
	CHECK_INT(obex_link_poll(&l, t + 5000), 1000);
	CHECK_INT(obex_link_poll(&l, t + 5999), 1);
	CHECK_INT(port_len, 0);
	CHECK_INT(obex_link_poll(&l, t + 6000), 1000);
	CHECK(port_len == n - 5);
	feed(&l, "\x16\x02\x14\x01\xFE", 5, t + 6001);
	CHECK_INT(obex_link_poll(&l, t + 9000), -1);
	port_len = 0;
	feed(&l, wire, bfb_encode_packet(BFB_PACKET_FIRST, 0, req, req_len, wire, sizeof(wire)), t);
	/* The same packet again (its acknowledgement lost): acknowledged, not run again. */
	port_len = 0;
	n = bfb_encode_packet(BFB_PACKET_FIRST, 0, req, req_len, wire, sizeof(wire));
	feed(&l, wire, n, t);
	CHECK(port_is("\x16\x02\x14\x01\xFE"));
	/* A bad CRC: no acknowledgement. */
	n = bfb_encode_packet(BFB_PACKET_NEXT, 1, req, req_len, wire, sizeof(wire));
	wire[10] ^= 1;
	feed(&l, wire, n, t);
	CHECK_INT(port_len, 0);
	/* A query's answer comes in AT frames too, a long one in several. */
	struct {
		const char *cmd, *answer;
	} queries[] = {{"AT+CGMM\r", "\r\nEL71\r\n\r\nOK\r\n"},
	        {"\x08" "AT^SIFS\r", "\r\n^SIFS: WIRE\r\n\r\nOK\r\n"},
	        {"AT+IPR=?\r", "\r\n" IPR_LIST "\r\n\r\nOK\r\n"}};
	for (size_t q = 0; q < sizeof(queries) / sizeof(queries[0]); q++) {
		char text[512];
		size_t got = 0, framed = 0;
		port_len = 0;
		n = bfb_encode_frame(BFB_CH_AT, (const uint8_t *)queries[q].cmd, strlen(queries[q].cmd), wire,
		        sizeof(wire));
		feed(&l, wire, n, t);
		bfb_frame_rx_init(&fr);
		for (size_t i = 0; i < port_len; i++)
			if (bfb_frame_rx_byte(&fr, port[i], &ch, &payload, &len)) {
				CHECK_INT(ch, BFB_CH_AT);
				memcpy(text + got, payload, len);
				got += len;
				framed += 3u + len;
			}
		text[got] = 0;
		CHECK_STR(text, queries[q].answer);
		CHECK_INT(framed, port_len);
	}
	port_len = 0;
	/* Leaving: the AT frame of obexftp and siefs. */
	feed(&l, "\x06\x0A\x0C" "at^sbfb=0\r", 13, t);
	CHECK(port_is("\x06\x06\x00\r\nOK\r\n"));
	CHECK_INT(l.mode, OBEX_LINK_AT);
	feeds(&l, "AT\r", t);
	CHECK(port_is("AT\r\r\nOK\r\n"));
	obex_link_free(&l);
	obex_server_free(&s);
}

/* A request that takes longer than confirm_ms to arrive at a slow speed keeps the speed; one that
   stops, or a length over the link's limit, does not hold it. */
static void test_link_slow_request(void) {
	static uint8_t big[0x200B];
	struct obex_server s;
	struct obex_link l;
	uint32_t t = 1000;
	size_t off = 0, len;
	uint8_t c;

	link_init(&l, &s);
	feeds(&l, "AT+IPR=9600\r", t);
	feeds(&l, "AT^SQWE=3\r", t);
	connect_flexmem(0x200B);
	feed(&l, req, req_len, t);
	port_len = 0;
	/* A whole max packet: a GET of a file that isn't there, filled up with a body. */
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("nosuch.bin");
	finish();
	memcpy(big, req, req_len);
	big[1] = sizeof(big) >> 8;
	big[2] = (uint8_t)sizeof(big);
	big[req_len] = OBEX_HDR_BODY;
	big[req_len + 1] = (uint8_t)((sizeof(big) - req_len) >> 8);
	big[req_len + 2] = (uint8_t)(sizeof(big) - req_len);
	for (size_t at = 0; at < sizeof(big); at += 96) {
		size_t n = sizeof(big) - at < 96 ? sizeof(big) - at : 96;
		feed(&l, big + at, n, t += 100);
		obex_link_poll(&l, t);
	}
	CHECK_INT(port_baud, 9600);
	CHECK(port_packet(&off, &c, &len) && c == OBEX_RSP_NOT_FOUND);
	CHECK_INT(obex_link_poll(&l, t + 60000), -1);

	/* Noise that names a full packet and goes on: 3 s and the packet's 8544 ms, no longer. */
	t += 60000;
	feed(&l, big, 3, t);
	for (uint32_t ms = 1000; ms <= 11000; ms += 1000) {
		feed(&l, "\x78", 1, t + ms);
		obex_link_poll(&l, t + ms);
	}
	CHECK_INT(port_baud, 9600);
	CHECK_INT(obex_link_poll(&l, t + 11543), 1);
	obex_link_poll(&l, t + 11544);
	CHECK_INT(port_baud, 115200);
	obex_link_unplugged(&l);

	/* It stops: the stalled packet is dropped and the start speed is back with it. */
	feeds(&l, "AT+IPR=9600\r", t);
	feeds(&l, "AT^SQWE=3\r", t);
	feed(&l, big, 3, t);
	obex_link_poll(&l, t + 4999);
	CHECK_INT(port_baud, 9600);
	obex_link_poll(&l, t + 5000);
	CHECK_INT(port_baud, 115200);
	obex_link_unplugged(&l);

	/* One byte over the limit of the link: 3 s. */
	feeds(&l, "AT+IPR=9600\r", t);
	feeds(&l, "AT^SQWE=3\r", t);
	len = l.rx_cap + 1;
	feed(&l, (uint8_t[]){0x02, (uint8_t)(len >> 8), (uint8_t)len}, 3, t);
	CHECK_INT(obex_link_poll(&l, t + 2999), 1);
	obex_link_poll(&l, t + 3000);
	CHECK_INT(port_baud, 115200);
	obex_link_free(&l);
	obex_server_free(&s);
}

/* AT+IPR and the BFB speed frame as the stock answers them (doc/hw/usart-speed.md), and every way
   back to the start speed. */
static void test_link_speed(void) {
	struct obex_server s;
	struct obex_link l;
	uint32_t t = 1000;
	size_t off = 0, len;
	uint8_t c;

	link_init(&l, &s);
	feeds(&l, "AT+IPR=?\r", t);
	CHECK(port_is("AT+IPR=?\r\r\n" IPR_LIST "\r\n\r\nOK\r\n"));
	feeds(&l, "AT+IPR?\r", t);
	CHECK(port_is("AT+IPR?\r\r\n+IPR: 0\r\n\r\nOK\r\n"));
	/* Refused or empty: nothing changes. */
	feeds(&l, "AT+IPR=12345\r", t);
	CHECK(port_is("AT+IPR=12345\r\r\nERROR\r\n"));
	feeds(&l, "AT+IPR=1000000\r", t);
	CHECK(port_is("AT+IPR=1000000\r\r\nERROR\r\n"));
	feeds(&l, "AT+IPR=99999999999\r", t);
	CHECK(port_is("AT+IPR=99999999999\r\r\nERROR\r\n"));
	feeds(&l, "AT+IPR=\r", t);
	CHECK(port_is("AT+IPR=\r\r\nOK\r\n"));
	feeds(&l, "AT+IPR=460800;+FOO\r", t);
	CHECK(port_is("AT+IPR=460800;+FOO\r\r\nERROR\r\n"));
	CHECK_INT(port_baud, 0);
	feeds(&l, "AT+IPR?\r", t);
	CHECK(port_is("AT+IPR?\r\r\n+IPR: 0\r\n\r\nOK\r\n"));

	/* The answer leaves at the old speed, then the port switches; a line at the new speed
	   confirms it. */
	feeds(&l, "AT+IPR=460800\r", t);
	CHECK_INT(port_len_at_switch, strlen("AT+IPR=460800\r\r\nOK\r\n"));
	CHECK(port_is("AT+IPR=460800\r\r\nOK\r\n"));
	CHECK_INT(port_baud, 460800);
	CHECK_INT(obex_link_poll(&l, t + 100), 2900);
	feeds(&l, "AT+IPR?\r", t + 200);
	CHECK(port_is("AT+IPR?\r\r\n+IPR: 460800\r\n\r\nOK\r\n"));
	CHECK_INT(obex_link_poll(&l, t + 5000), -1);
	CHECK_INT(port_baud, 460800);
	/* ATZ and AT&F keep it, as on the stock. */
	feeds(&l, "ATZ\r", t);
	feeds(&l, "AT&F\r", t);
	port_len = 0;
	feeds(&l, "AT+IPR?\r", t);
	CHECK(port_is("AT+IPR?\r\r\n+IPR: 460800\r\n\r\nOK\r\n"));
	/* AT+IPR=0: the start speed. */
	feeds(&l, "AT+IPR=0\r", t);
	CHECK_INT(port_baud, 115200);
	port_len = 0;

	/* Nothing valid within confirm_ms at the new speed: back, AT+IPR? 0. */
	t = 10000;
	feeds(&l, "AT+IPR=921600\r", t);
	CHECK_INT(port_baud, 921600);
	feeds(&l, "\x80\xF3\x11\r", t + 10);
	CHECK_INT(obex_link_poll(&l, t + 2999), 1);
	CHECK_INT(port_baud, 921600);
	obex_link_poll(&l, t + 3000);
	CHECK_INT(port_baud, 115200);
	port_len = 0;
	feeds(&l, "AT+IPR?\r", t + 3100);
	CHECK(port_is("AT+IPR?\r\r\n+IPR: 0\r\n\r\nOK\r\n"));

	/* AT^SQWE=0 resets the speed when it changes the mode (2 after start), not from 0. */
	feeds(&l, "AT+IPR=230400\r", t);
	feeds(&l, "AT^SQWE=0\r", t);
	CHECK_INT(port_baud, 115200);
	port_len = 0;
	feeds(&l, "AT+IPR?\r", t);
	CHECK(port_is("AT+IPR?\r\r\n+IPR: 0\r\n\r\nOK\r\n"));
	feeds(&l, "AT+IPR=230400\r", t);
	feeds(&l, "AT^SQWE=0\r", t);
	CHECK_INT(port_baud, 230400);

	/* An OBEX session at the new speed; the escape ends it at the start speed and AT^SQWE? 0. */
	feeds(&l, "AT^SQWE=3\r", t);
	CHECK_INT(l.mode, OBEX_LINK_RAW);
	CHECK_INT(port_baud, 230400);
	connect_flexmem(0x4006);
	feed(&l, req, req_len, t += 10);
	port_len = 0;
	feeds(&l, "+++", t += 1500);
	obex_link_poll(&l, t += 1000);
	CHECK_INT(l.mode, OBEX_LINK_AT);
	CHECK_INT(port_baud, 115200);
	feeds(&l, "AT^SQWE?\r", t);
	CHECK(port_is("AT^SQWE?\r\r\n^SQWE: 0\r\n\r\nOK\r\n"));

	/* Switched and into OBEX in one line: only a request the server takes confirms the speed. */
	feeds(&l, "AT+IPR=460800;^SQWE=3\r", t);
	CHECK_INT(l.mode, OBEX_LINK_RAW);
	CHECK_INT(port_baud, 460800);
	port_len = 0;
	feed(&l, "\x84\x00\x03", 3, t + 10);
	CHECK(port_packet(&off, &c, &len) && c == OBEX_RSP_NOT_IMPLEMENTED);
	obex_link_poll(&l, t + 3000);
	CHECK_INT(port_baud, 115200);
	feeds(&l, "AT+IPR=460800;^SQWE=3\r", t += 4000);
	port_len = 0;
	connect_flexmem(0x4006);
	feed(&l, req, req_len, t + 10);
	CHECK_INT(obex_link_poll(&l, t + 3000), -1);
	CHECK_INT(port_baud, 460800);

	/* The cable goes: AT mode at the start speed, mode 2 as after start. */
	obex_link_unplugged(&l);
	CHECK_INT(l.mode, OBEX_LINK_AT);
	CHECK_INT(port_baud, 115200);
	port_len = 0;
	feeds(&l, "AT^SQWE?;+IPR?\r", t);
	CHECK(port_is("AT^SQWE?;+IPR?\r\r\n^SQWE: 2\r\n\r\n+IPR: 0\r\n\r\nOK\r\n"));

	/* A partial line from the previous cable cannot prefix the new client's first AT. */
	feeds(&l, "AT+IPR=", t);
	obex_link_unplugged(&l);
	port_len = 0;
	feeds(&l, "AT\r", t);
	CHECK(port_is("AT\r\r\nOK\r\n"));

	/* Later in a session: a quiet port and a refused request keep the speed; noise from a client
	   that starts over at another speed brings the start speed back within confirm_ms. */
	feeds(&l, "AT^SQWE=0;+IPR=460800;^SQWE=3\r", t);
	connect_flexmem(0x4006);
	feed(&l, req, req_len, t + 10);
	CHECK_INT(obex_link_poll(&l, t + 60000), -1);
	port_len = 0;
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("nosuch.bin");
	finish();
	feed(&l, req, req_len, t += 60000);
	off = 0;
	CHECK(port_packet(&off, &c, &len) && c == OBEX_RSP_NOT_FOUND);
	CHECK_INT(obex_link_poll(&l, t + 5000), -1);
	CHECK_INT(port_baud, 460800);
	feed(&l, "\xF8\x00\x80\xF8\x78", 5, t += 10000);
	CHECK_INT(obex_link_poll(&l, t + 2999), 1);
	CHECK_INT(port_baud, 460800);
	obex_link_poll(&l, t + 3000);
	CHECK_INT(port_baud, 115200);
	obex_link_unplugged(&l);

	/* BFB: node-sie-serial's codes for 460800 and 230400, acknowledged at the old speed, then
	   switched; a ping confirms; AT^SBFB=0 goes back. */
	feeds(&l, "AT^SBFB=1\r", t);
	port_len = 0;
	feed(&l, "\x01\x0A\x0B\xC0" "460000" "\x01\x02\x03", 13, t);
	CHECK_INT(port_len_at_switch, 13);
	CHECK(port_is("\x01\x0A\x0B\xCC" "460000" "\x01\x02\x03"));
	CHECK_INT(port_baud, 460800);
	feed(&l, "\x02\x01\x03\x14", 4, t + 75);
	CHECK(port_is("\x02\x02\x00\x14\xAA"));
	CHECK_INT(obex_link_poll(&l, t + 4000), -1);
	CHECK_INT(port_baud, 460800);
	feed(&l, "\x01\x0A\x0B\xC0" "230000" "\x01\x02\x03", 13, t);
	CHECK_INT(port_baud, 230400);
	obex_link_poll(&l, t + 3000);
	CHECK_INT(port_baud, 115200);
	feed(&l, "\x01\x0A\x0B\xC0" "230000" "\x01\x02\x03", 13, t += 4000);
	port_len = 0;
	feed(&l, "\x06\x0A\x0C" "at^sbfb=0\r", 13, t);
	CHECK(port_is("\x06\x06\x00\r\nOK\r\n"));
	CHECK_INT(l.mode, OBEX_LINK_AT);
	CHECK_INT(port_baud, 115200);
	obex_link_free(&l);
	obex_server_free(&s);
}

/* Random bytes in every mode, then the way back: nothing crashes, AT answers again. */
static void test_link_fuzz(void) {
	struct obex_server s;
	struct obex_link l;
	uint32_t seed = 777, t = 0;
	uint8_t buf[512];

	link_init(&l, &s);
	for (int round = 0; round < 3000; round++) {
		size_t n;
		seed = seed * 1103515245 + 12345;
		if (round % 300 == 0) {
			feeds(&l, round % 600 ? "AT^SBFB=1\r" : "AT^SQWE=3\r", t);
			port_len = 0;
		}
		n = 1 + (seed >> 16) % sizeof(buf);
		for (size_t i = 0; i < n; i++) {
			seed = seed * 1103515245 + 12345;
			buf[i] = (uint8_t)(seed >> 16);
			if (seed % 5 == 0)
				buf[i] = (uint8_t[]){0x16, 0x02, 0x03, 0x80, 0x00, 0x83, '+', '\r'}[seed % 8];
		}
		feed(&l, buf, n, t += (seed >> 20) % 1500);
		obex_link_poll(&l, t);
		port_len = 0;
	}
	/* Back to AT: from BFB with its frame, from raw OBEX with the escape. */
	feed(&l, "\x06\x0A\x0C" "at^sbfb=0\r", 13, t += 2000);
	feed(&l, "+++", 3, t += 2000);
	obex_link_poll(&l, t += 1500);
	obex_link_poll(&l, t += 6000);
	feed(&l, "+++", 3, t += 2000);
	obex_link_poll(&l, t += 1500);
	CHECK_INT(l.mode, OBEX_LINK_AT);
	port_len = 0;
	feeds(&l, "\rATE1\r", t);
	port_len = 0;
	feeds(&l, "AT\r", t);
	CHECK(port_is("AT\r\r\nOK\r\n"));
	obex_link_free(&l);
	obex_server_free(&s);
}

static void rmtree(const char *dir) {
	char cmd[700];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
	if (system(cmd) != 0)
		fprintf(stderr, "could not remove %s\n", dir);
}

static void test_bluetooth_files(void) {
	static const uint8_t target[] = {0xf9,0xec,0x7b,0xc4,0x95,0x3c,0x11,0xd2,
	                                  0x98,0x4e,0x52,0x54,0,0xdc,0x9e,9};
	struct obex_server s;
	struct obex_server_config cfg = server_cfg(512);
	cfg.file_browsing = cfg.read_only = 1;
	obex_server_init(&s, &cfg);
	connect_flexmem(512);
	CHECK_INT(code(&s), OBEX_RSP_FORBIDDEN);
	begin(OBEX_OP_CONNECT);
	obex_build_u16(&rb, 0x1000);
	obex_build_u16(&rb, 512);
	obex_build_hdr(&rb, OBEX_HDR_TARGET, target, sizeof(target));
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 2, "Data"), OBEX_RSP_SUCCESS);
	CHECK(setpath(&s, 0, "readonly") != OBEX_RSP_SUCCESS);
	CHECK_INT(put_file(&s, "doc", (const uint8_t *)"abc", 3, 3), OBEX_RSP_FORBIDDEN);
	s.cfg.read_only = 0;
	CHECK_INT(setpath(&s, 0, "fw89var"), OBEX_RSP_SUCCESS);
	CHECK_INT(put_file(&s, "probe", (const uint8_t *)"abc", 3, 3), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(&s, 3, NULL), OBEX_RSP_SUCCESS);
	CHECK(setpath(&s, 0, "fw89var.") != OBEX_RSP_SUCCESS);
	CHECK(setpath(&s, 0, "..") != OBEX_RSP_SUCCESS);
	char stale[1024];
	snprintf(stale, sizeof(stale), "%s/FW89BT.TMP", data_dir);
	int fd = open(stale, O_WRONLY | O_CREAT | O_EXCL, 0600);
	CHECK(fd >= 0);
	CHECK_INT(write(fd, "old", 3), 3);
	CHECK_INT(close(fd), 0);
	CHECK_INT(put_file(&s, "doc", (const uint8_t *)"abc", 3, 3), OBEX_RSP_SUCCESS);
	begin(OBEX_OP_PUT);
	name_hdr("doc");
	obex_build_hdr(&rb, OBEX_HDR_BODY, "partial", 7);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_CONTINUE);
	begin(OBEX_OP_ABORT);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	uint8_t out[8];
	uint32_t length;
	int packets;
	begin(OBEX_OP_GET | OBEX_FINAL);
	name_hdr("doc");
	finish();
	CHECK_INT(get_all(&s, out, sizeof(out), &length, &packets), 3);
	CHECK_INT(length, 3);
	CHECK_INT(packets, 1);
	CHECK(!memcmp(out, "abc", 3));
	fd = open(stale, O_RDONLY);
	CHECK(fd >= 0);
	CHECK_INT(read(fd, out, sizeof(out)), 3);
	CHECK(!memcmp(out, "old", 3));
	CHECK_INT(close(fd), 0);
	CHECK_INT(unlink(stale), 0);
	CHECK_INT(delete(&s, "doc"), OBEX_RSP_SUCCESS);
	obex_server_free(&s);
}

static void write_text(const char *dir, const char *name, const char *text) {
	char path[1024];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	FILE *f = fopen(path, "w");
	CHECK(f != NULL);
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

/* A file's text; "-" when it is missing. */
static const char *text_of(const char *dir, const char *name) {
	static char text[64];
	char path[1024];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	FILE *f = fopen(path, "r");
	if (!f)
		return "-";
	text[fread(text, 1, sizeof(text) - 1, f)] = 0;
	fclose(f);
	return text;
}

static int entries(const char *dir) {
	DIR *d = opendir(dir);
	struct dirent *entry;
	int n = 0;

	if (!d)
		return -1;
	while ((entry = readdir(d)) != NULL)
		if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
			n++;
	closedir(d);
	return n;
}

static uint8_t open_put(struct obex_server *s, const char *name, const char *text, uint32_t length) {
	begin(OBEX_OP_PUT);
	name_hdr(name);
	if (length)
		obex_build_hdr_u32(&rb, OBEX_HDR_LENGTH, length);
	obex_build_hdr(&rb, OBEX_HDR_BODY, text, strlen(text));
	finish();
	return code(s);
}

static size_t list_all(struct obex_server *s, uint8_t *out, size_t cap, uint32_t *length) {
	int packets;
	begin(OBEX_OP_GET | OBEX_FINAL);
	obex_build_hdr(&rb, OBEX_HDR_TYPE, "x-obex/folder-listing", 22);
	finish();
	size_t n = get_all(s, out, cap - 1, length, &packets);
	CHECK(n < cap);
	out[n < cap ? n : 0] = 0;
	return n;
}

static void open_session(struct obex_server *s, int browsing) {
	struct obex_server_config cfg = server_cfg(2048);
	cfg.file_browsing = browsing;
	obex_server_init(s, &cfg);
	begin(OBEX_OP_CONNECT);
	obex_build_u16(&rb, 0x1000);
	obex_build_u16(&rb, 2048);
	obex_build_hdr(&rb, OBEX_HDR_TARGET, browsing ? folder_browsing : flexmem, 16);
	finish();
	CHECK_INT(code(s), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(s, 2, "Data"), OBEX_RSP_SUCCESS);
	CHECK_INT(setpath(s, 0, "replace"), OBEX_RSP_SUCCESS);
}

/* A whole file "new" in one packet with its LENGTH, as PC tools send it. */
static uint8_t put_new(struct obex_server *s, const char *name) {
	begin(OBEX_OP_PUT | OBEX_FINAL);
	name_hdr(name);
	obex_build_hdr_u32(&rb, OBEX_HDR_LENGTH, 3);
	obex_build_hdr(&rb, OBEX_HDR_END_BODY, "new", 3);
	finish();
	return code(s);
}

/* Replacing a file, over Bluetooth and the cable: leftovers of an install cut by a power loss (M52),
   and the old file staying until the new one is whole. */
static void test_replace(int browsing) {
	struct obex_server s;
	char dir[400], longer[121];
	static uint8_t out[70000];
	uint32_t length;

	snprintf(dir, sizeof(dir), "%s/replace", data_dir);
	open_session(&s, browsing);
	write_text(dir, "doc", "old");

	/* A leftover of the earlier name and one of this file's own don't block a replacement. */
	write_text(dir, "FW89BT.BAK", "other");
	write_text(dir, "FW89BT.BAK.doc", "older");
	CHECK_INT(put_new(&s, "doc"), OBEX_RSP_SUCCESS);
	CHECK_STR(text_of(dir, "doc"), "new");
	CHECK_STR(text_of(dir, "FW89BT.BAK.doc"), "-");
	CHECK_STR(text_of(dir, "FW89BT.BAK"), "other");

	/* Cut between the two renames: the listing brings the old file back. */
	write_text(dir, "FW89BT.BAK.lost", "kept");
	write_text(dir, "FW89BT.BAK.doc", "older");
	s.cfg.read_only = 1;
	list_all(&s, out, sizeof(out), &length);
	CHECK_STR(text_of(dir, "lost"), "-");
	s.cfg.read_only = 0;
	size_t n = list_all(&s, out, sizeof(out), &length);
	CHECK_INT(length, n);
	CHECK(strstr((char *)out, "\"lost\"") != NULL);
	CHECK_STR(text_of(dir, "lost"), "kept");
	CHECK_STR(text_of(dir, "doc"), "new");
	CHECK_STR(text_of(dir, "FW89BT.BAK.lost"), "-");
	CHECK_STR(text_of(dir, "FW89BT.BAK.doc"), "-");

	/* A name too long for the prefix is replaced too. */
	memset(longer, 'n', 120);
	longer[120] = 0;
	write_text(dir, longer, "old");
	CHECK_INT(put_new(&s, longer), OBEX_RSP_SUCCESS);
	CHECK_STR(text_of(dir, longer), "new");

	/* Until the final packet the old file is whole, whatever was sent. */
	CHECK_INT(open_put(&s, "doc", "half", 8), OBEX_RSP_CONTINUE);
	CHECK_STR(text_of(dir, "doc"), "new");
	/* Too much for its LENGTH: refused, the old file stays. */
	begin(OBEX_OP_PUT | OBEX_FINAL);
	obex_build_hdr(&rb, OBEX_HDR_END_BODY, "too much", 8);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_BAD_REQUEST);
	CHECK_STR(text_of(dir, "doc"), "new");

	/* Abandoned: Bluetooth keeps the old file, the cable what was received (owner, 2026-12-12). */
	CHECK_INT(open_put(&s, "doc", "half", 8), OBEX_RSP_CONTINUE);
	begin(OBEX_OP_ABORT);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_SUCCESS);
	CHECK_STR(text_of(dir, "doc"), browsing ? "new" : "half");

	/* Another name without an ABORT is another file (L51). */
	CHECK_INT(open_put(&s, "one", "AAA", 0), OBEX_RSP_CONTINUE);
	CHECK_INT(put_file(&s, "two", (const uint8_t *)"BBB", 3, 3), OBEX_RSP_SUCCESS);
	CHECK_STR(text_of(dir, "two"), "BBB");
	CHECK_STR(text_of(dir, "one"), browsing ? "-" : "AAA");

	/* The cut itself, before each rename of an install: afterwards a listing finds one whole file. */
	for (int cut = 0; cut < 3; cut++) {
		write_text(dir, "doc", "old");
		renames_left = cut;
		put_new(&s, "doc");
		renames_left = -1;
		list_all(&s, out, sizeof(out), &length);
		CHECK_STR(text_of(dir, "doc"), "old");
	}
	CHECK_INT(entries(dir), browsing ? 5 : 6); /* doc, lost, two, the long name, FW89BT.BAK, (one) */
	obex_server_free(&s);
	rmtree(dir);
}

/* A folder whose listing is longer than the buffer (L52): whole and well-formed, without LENGTH. */
static void test_long_listing(void) {
	enum { FILES = 700 };
	struct obex_server s;
	char dir[400], name[64], entry[80];
	static uint8_t out[200000];
	uint32_t length;

	snprintf(dir, sizeof(dir), "%s/replace", data_dir);
	open_session(&s, 0);
	for (int i = 0; i < FILES; i++) {
		snprintf(name, sizeof(name), "a picture of the holidays & more %04d.jpg", i);
		write_text(dir, name, "x");
	}
	size_t n = list_all(&s, out, sizeof(out), &length);
	CHECK(n > s.cfg.listing_max);
	CHECK_INT(length, 0xFFFFFFFF);
	int found = 0;
	for (int i = 0; i < FILES; i++) {
		snprintf(entry, sizeof(entry), "<file name=\"a picture of the holidays &amp; more %04d.jpg\"", i);
		found += strstr((char *)out, entry) != NULL;
	}
	CHECK_INT(found, FILES);
	static const char tail[] = "</folder-listing>\r\n";
	CHECK(n > sizeof(tail) && !memcmp(out + n - (sizeof(tail) - 1), tail, sizeof(tail) - 1));
	CHECK(strstr((char *)out, tail) == (char *)out + n - (sizeof(tail) - 1));
	/* Abandoned in the middle: nothing stays open (ASan's leak check). */
	begin(OBEX_OP_GET | OBEX_FINAL);
	obex_build_hdr(&rb, OBEX_HDR_TYPE, "x-obex/folder-listing", 22);
	finish();
	CHECK_INT(code(&s), OBEX_RSP_CONTINUE);
	CHECK(s.dir != NULL);
	obex_server_free(&s);
	rmtree(dir);
}

int main(int argc, char **argv) {
	if (argc != 2) {
		fprintf(stderr, "usage: test_obex WORKDIR\n");
		return 2;
	}
	snprintf(work, sizeof(work), "%s", argv[1]);
	rmtree(work);
	snprintf(data_dir, sizeof(data_dir), "%s/data", work);
	snprintf(card_dir, sizeof(card_dir), "%s/card", work);
	if (mkdir(work, 0777) || mkdir(data_dir, 0777) || mkdir(card_dir, 0777)) {
		perror(work);
		return 2;
	}
	test_bluetooth_files();
	test_replace(1);
	test_replace(0);
	test_long_listing();
	test_packet();
	test_bfb();
	test_server();
	test_server_failures();
	test_server_fuzz();
	test_link_at();
	test_link_raw();
	test_link_noise();
	test_link_bfb();
	test_link_speed();
	test_link_slow_request();
	test_link_fuzz();
	return check_result("test_obex");
}
