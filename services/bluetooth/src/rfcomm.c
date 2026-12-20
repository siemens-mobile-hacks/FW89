/* SPDX-License-Identifier: MIT */
/* RFCOMM responder. One OBEX stream on either advertised server channel. */
#include "rfcomm.h"
#include <obex/server.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <time.h>
#include <string.h>
#ifdef __linux__
#include <sys/vfs.h>
#else
#include <sys/statfs.h>
#endif

enum { SABM = 0x3f, UA = 0x73, DISC = 0x53, UIH = 0xef, PF = 0x10,
       PN = 0x83, MSC = 0xe3, MAX_FRAME = 1000, MAX_PACKET = 4096 };

struct rfcomm {
	struct obex_server obex;
	bool control, open, flow;
	uint8_t dlci;
	unsigned frame, credits, granted;
	uint8_t input[MAX_PACKET], output[MAX_PACKET];
	size_t received, sent, total;
	uint32_t start;
	unsigned packets, op;
	struct {
		uint8_t data[40];
		size_t size;
	} pending[8];
	unsigned head, tail;
};

static int space(void *ctx, const char *path, uint64_t *total, uint64_t *avail) {
	struct statfs st;
	(void)ctx;
	if (statfs(path, &st) || !st.f_blocks)
		return -1;
	*total = (uint64_t)st.f_blocks * st.f_bsize;
	*avail = (uint64_t)st.f_bavail * st.f_bsize;
	return 0;
}

struct rfcomm *rfcomm_open(bool writable) {
	static const struct obex_root roots[] = {{"Data", "/data", "W", ""}, {"MMCard", "/card", "RW", "R"}};
	struct rfcomm *r = calloc(1, sizeof(*r));
	if (r) {
		r->frame = 127;
		obex_server_init(&r->obex, &(struct obex_server_config){
		    .roots = roots, .nroots = 2, .max_packet = MAX_PACKET, .body_chunk = MAX_PACKET - 32,
		    .listing_max = 128 * 1024, .ops.space = space, .file_browsing = 1,
		    .read_only = !writable});
	}
	return r;
}

void rfcomm_close(struct rfcomm *r) {
	if (r)
		obex_server_free(&r->obex);
	free(r);
}

static uint8_t fcs(const uint8_t *p, size_t n) {
	uint8_t crc = 0xff;
	while (n--) {
		crc ^= *p++;
		for (unsigned bit = 0; bit < 8; bit++)
			crc = (crc >> 1) ^ (crc & 1 ? 0xe0 : 0);
	}
	return 255 - crc;
}

static size_t frame(uint8_t *out, uint8_t addr, uint8_t type, const uint8_t *data,
                    size_t len, unsigned grant) {
	out[0] = addr;
	out[1] = type | (grant ? PF : 0);
	out[2] = (len << 1) | (len < 128);
	size_t at = 3;
	if (len >= 128)
		out[at++] = len >> 7;
	if (grant)
		out[at++] = grant;
	if (len)
		memcpy(out + at, data, len);
	out[at + len] = fcs(out, type == UIH ? 2 : 3);
	return at + len + 1;
}

static int queue(struct rfcomm *r, uint8_t addr, uint8_t type, const uint8_t *data, size_t len) {
	if (r->head - r->tail >= 8 || len > 32)
		return -ENOBUFS;
	unsigned i = r->head++ % 8;
	r->pending[i].size = frame(r->pending[i].data, addr, type, data, len, 0);
	return 0;
}

static int mcc(struct rfcomm *r, const uint8_t *p, size_t n) {
	if (n < 2 || !(p[1] & 1) || n != 2u + (p[1] >> 1))
		return -EPROTO;
	if (!(p[0] & 2))
		return 0;
	uint8_t reply[10];
	if (p[0] == PN && n == 10 && !r->open && (p[2] == 2 || p[2] == 4)) {
		unsigned size = p[6] | (p[7] << 8);
		if (size < 23)
			return -EPROTO;
		r->frame = size < MAX_FRAME ? size : MAX_FRAME;
		r->dlci = p[2];
		r->flow = p[3] == 0xf0;
		r->credits = r->flow ? p[9] : 0;
		r->granted = r->flow ? 7 : 0;
		memcpy(reply, p, n);
		reply[3] = r->flow ? 0xe0 : 0;
		reply[6] = r->frame;
		reply[7] = r->frame >> 8;
		reply[9] = r->granted;
	} else if (p[0] == MSC && (n == 4 || n == 5)) {
		memcpy(reply, p, n);
	} else {
		uint8_t unsupported[] = {0x11, 3, p[0]};
		return queue(r, 1, UIH, unsupported, sizeof(unsupported));
	}
	reply[0] &= ~2;
	return queue(r, 1, UIH, reply, n);
}

static uint32_t milliseconds(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint32_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int dispatch(struct rfcomm *r) {
	if (r->sent != r->total || r->received < 3)
		return 0;
	size_t len = (r->input[1] << 8) | r->input[2];
	if (len < 3 || len > sizeof(r->input))
		return -EMSGSIZE;
	if (len > r->received)
		return 0;
	unsigned op = r->input[0] & 127;
	if (r->op != op || !r->packets) {
		r->start = milliseconds();
		r->packets = 0;
		r->op = op;
	}
	r->packets++;
	r->total = obex_server_request(&r->obex, r->input, len, r->output, sizeof(r->output));
	if (r->output[0] != 0x90) {
		if (r->output[0] == 0xa0 && (op == 2 || op == 3) && r->packets > 1)
			printf("bluetooth: OBEX %s requests=%u ms=%u\n", op == 2 ? "PUT" : "GET",
			       r->packets, (unsigned)(milliseconds() - r->start));
		r->packets = 0;
	}
	r->sent = 0;
	r->received -= len;
	memmove(r->input, r->input + len, r->received);
	return 0;
}

int rfcomm_receive(struct rfcomm *r, const uint8_t *p, size_t n) {
	if (n < 4 || !(p[0] & 1))
		return -EPROTO;
	unsigned dlci = p[0] >> 2, type = p[1];
	bool uih = (type & ~PF) == UIH;
	bool credit = uih && dlci && r->flow && (type & PF);
	size_t h = p[2] & 1 ? 3 : 4;
	size_t len = (p[2] >> 1) + (h == 4 ? p[3] << 7 : 0);
	if (n != h + credit + len + 1 || p[n-1] != fcs(p, uih ? 2 : 3))
		return -EPROTO;
	if (type == SABM && !len) {
		if (!dlci)
			r->control = true;
		else if (r->control && (dlci == 2 || dlci == 4) && (!r->dlci || r->dlci == dlci)) {
			r->open = true;
			r->dlci = dlci;
		} else
			return queue(r, p[0], 0x1f, NULL, 0);
		int rc = queue(r, p[0], UA, NULL, 0);
		if (rc || !dlci)
			return rc;
		uint8_t msc[] = {MSC, 5, (dlci << 2) | 3, 0x8d};
		return queue(r, 1, UIH, msc, sizeof(msc));
	}
	if (type == DISC && !len) {
		obex_server_reset(&r->obex);
		r->open = false;
		r->control = dlci != 0 && r->control;
		r->received = r->sent = r->total = 0;
		r->flow = false;
		r->dlci = 0;
		r->frame = 127;
		return queue(r, p[0], UA, NULL, 0);
	}
	if (!uih || !r->control)
		return -EPROTO;
	if (!dlci)
		return mcc(r, p + h, len);
	if (!r->open || dlci != r->dlci || len > r->frame)
		return -EPROTO;
	if (credit) {
		r->credits += p[h++];
		if (r->credits > 65535)
			return -EPROTO;
	}
	if (!len)
		return 0;
	if (r->flow && !r->granted)
		return -EPROTO;
	if (r->flow)
		r->granted--;
	if (len > sizeof(r->input) - r->received)
		return -EMSGSIZE;
	memcpy(r->input + r->received, p + h, len);
	r->received += len;
	return dispatch(r);
}

int rfcomm_next(struct rfcomm *r, uint8_t *out, size_t mtu) {
	if (mtu < 48)
		return -EINVAL;
	if (r->tail != r->head) {
		unsigned i = r->tail++ % 8;
		memcpy(out, r->pending[i].data, r->pending[i].size);
		return r->pending[i].size;
	}
	if (!r->open)
		return 0;
	int rc = dispatch(r);
	if (rc)
		return rc;
	size_t n = r->total - r->sent;
	if (n > r->frame)
		n = r->frame;
	if (n > mtu - 6)
		n = mtu - 6;
	unsigned grant = r->flow && r->granted <= 3 ? 7 - r->granted : 0;
	if (r->flow && !r->credits)
		n = 0;
	if (!n && !grant)
		return 0;
	size_t size = frame(out, (r->dlci << 2) | 1, UIH, r->output + r->sent, n, grant);
	r->granted += grant;
	if (r->flow && n)
		r->credits--;
	r->sent += n;
	return size;
}
