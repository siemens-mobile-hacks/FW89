/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <bluetooth/pan.h>
#include <platform/pan_net.h>

static const uint8_t local[] = {1, 2, 3, 4, 5, 6}, peer[] = {7, 8, 9, 10, 11, 12};
static const uint8_t mac[] = {6, 5, 4, 3, 2, 1}, nap[] = {12, 11, 10, 9, 8, 7};
static uint64_t now;
static bool active, tx;
static uint8_t out[1691], frame[PAN_FRAME], offer[343];
static size_t frame_size;
/* reply: the size of the stack's answer to a frame; slot: the one it holds, by its frame's last byte. */
static size_t reply, slot_size;
static uint8_t slot, taken;
static int open_rc, write_rc;
static unsigned available = 88;
static char logbuf[1024];

int pan_test_printf(const char *fmt, ...) {
	va_list args;
	va_start(args, fmt);
	size_t n = strlen(logbuf);
	int rc = vsnprintf(logbuf + n, sizeof(logbuf) - n, fmt, args);
	va_end(args);
	assert(rc >= 0 && (size_t)rc < sizeof(logbuf) - n);
	return rc;
}

unsigned pan_net_buffers(void) {
	return available;
}

uint64_t pan_net_time_ms(void) {
	return now;
}

int pan_net_open(const uint8_t addr[6], const struct pan_lease *l) {
	assert(!active && !memcmp(addr, mac, 6));
	assert(l->address == 0xc0a82c02 && l->router == 0xc0a82c01 && l->mask == 0xffffff00);
	assert(l->dns == l->server && l->server == l->router && l->seconds == 600);
	active = open_rc == 0;
	return open_rc;
}

void pan_net_close(void) {
	assert(active);
	active = false;
}

int pan_net_write(const uint8_t *data, size_t len) {
	assert(active && len <= sizeof(frame));
	if (write_rc)
		return write_rc;
	if (slot)
		return -EAGAIN;
	if (reply) {
		taken = slot = data[len - 1];
		slot_size = reply;
	}
	memcpy(frame, data, len);
	frame_size = len;
	return 0;
}

int pan_net_read(uint8_t *data, size_t capacity) {
	assert(active);
	if (slot) {
		if (capacity < slot_size)
			return -EINVAL;
		memset(data, slot, slot_size);
		slot = 0;
		return (int)slot_size;
	}
	if (!tx)
		return 0;
	tx = false;
	assert(frame_size <= capacity);
	memcpy(data, frame, frame_size);
	return (int)frame_size;
}

static int next(void) {
	return bt_pan_next(out, sizeof(out));
}

static void prepare(void) {
	static const uint8_t setup[] = {1, 1, 2, 0x11, 0x16, 0x11, 0x15};
	static const uint8_t success[] = {1, 2, 0, 0};
	assert(bt_pan_start(local, peer, 1691) == 0);
	assert(bt_pan_start(local, peer, 1691) == -EBUSY);
	assert(bt_pan_next(out, 100) == -EMSGSIZE);
	assert(next() == 7 && !memcmp(out, setup, sizeof(setup)));
	assert(next() == 0);
	assert(!bt_pan_receive(success, sizeof(success)));
	assert(next() == 343 && !memcmp(out + 7, mac, 6) && out[13] == 8);
	assert(out[43] == 1 && out[43 + 242] == 1);
}

static void make_offer(unsigned type) {
	/* Convert the current DHCP message into the NAP's general Ethernet reply. */
	memcpy(offer, out, sizeof(offer));
	memcpy(offer + 1, mac, 6);
	memcpy(offer + 7, nap, 6);
	uint8_t *ip = offer + 15, *udp = ip + 20, *b = udp + 8;
	ip[10] = ip[11] = 0;
	memcpy(ip + 12, (uint8_t[]){192, 168, 44, 1}, 4);
	unsigned sum = 0;
	for (int i = 0; i < 20; i += 2)
		sum += ip[i] * 256 + ip[i + 1];
	while (sum >> 16)
		sum = (sum & 65535) + (sum >> 16);
	ip[10] = ~sum >> 8;
	ip[11] = ~sum;
	udp[1] = 67;
	udp[3] = 68;
	b[0] = 2;
	memcpy(b + 16, (uint8_t[]){192, 168, 44, 2}, 4);
	uint8_t options[] = {53, 1, type, 54, 4, 192, 168, 44, 1, 1, 4, 255, 255, 255, 0,
	                     3, 4, 192, 168, 44, 1, 6, 4, 192, 168, 44, 1, 51, 4, 0, 0, 2, 88, 255};
	memcpy(b + 240, options, sizeof(options));
}

static void request(void) {
	make_offer(2);
	for (size_t n = 0; n < sizeof(offer); n++)
		bt_pan_receive(offer, n);
	assert(next() == 0);
	offer[47] ^= 1;
	assert(!bt_pan_receive(offer, sizeof(offer)) && next() == 0);
	offer[47] ^= 1;
	offer[43 + 244] = 255;
	assert(!bt_pan_receive(offer, sizeof(offer)) && next() == 0);
	offer[43 + 244] = 4;
	assert(!bt_pan_receive(offer, sizeof(offer)));
	assert(next() == 343 && out[43 + 242] == 3 && out[43 + 252] == 50);
	make_offer(5);
}

static void packets(void) {
	for (int type = 0; type <= 4; type++) {
		if (type == 1)
			continue;
		uint8_t b[80] = {type};
		unsigned at = 1;
		if (type == 0 || type == 4) {
			memcpy(b + at, mac, 6);
			at += 6;
		}
		if (type == 0 || type == 3) {
			memcpy(b + at, nap, 6);
			at += 6;
		}
		b[at++] = 8;
		b[at++] = 6;
		for (unsigned len = 0; len < at; len++)
			assert(bt_pan_receive(b, len) < 0);
		assert(!bt_pan_receive(b, at + 28));
		assert(frame_size == 42 && !memcmp(frame, mac, 6) && !memcmp(frame + 6, nap, 6));
		assert(frame[12] == 8 && frame[13] == 6);
	}
	tx = true;
	assert(next() == 43 && out[0] == 0 && !memcmp(out + 1, frame, frame_size));
	uint8_t extension[33] = {0x82, 8, 6, 1, 0};
	assert(!bt_pan_receive(extension, sizeof(extension)) && frame_size == 42);
	extension[4] = 99;
	assert(bt_pan_receive(extension, sizeof(extension)) == -EPROTO);
	uint8_t filter[] = {1, 3, 0, 0};
	assert(!bt_pan_receive(filter, sizeof(filter)));
	assert(next() == 4 && !memcmp(out, (uint8_t[]){1, 4, 0, 0}, 4));
	/* Each control message gets its answer, in order, however late the radio takes them. */
	uint8_t both[] = {1, 5, 0, 1, 9};
	uint8_t unknown[] = {1, 77};
	for (int round = 0; round < 3; round++) {
		assert(!bt_pan_receive(filter, sizeof(filter)) && !bt_pan_receive(both, sizeof(both)));
		assert(!bt_pan_receive(unknown, sizeof(unknown)));
		assert(next() == 4 && !memcmp(out, (uint8_t[]){1, 4, 0, 0}, 4));
		assert(next() == 4 && !memcmp(out, (uint8_t[]){1, 6, 0, 1}, 4));
		assert(next() == 3 && !memcmp(out, (uint8_t[]){1, 0, 77}, 3));
	}
	assert(!next());
	/* One that could not be answered ends the link. */
	int rc = 0, taken_in = 0;
	while (taken_in < 100 && !(rc = bt_pan_receive(filter, sizeof(filter))))
		taken_in++;
	assert(rc == -ENOBUFS);
	while (taken_in--)
		assert(next() == 4 && out[1] == 4);
	assert(!next());
}

/* While the radio takes nothing, the stack's replies wait here and its slot stays free for what comes
 * in; frames are dropped once there is no room for a reply. */
static void burst(void) {
	enum { REPLY = 54, ROOM = (2 + PAN_FRAME) / (2 + REPLY) };
	uint8_t sdu[60] = {0};
	memcpy(sdu + 1, mac, 6);
	memcpy(sdu + 7, nap, 6);
	sdu[13] = 8;
	reply = REPLY;
	for (uint8_t i = 1; i <= ROOM + 3; i++) {
		sdu[59] = i;
		assert(!bt_pan_receive(sdu, sizeof(sdu)));
		/* The slot holds one reply beside the queue's. */
		assert(taken == (i <= ROOM + 1 ? i : ROOM + 1));
	}
	reply = 0;
	for (int i = 1; i <= ROOM + 1; i++)
		assert(next() == 1 + REPLY && out[1] == i && out[REPLY] == i);
	assert(!next() && !slot);
}

/* A frame for which the stack has no buffers is lost, and the link stays. */
static void no_buffers(void) {
	uint8_t sdu[60] = {0};
	memcpy(sdu + 1, mac, 6);
	memcpy(sdu + 7, nap, 6);
	sdu[13] = 8;
	for (int i = 0; i < 2; i++) {
		write_rc = i ? -ENOMEM : -ENOBUFS;
		assert(!bt_pan_receive(sdu, sizeof(sdu)) && !next());
	}
	write_rc = 0;
	assert(!bt_pan_receive(sdu, sizeof(sdu)) && frame_size == 59);
}

static void tcp(bool rx, unsigned flags, unsigned offset, unsigned bytes, unsigned window) {
	uint8_t sdu[1515] = {0};
	uint8_t *ip = sdu + 15, *t = ip + 20;
	sdu[13] = 8;
	ip[0] = 0x45;
	ip[2] = (40 + bytes) >> 8;
	ip[3] = 40 + bytes;
	ip[9] = 6;
	ip[rx ? 15 : 19] = 42;
	t[rx ? 0 : 2] = 1;
	t[rx ? 1 : 3] = 187;
	t[rx ? 3 : 1] = 33;
	/* Cross the TCP sequence wrap during the transfer. */
	uint32_t seq = 0xfffff000u + offset;
	for (int i = 0; i < 4; i++)
		t[(rx ? 4 : 8) + i] = seq >> (24 - 8 * i);
	t[12] = 0x50;
	t[13] = flags;
	t[14] = window >> 8;
	t[15] = window;
	if (rx) {
		assert(!bt_pan_receive(sdu, 55 + bytes));
	} else {
		frame_size = 54;
		memcpy(frame, sdu + 1, frame_size);
		tx = true;
		assert(next() == 55 && !memcmp(out, sdu, 55));
	}
}

static void download(void) {
	tcp(true, 0x12, 0, 0, 0);
	for (unsigned i = 1; i <= 556000; i += 1000) {
		tcp(true, 16, i, 1000, 0);
		tcp(false, 16, i + 1000, 0, 8192);
	}
	available = 0;
	write_rc = -ENOBUFS;
	tcp(true, 16, 556001, 680, 0);
	write_rc = 0;
	available = 77;
	tcp(true, 16, 557001, 1000, 0);
	tcp(false, 16, 556001, 0, 0);
	burst();
	assert(strstr(logbuf, "TAP buffer error") && strstr(logbuf, "free=0"));
	assert(strstr(logbuf, "reply blocked queue=1512"));
	logbuf[0] = 0;
	now += 4999;
	bt_pan_trace(0);
	assert(!logbuf[0]);
	now++;
	bt_pan_trace(0);
	assert(strstr(logbuf, "rx-end=558000 ack=556000 acks=557 repeats=1 window=0 zero=1 ahead=1"));
	assert(strstr(logbuf, "peak=1512 queue-drop=2 no-buf=1 free-min=0 free=77 credits=0"));
	logbuf[0] = 0;
	bt_pan_trace(0);
	assert(!logbuf[0]);
	tcp(true, 17, 556001, 680, 0);
	tcp(false, 16, 556682, 0, 8192);
	now += 5000;
	bt_pan_trace(6);
	assert(strstr(logbuf, "ack=556681 ") && strstr(logbuf, "window=8192 "));
	assert(strstr(logbuf, "behind=1 fin=1 rst=0"));
	logbuf[0] = 0;
	tcp(true, 0x12, 0, 0, 0);
	now += 5000;
	bt_pan_trace(6);
	assert(!logbuf[0]);
}

int main(void) {
	char ip[16];
	assert(bt_pan_start(local, peer, 128) == -EINVAL);
	assert(next() == -ENOTCONN);
	prepare();
	assert(!bt_pan_ipv4(ip));
	request();
	assert(!bt_pan_receive(offer, sizeof(offer)));
	assert(active && bt_pan_ipv4(ip) && !strcmp(ip, "192.168.44.2"));
	packets();
	download();
	no_buffers();
	now = 300000;
	assert(next() == 343 && out[43 + 12] == 192);
	make_offer(5);
	assert(!bt_pan_receive(offer, sizeof(offer)));
	now = 600000;
	assert(next() == 343);
	now = 900000;
	assert(next() == -ETIMEDOUT);
	bt_pan_stop();
	assert(!active && !bt_pan_ipv4(ip));
	prepare();
	request();
	open_rc = -ENOSPC;
	assert(bt_pan_receive(offer, sizeof(offer)) == -ENOSPC);
	bt_pan_stop();
	assert(!active);
	prepare();
	request();
	offer[43 + 242] = 6;
	assert(bt_pan_receive(offer, sizeof(offer)) == -EADDRNOTAVAIL);
	bt_pan_stop();
	assert(!active);
	prepare();
	for (int i = 0; i < 3; i++) {
		now += 10000;
		assert(next() == 343);
	}
	now += 10000;
	assert(next() == -ETIMEDOUT);
	bt_pan_stop();
	puts("PASS");
	return 0;
}
