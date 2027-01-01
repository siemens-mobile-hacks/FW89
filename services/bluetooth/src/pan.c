/* SPDX-License-Identifier: MIT */
/* One PAN User connected to a Network Access Point. HCI worker context.
 * The link and DHCP state machines share the worker's clock and TX credits. */
#include <bluetooth/pan.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <platform/pan_net.h>

enum phase { DOWN, SETUP, DISCOVER, REQUEST, BOUND, RENEW };
enum { REPLIES = 8 };

static struct {
	enum phase state;
	bool host, reverse;
	uint8_t dhcp[343];
	unsigned dhcp_len;
	uint8_t mac[6], nap[6], frame[PAN_FRAME];
	uint8_t waiting[2 + PAN_FRAME];
	size_t waiting_size;
	struct reply {
		uint8_t len, bytes[4];
	} reply[REPLIES]; /* to control messages, until the radio has room */
	unsigned first_reply, replies, attempts;
	uint32_t xid;
	uint64_t next, expires;
	struct pan_lease lease;
} p;

static unsigned get16(const uint8_t *b) {
	return ((unsigned)b[0] << 8) | b[1];
}

static uint32_t get32(const uint8_t *b) {
	return (uint32_t)get16(b) << 16 | get16(b + 2);
}

#ifdef FW89_DIAGNOSTICS
/* Observe the latest IPv4 HTTPS connection on this PAN. The HCI worker owns
 * both directions. Only relative positions and counts go to the phone log. */
static struct {
	uint32_t peer, base, high, ack;
	unsigned port, acks, repeats, window, zeros, ahead, behind, fin, rst;
	unsigned queue_drop, no_buf, peak, low;
	uint64_t progress, last_report;
	bool pending;
} trace;

static void report(unsigned credits) {
	printf("pan: rx-end=%u ack=%u acks=%u repeats=%u window=%u zero=%u ahead=%u behind=%u fin=%u rst=%u\n",
	       (unsigned)trace.high, (unsigned)trace.ack, trace.acks, trace.repeats, trace.window,
	       trace.zeros, trace.ahead, trace.behind, trace.fin, trace.rst);
	printf("pan: queue=%u peak=%u queue-drop=%u no-buf=%u free-min=%u free=%u credits=%u\n",
	       (unsigned)p.waiting_size, trace.peak, trace.queue_drop, trace.no_buf, trace.low,
	       pan_net_buffers(), credits);
	trace.last_report = pan_net_time_ms();
	trace.pending = false;
}

void bt_pan_trace(unsigned credits) {
	if (!trace.pending)
		return;
	uint64_t now = pan_net_time_ms();
	if (now - trace.progress >= 5000 && now - trace.last_report >= 5000)
		report(credits);
}

static void observe(const uint8_t *frame, size_t len, bool rx) {
	if (len < 54 || get16(frame + 12) != 0x0800)
		return;
	const uint8_t *ip = frame + 14;
	unsigned size = get16(ip + 2), ihl = (ip[0] & 15) * 4;
	if (ip[0] >> 4 != 4 || ip[9] != 6 || (get16(ip + 6) & 0x3fff) ||
	    ihl < 20 || size > len - 14 || size < ihl + 20)
		return;
	const uint8_t *tcp = ip + ihl;
	unsigned hdr = (tcp[12] >> 4) * 4, flags = tcp[13];
	if (hdr < 20 || hdr > size - ihl || get16(tcp + (rx ? 0 : 2)) != 443)
		return;
	uint32_t peer = get32(ip + (rx ? 12 : 16));
	unsigned port = get16(tcp + (rx ? 2 : 0));
	if (rx && (flags & 0x12) == 0x12) {
		memset(&trace, 0, sizeof(trace));
		trace.peer = peer;
		trace.port = port;
		trace.base = get32(tcp + 4) + 1;
		trace.low = pan_net_buffers();
		trace.progress = pan_net_time_ms();
		return;
	}
	if (!trace.port || trace.port != port || trace.peer != peer)
		return;
	unsigned available = pan_net_buffers();
	if (available < trace.low)
		trace.low = available;
	if (rx) {
		unsigned bytes = size - ihl - hdr;
		uint32_t start = get32(tcp + 4) - trace.base;
		if (bytes) {
			trace.ahead += start > trace.high;
			trace.behind += start < trace.high;
		}
		uint32_t end = start + bytes + (flags & 1);
		if (end > trace.high && (bytes || (flags & 1)))
			trace.high = end;
		trace.fin += flags & 1;
		trace.rst += !!(flags & 4);
	} else if (flags & 16) {
		uint32_t ack = get32(tcp + 8) - trace.base;
		trace.acks++;
		trace.repeats += ack == trace.ack;
		if (ack > trace.ack) {
			trace.ack = ack;
			trace.progress = pan_net_time_ms();
			trace.pending = trace.high >= 32768 || trace.queue_drop || trace.no_buf;
		}
		trace.window = get16(tcp + 14);
		trace.zeros += !trace.window;
	}
	if (trace.high > trace.ack || trace.zeros || trace.rst)
		trace.pending = true;
}
#endif

static void put16(uint8_t *b, unsigned v) {
	b[0] = v >> 8;
	b[1] = v;
}

static void put32(uint8_t *b, uint32_t v) {
	put16(b, v >> 16);
	put16(b + 2, v);
}

static unsigned checksum(const uint8_t *b, size_t n, unsigned sum) {
	while (n >= 2) {
		sum += get16(b);
		b += 2;
		n -= 2;
	}
	if (n)
		sum += (unsigned)*b << 8;
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	return sum ^ 0xffff;
}

static void transition(enum phase phase) {
	p.state = phase;
	p.next = 0;
	p.attempts = 0;
}

void bt_pan_stop(void) {
#ifdef FW89_DIAGNOSTICS
	memset(&trace, 0, sizeof(trace));
#endif
	if (p.state >= BOUND)
		pan_net_close();
	memset(&p, 0, sizeof(p));
}

int bt_pan_start(const uint8_t local[6], const uint8_t remote[6], uint16_t peer_mtu) {
	if (p.state != DOWN)
		return -EBUSY;
	if (!local || !remote || peer_mtu < PAN_FRAME + 1)
		return -EINVAL;
	for (unsigned i = 0; i < 6; i++) {
		p.mac[i] = local[5 - i];
		p.nap[i] = remote[5 - i];
	}
	p.xid = (uint32_t)pan_net_time_ms() ^ get32(p.mac + 2) ^ 0x89be110f;
	transition(SETUP);
	return 0;
}

#define PHONE_IP 0xc0a85901u
#define PC_IP    0xc0a85902u

int bt_pan_host(const uint8_t local[6], const uint8_t remote[6], uint16_t mtu, int reverse) {
	int rc = bt_pan_start(local, remote, mtu);
	if (!rc) {
		p.host = true;
		p.reverse = reverse;
		p.next = UINT64_MAX;
	}
	return rc;
}

/* One DHCP client on a point-to-point PAN. No gateway advertised to the PC. */
static int serve_dhcp(const uint8_t *ip, size_t size) {
	if (size < 28 || ip[0] != 0x45 || ip[9] != 17 || get16(ip + 20) != 68 ||
	    get16(ip + 22) != 67)
		return 0;
	unsigned bytes = get16(ip + 24);
	if (bytes < 248 || bytes > size - 20 || get16(ip + 2) != 20 + bytes ||
	    (get16(ip + 6) & 0x3fff) || checksum(ip, 20, 0))
		return 1;
	const uint8_t *req = ip + 28;
	if (req[0] != 1 || req[1] != 1 || req[2] != 6 || memcmp(req + 28, p.nap, 6) ||
	    get32(req + 236) != 0x63825363)
		return 1;
	unsigned type = 0;
	uint32_t requested = get32(req + 12);
	for (unsigned at = 240; at < bytes - 8;) {
		unsigned key = req[at++];
		if (key == 255)
			break;
		if (!key)
			continue;
		if (at >= bytes - 8)
			return 1;
		unsigned len = req[at++];
		if (len > bytes - 8 - at)
			return 1;
		if (key == 53 && len == 1)
			type = req[at];
		if (key == 50 && len == 4)
			requested = get32(req + at);
		if (key == 54 && len == 4 && get32(req + at) != PHONE_IP)
			return 1;
		at += len;
	}
	if (type != 1 && type != 3)
		return 1;
	bool nak = type == 3 && requested && requested != PC_IP;
	uint8_t *out = p.dhcp, *reply = out + 15, *udp = reply + 20, *b = udp + 8;
	memset(out, 0, sizeof(p.dhcp));
	memset(out + 1, 255, 6);
	memcpy(out + 7, p.mac, 6);
	put16(out + 13, 0x0800);
	reply[0] = 0x45;
	put16(reply + 2, 328);
	reply[8] = 64;
	reply[9] = 17;
	put32(reply + 12, PHONE_IP);
	put32(reply + 16, UINT32_MAX);
	put16(reply + 10, checksum(reply, 20, 0));
	put16(udp, 67);
	put16(udp + 2, 68);
	put16(udp + 4, 308);
	b[0] = 2;
	b[1] = 1;
	b[2] = 6;
	memcpy(b + 4, req + 4, 4);
	b[10] = 128;
	if (!nak)
		put32(b + 16, PC_IP);
	memcpy(b + 28, p.nap, 6);
	put32(b + 236, 0x63825363);
	uint8_t options[] = {53,1,type == 1 ? 2 : nak ? 6 : 5,54,4,192,168,89,1,
	                     51,4,0,0,14,16,1,4,255,255,255,0,255};
	if (nak)
		options[9] = 255;
	memcpy(b + 240, options, sizeof(options));
	p.dhcp_len = sizeof(p.dhcp);
	return 1;
}

static void format_ip(char out[16], uint32_t ip) {
	if (!ip) {
		out[0] = 0;
		return;
	}
	snprintf(out, 16, "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)(ip >> 16 & 255),
	         (unsigned)(ip >> 8 & 255), (unsigned)(ip & 255));
}

int bt_pan_ipv4(char out[16]) {
	if (p.state < BOUND)
		return 0;
	format_ip(out, p.lease.address);
	return 1;
}

void bt_pan_addresses(char peer[16], char gateway[16]) {
	/* On a joined network the DHCP server or router can be a different
	 * machine. Display the gateway separately, never guess the peer IP. */
	format_ip(peer, p.host ? PC_IP : 0);
	format_ip(gateway, p.lease.router);
}

/* A broadcast BOOTP request, padded to the RFC 2131 minimum. During
 * rebinding ciaddr supplies the address and options 50 and 54 are omitted. */
static int dhcp_tx(uint8_t *out) {
	const unsigned bytes = 20 + 8 + 300;
	uint8_t *ip = out + 15, *udp = ip + 20, *b = udp + 8;
	memset(out, 0, 15 + bytes);
	memset(out + 1, 0xff, 6);
	memcpy(out + 7, p.mac, 6);
	put16(out + 13, 0x0800);
	ip[0] = 0x45;
	put16(ip + 2, bytes);
	ip[8] = 64;
	ip[9] = 17;
	if (p.state == RENEW) {
		put32(ip + 12, p.lease.address);
		put32(b + 12, p.lease.address);
	} else {
		b[10] = 0x80;
	}
	memset(ip + 16, 0xff, 4);
	put16(ip + 10, checksum(ip, 20, 0));
	put16(udp, 68);
	put16(udp + 2, 67);
	put16(udp + 4, bytes - 20);
	b[0] = 1;
	b[1] = 1;
	b[2] = 6;
	put32(b + 4, p.xid);
	memcpy(b + 28, p.mac, 6);
	put32(b + 236, 0x63825363);
	uint8_t *opt = b + 240;
	*opt++ = 53;
	*opt++ = 1;
	*opt++ = p.state == DISCOVER ? 1 : 3;
	*opt++ = 61;
	*opt++ = 7;
	*opt++ = 1;
	memcpy(opt, p.mac, 6);
	opt += 6;
	if (p.state == REQUEST) {
		*opt++ = 50;
		*opt++ = 4;
		put32(opt, p.lease.address);
		opt += 4;
		*opt++ = 54;
		*opt++ = 4;
		put32(opt, p.lease.server);
		opt += 4;
	}
	static const uint8_t params[] = {55, 4, 1, 3, 6, 51, 255};
	memcpy(opt, params, sizeof(params));
	return (int)(15 + bytes);
}

static int dhcp_rx(const uint8_t *ip, size_t n) {
	if (n < 20 || (ip[0] >> 4) != 4 || ip[9] != 17 || (get16(ip + 6) & 0x3fff))
		return 0;
	unsigned h = (ip[0] & 15) * 4;
	if (h < 20 || get16(ip + 2) < h + 248 || get16(ip + 2) > n || checksum(ip, h, 0))
		return 0;
	const uint8_t *udp = ip + h, *b = udp + 8;
	unsigned len = get16(udp + 4);
	if (get16(udp) != 67 || get16(udp + 2) != 68 || len < 248 || h + len > get16(ip + 2))
		return 0;
	unsigned pseudo = get16(ip + 12) + get16(ip + 14) + get16(ip + 16) + get16(ip + 18) + 17 + len;
	if (get16(udp + 6) && checksum(udp, len, pseudo))
		return 0;
	if (b[0] != 2 || b[1] != 1 || b[2] != 6 || get32(b + 4) != p.xid ||
	    memcmp(b + 28, p.mac, 6) || get32(b + 236) != 0x63825363)
		return 0;
	struct pan_lease lease = p.lease;
	unsigned message = 0;
	uint32_t server = 0;
	const uint8_t *end = udp + len;
	for (const uint8_t *o = b + 240; o < end;) {
		unsigned code = *o++;
		if (code == 255)
			break;
		if (!code)
			continue;
		if (o == end)
			return 0;
		unsigned size = *o++;
		if ((size_t)(end - o) < size)
			return 0;
		if (code == 53 && size == 1)
			message = *o;
		else if (code == 54 && size == 4)
			server = get32(o);
		else if (code == 1 && size == 4)
			lease.mask = get32(o);
		else if (code == 3 && size >= 4)
			lease.router = get32(o);
		else if (code == 6 && size >= 4)
			lease.dns = get32(o);
		else if (code == 51 && size == 4)
			lease.seconds = get32(o);
		o += size;
	}
	if (!server || (p.state != DISCOVER && p.lease.server != server))
		return 0;
	if (message == 6 && p.state != DISCOVER)
		return -EADDRNOTAVAIL;
	lease.server = server;
	lease.address = get32(b + 16);
	if (!lease.address || lease.address >= 0xe0000000 || lease.address >> 24 == 127)
		return 0;
	if (message == 2 && p.state == DISCOVER) {
		p.lease = lease;
		transition(REQUEST);
		return 0;
	}
	if (message != 5 || p.state == DISCOVER || lease.address != p.lease.address)
		return 0;
	if (!lease.router || !lease.mask || (~lease.mask & (~lease.mask + 1u)) ||
	    ((lease.address ^ lease.router) & lease.mask) || lease.address == lease.router)
		return -EPROTO;
	if (!lease.dns)
		lease.dns = lease.router;
	if (!lease.seconds)
		lease.seconds = 3600;
	if (p.state == RENEW) {
		if (lease.router != p.lease.router || lease.mask != p.lease.mask || lease.dns != p.lease.dns)
			return -ENETRESET;
	} else {
		int rc = pan_net_open(p.mac, &lease);
		if (rc < 0)
			return rc;
	}
	p.lease = lease;
	transition(BOUND);
	p.next = pan_net_time_ms() + (uint64_t)lease.seconds * 500;
	p.expires = p.next + (uint64_t)lease.seconds * 500;
	return 0;
}

static int answer(struct reply r) {
	if (p.replies == REPLIES)
		return -ENOBUFS;
	p.reply[(p.first_reply + p.replies++) % REPLIES] = r;
	return 0;
}

static int control(const uint8_t *b, size_t n) {
	if (!n)
		return -EPROTO;
	if (p.host && *b == 1) {
		if (p.state != SETUP || n != 6 || b[1] != 2 || get16(b + 2) != 0x1116 ||
		    get16(b + 4) != 0x1115)
			return -ECONNREFUSED;
		p.lease = (struct pan_lease){.address = PHONE_IP, .mask = 0xffffff00u,
		    .router = p.reverse ? PC_IP : 0, .dns = p.reverse ? PC_IP : 0};
		int rc = pan_net_open(p.mac, &p.lease);
		if (rc)
			return rc;
		transition(BOUND);
		p.next = p.expires = UINT64_MAX;
		return answer((struct reply){4, {1, 2}});
	}
	if (*b == 2 && !p.host) {
		if (p.state != SETUP || n < 3 || get16(b + 1))
			return -ECONNREFUSED;
		transition(DISCOVER);
		return 0;
	}
	if (*b == 0 || *b == 4 || *b == 6)
		return 0;
	if (*b != 3 && *b != 5)
		return answer((struct reply){3, {1, 0, *b}});
	if (n < 3 || get16(b + 1) > n - 3)
		return -EPROTO;
	/* No filtering, clear is supported. */
	return answer((struct reply){4, {1, *b + 1, 0, get16(b + 1) ? 1 : 0}});
}

/* A reply of the stack's takes the slot its next frame goes to (-EAGAIN), and the radio may have no
 * room for the reply yet: replies wait in p.waiting, each behind its length. A frame is only dropped
 * once that is full, or while the stack has no buffers: none is left for a frame's first byte
 * (-ENOBUFS) or for its rest (-ENOMEM). */
static int deliver(size_t len) {
	for (;;) {
		int rc = pan_net_write(p.frame, len);
		if (rc == -ENOBUFS || rc == -ENOMEM) {
#ifdef FW89_DIAGNOSTICS
			if (++trace.no_buf == 1)
				printf("pan: TAP buffer error %d free=%u\n", rc, pan_net_buffers());
			trace.pending = true;
#endif
			return 0;
		}
		if (rc != -EAGAIN)
			return rc;
		size_t at = p.waiting_size + 2;
		int n = at < sizeof(p.waiting) ? pan_net_read(p.waiting + at, sizeof(p.waiting) - at) : 0;
		if (n <= 0) {
#ifdef FW89_DIAGNOSTICS
			if (++trace.queue_drop == 1)
				printf("pan: reply blocked queue=%u read=%d\n", (unsigned)p.waiting_size, n);
			trace.pending = true;
#endif
			return 0;
		}
		put16(p.waiting + at - 2, (unsigned)n);
		p.waiting_size = at + (size_t)n;
#ifdef FW89_DIAGNOSTICS
		if (trace.peak < p.waiting_size)
			trace.peak = (unsigned)p.waiting_size;
#endif
	}
}

int bt_pan_receive(const uint8_t *sdu, size_t len) {
	if (p.state == DOWN)
		return -ENOTCONN;
	if (!sdu || !len)
		return -EINVAL;
	unsigned type = *sdu & 127;
	bool more = (*sdu & 128) != 0;
	const uint8_t *b = sdu + 1, *end = sdu + len;
	if (type == 1)
		return control(b, len - 1);
	if (type > 4 || len < (type == 0 ? 15u : type == 2 ? 3u : 9u))
		return -EPROTO;
	bool dst = type == 0 || type == 4, src = type == 0 || type == 3;
	memcpy(p.frame, dst ? b : p.mac, 6);
	b += dst ? 6 : 0;
	memcpy(p.frame + 6, src ? b : p.nap, 6);
	b += src ? 6 : 0;
	unsigned proto = get16(b);
	put16(p.frame + 12, proto);
	b += 2;
	while (more) {
		if (end - b < 2 || b[1] > end - b - 2)
			return -EPROTO;
		more = (b[0] & 128) != 0;
		if (!(b[0] & 127)) {
			int rc = control(b + 2, b[1]);
			if (rc < 0)
				return rc;
		}
		b += 2 + b[1];
	}
	size_t size = end - b;
	if (size > PAN_FRAME - 14 || (proto != 0x0800 && proto != 0x0806))
		return 0;
	if (proto == 0x0800 && (p.state == DISCOVER || p.state == REQUEST || p.state == RENEW)) {
		int rc = dhcp_rx(b, size);
		if (rc < 0 || p.state != RENEW)
			return rc;
	}
	if (p.state < BOUND || size < (proto == 0x0806 ? 28u : 20u))
		return 0;
	if (p.host && proto == 0x0800 && serve_dhcp(b, size))
		return 0;
	memcpy(p.frame + 14, b, size);
#ifdef FW89_DIAGNOSTICS
	observe(p.frame, size + 14, true);
#endif
	return deliver(size + 14);
}

int bt_pan_next(uint8_t *out, size_t capacity) {
	if (p.state == DOWN)
		return -ENOTCONN;
	if (!out || capacity < PAN_FRAME + 1)
		return -EMSGSIZE;
	if (p.replies) {
		const struct reply *r = &p.reply[p.first_reply];
		memcpy(out, r->bytes, r->len);
		p.first_reply = (p.first_reply + 1) % REPLIES;
		p.replies--;
		return r->len;
	}
	if (p.dhcp_len) {
		memcpy(out, p.dhcp, p.dhcp_len);
		p.dhcp_len = 0;
		return sizeof(p.dhcp);
	}
	uint64_t now = pan_net_time_ms();
	if (p.state >= BOUND && now >= p.expires)
		return -ETIMEDOUT;
	if (p.state == BOUND && now >= p.next) {
		transition(RENEW);
		p.xid++;
	}
	if (p.state != BOUND && now >= p.next) {
		if (p.state != RENEW && p.attempts == 4)
			return -ETIMEDOUT;
		p.next = now + (1000u << (p.attempts < 4 ? p.attempts : 4));
		p.attempts++;
		if (p.state == SETUP) {
			static const uint8_t setup[] = {1, 1, 2, 0x11, 0x16, 0x11, 0x15};
			memcpy(out, setup, sizeof(setup));
			return sizeof(setup);
		}
		return dhcp_tx(out);
	}
	if (p.state < BOUND)
		return 0;
	out[0] = 0; /* general Ethernet frame */
	if (p.waiting_size) {
		unsigned size = get16(p.waiting);
		memcpy(out + 1, p.waiting + 2, size);
		p.waiting_size -= size + 2;
		memmove(p.waiting, p.waiting + size + 2, p.waiting_size);
#ifdef FW89_DIAGNOSTICS
		observe(out + 1, size, false);
#endif
		return (int)size + 1;
	}
	int n = pan_net_read(out + 1, PAN_FRAME);
#ifdef FW89_DIAGNOSTICS
	if (n > 0)
		observe(out + 1, (size_t)n, false);
#endif
	return n > 0 ? n + 1 : n;
}
