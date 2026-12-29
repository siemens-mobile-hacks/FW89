/* SPDX-License-Identifier: MIT */
/* One RFCOMM stream, for incoming FTP or Object Push, or outgoing Object Push. */
#include "rfcomm.h"
#include "inbox.h"
#include <obex/server.h>
#include <obex/packet.h>
#include <platform/rtc.h>
#include <storaged/storaged.h>
#include <sys/stat.h>
#include <errno.h>
#include <stdatomic.h>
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
	struct inbox *inbox; /* a server's */
	bool files;
	FILE *file;
	const char *name;
	enum { CONNECT, HEADERS, BODY, FINAL, DONE } stage;
	uint32_t length, offset, acknowledged;
	unsigned limit;
	bool has_id;
	uint32_t id;
	bool control, open, flow;
	uint8_t dlci;
	unsigned frame, credits, granted;
	uint8_t input[MAX_PACKET], output[MAX_PACKET];
	size_t received, sent, total;
	uint32_t start, processing, report;
	unsigned packets, op, body_bytes;
	struct {
		uint8_t data[40];
		size_t size;
	} pending[8];
	unsigned head, tail;
};

enum { LOGGED_BYTES = 32768 }; /* a listing is smaller */

/* Only one file session can own the link. Settings reads the snapshot
 * without blocking the worker on a UI lock during transfers. */
static atomic_uint get_percent;

unsigned rfcomm_get_percent(void) {
	return get_percent;
}

static int space(void *ctx, const char *path, uint64_t *total, uint64_t *avail) {
	struct statfs st;
	struct stat dir;
	(void)ctx;
	if (statfs(path, &st) || !st.f_blocks || stat(path, &dir) || !S_ISDIR(dir.st_mode))
		return -1;
	*total = (uint64_t)st.f_blocks * st.f_bsize;
	*avail = (uint64_t)st.f_bavail * st.f_bsize;
	return 0;
}

struct rfcomm *rfcomm_open(bool files, bool writable) {
	static const struct obex_root roots[] = {
	        {"Data", "/data", "W", ""},
	        {"MMCard", "/card", "RW", "R"},
	};
	struct rfcomm *r = calloc(1, sizeof(*r));
	if (r && !(r->inbox = inbox_open())) {
		free(r);
		r = NULL;
	}
	if (r) {
		r->frame = 127;
		r->files = files;
		obex_server_init(&r->obex, &(struct obex_server_config){
		    .roots = roots, .nroots = sizeof(roots) / sizeof(roots[0]),
		    .max_packet = MAX_PACKET, .body_chunk = MAX_PACKET - 32,
		    .listing_max = 128 * 1024, .ops = {.space = space, .local_time = rtc_local}, .file_browsing = 1,
		    .read_only = !writable});
	}
	return r;
}

void rfcomm_close(struct rfcomm *r) {
	if (r && r->file)
		fclose(r->file);
	else if (r) {
		get_percent = 0;
		inbox_close(r->inbox);
		obex_server_free(&r->obex);
	}
	free(r);
}

static bool served(const struct rfcomm *r, unsigned dlci) {
	return dlci == INBOX_CHANNEL << 1 || (r->files && dlci == FILES_CHANNEL << 1);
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

int rfcomm_push(struct rfcomm **out, unsigned channel, const char *path) {
	const char *base = strrchr(path, '/');
	if (!base || !base[1] || !channel || channel > 30)
		return -EINVAL;
	FILE *file = fopen(path, "rb");
	if (!file)
		return -errno;
	struct stat st;
	if (fstat(fileno(file), &st) || !S_ISREG(st.st_mode) || (uint64_t)st.st_size > UINT32_MAX) {
		fclose(file);
		return -EINVAL;
	}
	struct rfcomm *r = calloc(1, sizeof(*r));
	if (!r) {
		fclose(file);
		return -ENOMEM;
	}
	r->file = file;
	r->name = base + 1;
	r->length = st.st_size;
	r->dlci = channel << 1;
	*out = r;
	return queue(r, 3, SABM, NULL, 0);
}

int rfcomm_progress(const struct rfcomm *r) {
	if (r->stage == DONE)
		return 100;
	return r->length ? (uint64_t)r->acknowledged * 99 / r->length : 0;
}

static int client_reply(struct rfcomm *r, size_t len) {
	if (r->input[0] == OBEX_RSP_FORBIDDEN)
		return -EPERM;
	bool success = r->stage == CONNECT || r->stage == FINAL;
	if (r->input[0] != (success ? OBEX_RSP_SUCCESS : OBEX_RSP_CONTINUE) || len != r->received)
		return -EPROTO;
	r->acknowledged = r->offset;
	if (r->stage == FINAL) {
		r->stage = DONE;
		return 0;
	}
	if (r->stage == CONNECT) {
		if (len < 7)
			return -EPROTO;
		r->limit = (r->input[5] << 8) | r->input[6];
		if (r->limit < OBEX_MIN_PACKET)
			return -EPROTO;
		if (r->limit > MAX_PACKET)
			r->limit = MAX_PACKET;
		struct obex_hdr h;
		size_t at = 7;
		int rc;
		while ((rc = obex_hdr_next(r->input, len, &at, &h)) > 0)
			if (h.id == OBEX_HDR_CONN_ID) {
				r->has_id = true;
				r->id = h.value;
			}
		if (rc < 0)
			return -EPROTO;
		r->stage = HEADERS;
	}
	struct obex_builder b;
	obex_build_start(&b, r->output, r->limit, OBEX_OP_PUT);
	if (r->has_id)
		obex_build_hdr_u32(&b, OBEX_HDR_CONN_ID, r->id);
	if (r->stage == HEADERS) {
		int n = obex_utf8_to_utf16(r->name, r->input, sizeof(r->input) - 2);
		if (n < 0)
			return -EINVAL;
		r->input[n] = r->input[n + 1] = 0;
		obex_build_hdr(&b, OBEX_HDR_NAME, r->input, n + 2);
		obex_build_hdr_u32(&b, OBEX_HDR_LENGTH, r->length);
		r->stage = BODY;
	}
	if (!b.overflow && b.len + 3 < r->limit) {
		size_t n = r->limit - b.len - 3;
		if (n >= r->length - r->offset) {
			n = r->length - r->offset;
			r->output[0] |= OBEX_FINAL;
			r->stage = FINAL;
		}
		if (n && fread(r->input, 1, n, r->file) != n)
			return -EIO;
		obex_build_hdr(&b, r->stage == FINAL ? OBEX_HDR_END_BODY : OBEX_HDR_BODY, r->input, n);
		r->offset += n;
	}
	r->received = r->sent = 0;
	r->total = obex_build_end(&b);
	return r->total ? 0 : -EMSGSIZE;
}

static int mcc(struct rfcomm *r, const uint8_t *p, size_t n) {
	if (n < 2 || !(p[1] & 1) || n != 2u + (p[1] >> 1))
		return -EPROTO;
	if (r->file && p[0] == (PN & ~2)) {
		if (n != 10 || p[2] != r->dlci || r->frame)
			return -EPROTO;
		r->frame = p[6] | (p[7] << 8);
		if (r->frame < 23 || r->frame > MAX_FRAME)
			return -EPROTO;
		r->flow = p[3] == 0xe0;
		r->credits = r->flow ? p[9] : 0;
		r->granted = r->flow ? 7 : 0;
		return queue(r, (r->dlci << 2) | 3, SABM, NULL, 0);
	}
	if (!(p[0] & 2))
		return 0;
	uint8_t reply[10];
	if (!r->file && p[0] == PN && n == 10 && !r->open && served(r, p[2])) {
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
		return queue(r, r->file ? 3 : 1, UIH, unsupported, sizeof(unsupported));
	}
	reply[0] &= ~2;
	return queue(r, r->file ? 3 : 1, UIH, reply, n);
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
	if (r->file)
		return client_reply(r, len);
	if (r->dlci == INBOX_CHANNEL << 1) {
		r->total = inbox_request(r->inbox, r->input, len, r->output, MAX_PACKET);
		r->sent = 0;
		r->received -= len;
		memmove(r->input, r->input + len, r->received);
		return 0;
	}
	unsigned op = r->input[0] & 127;
	if (r->op != op || !r->packets) {
		r->report = r->start = milliseconds();
		r->processing = 0;
		r->packets = 0;
		r->body_bytes = 0;
		r->op = op;
	}
	r->packets++;
	uint32_t before = milliseconds();
	r->total = obex_server_request(&r->obex, r->input, len, r->output, sizeof(r->output));
	uint32_t now = milliseconds();
	r->processing += now - before;
	bool create = r->input[0] == OBEX_OP_SETPATH && len >= 5 && !r->input[3];
	if (r->output[0] == OBEX_RSP_SUCCESS && !r->obex.cfg.read_only && (op == 2 || create))
		storaged_files_changed();
	if (r->input[0] == OBEX_OP_CONNECT || r->input[0] == OBEX_OP_SETPATH) {
		unsigned depth = 0;
		if (r->obex.root >= 0) {
			depth = 1;
			const char *p = r->obex.cwd + strlen(r->obex.cfg.roots[r->obex.root].path);
			for (; *p; p++)
				depth += *p == '/';
		}
		/* A PC's file manager opens the same folder several times a second. */
		if (r->input[0] == OBEX_OP_CONNECT || r->output[0] != 0xa0 || create)
			printf("bluetooth: OBEX %s status=%02x depth=%u writable=%d\n",
			       r->input[0] == OBEX_OP_CONNECT ? "CONNECT" : "SETPATH", r->output[0], depth,
			       !r->obex.cfg.read_only);
	}
	if (op == 2 || op == 3) {
		const uint8_t *packet = op == 2 ? r->input : r->output;
		size_t at = 3, size = op == 2 ? len : r->total;
		struct obex_hdr h;
		while (obex_hdr_next(packet, size, &at, &h) > 0)
			if (h.id == OBEX_HDR_BODY || h.id == OBEX_HDR_END_BODY)
				r->body_bytes += h.len;
	}
	if (r->obex.xfer == OBEX_XFER_GET_FILE && r->body_bytes) {
		uint32_t total = r->body_bytes + r->obex.remaining;
		unsigned percent = (uint64_t)r->body_bytes * 100 / total;
		get_percent = percent ? percent : 1;
		if (now - r->report >= 10000) {
			printf("bluetooth: GET %u/%u ms=%u processing=%u max=%u frame=%u credits=%u\n",
			       r->body_bytes, (unsigned)total, (unsigned)(now - r->start), (unsigned)r->processing,
			       (unsigned)r->obex.peer_max, r->frame, r->credits);
			r->report = now;
		}
	} else {
		get_percent = 0;
	}
	if (r->output[0] != 0x90) {
		if (op == 2)
			printf("bluetooth: PUT status=%02x bytes=%u writable=%d\n", r->output[0],
			       r->body_bytes, !r->obex.cfg.read_only);
		if (r->output[0] == 0xa0 && (op == 2 || op == 3) && r->body_bytes >= LOGGED_BYTES)
			printf("bluetooth: OBEX %s requests=%u ms=%u bytes=%u\n", op == 2 ? "PUT" : "GET",
			       r->packets, (unsigned)(milliseconds() - r->start), r->body_bytes);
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
	if (r->file && !uih) {
		if (type != UA || len)
			return -ECONNRESET;
		if (!dlci && !r->control) {
			r->control = true;
			uint8_t pn[] = {PN,17,r->dlci,0xf0,7,0,MAX_FRAME & 255,MAX_FRAME >> 8,0,7};
			return queue(r, 3, UIH, pn, sizeof(pn));
		}
		if (dlci != r->dlci || !r->frame || r->open)
			return -EPROTO;
		r->open = true;
		uint8_t msc[] = {MSC,5,(dlci << 2) | 3,0x8d};
		uint8_t connect[] = {OBEX_OP_CONNECT,0,7,0x10,0,MAX_PACKET >> 8,MAX_PACKET & 255};
		memcpy(r->output, connect, sizeof(connect));
		r->total = sizeof(connect);
		return queue(r, 3, UIH, msc, sizeof(msc));
	}
	if (type == SABM && !len) {
		if (!dlci)
			r->control = true;
		else if (r->control && served(r, dlci) && (!r->dlci || r->dlci == dlci)) {
			r->open = true;
			r->dlci = dlci;
		} else
			return queue(r, p[0], 0x1f, NULL, 0);
		int rc = queue(r, p[0], UA, NULL, 0);
		if (rc || !dlci)
			return rc;
		uint8_t msc[] = {MSC, 5, (dlci << 2) | 3, 0x8d};
		return queue(r, r->file ? 3 : 1, UIH, msc, sizeof(msc));
	}
	if (type == DISC && !len) {
		obex_server_reset(&r->obex);
		if (r->inbox)
			inbox_reset(r->inbox);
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
	if (r->inbox)
		inbox_poll(r->inbox);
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
	size_t size = frame(out, (r->dlci << 2) | (r->file ? 3 : 1), UIH, r->output + r->sent, n, grant);
	r->granted += grant;
	if (r->flow && n)
		r->credits--;
	r->sent += n;
	return size;
}
