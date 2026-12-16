/* SPDX-License-Identifier: MIT */
/* Bluetooth Classic, one locally initiated ACL and one basic-mode BNEP channel.
 * Vol 2 Part E (HCI), Vol 3 Part A (L2CAP). The EL71 BRF6150 has six 339-byte
 * ACL buffers. Only transmit after a credit, including continuation packets. */
#include "link.h"
#include <bluetooth/pan.h>
#include <platform/bluetooth.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
	MTU = 1691, CID = 0x40, BNEP = 15, SIGNAL = 1,
	ACL_SIZE = 339, CREDITS = 6, NO_HANDLE = 0xffff,
	CREATE = 0x405, DISCONNECT = 0x406, CANCEL = 0x408, REJECT = 0x40a,
	KEY_REPLY = 0x40b, KEY_NEG = 0x40c, PIN = 0x40d, AUTH = 0x411, ENCRYPT = 0x413,
};
enum phase { PAGE, AUTHENTICATE, SECURE, CHANNEL, CONFIG, NETWORK, ONLINE };
struct link {
	struct bt_request *request;
	enum phase phase;
	uint32_t deadline;
	uint16_t handle, cid, mtu;
	unsigned credits;
	bool rx_ready, tx_ready, pan, active, closing;
	uint8_t rx[MTU + 4], tx[MTU + 4];
	size_t got, needed, sent, total;
	struct {
		uint8_t payload[48];
		uint8_t len;
	} signals[8];
	unsigned head, tail;
};

static uint16_t get(const uint8_t *p) {
	return p[0] | (p[1] << 8);
}
static void put(uint8_t *p, uint16_t n) {
	p[0] = n;
	p[1] = n >> 8;
}
static uint32_t tick(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec * 1000u + (uint32_t)t.tv_nsec / 1000000u;
}
static void delay(void) {
	struct timespec t = {.tv_nsec = 1000000};
	nanosleep(&t, NULL);
}

static void erase_pin(void *p, size_t size) {
	volatile uint8_t *v = p;
	while (size--)
		*v++ = 0;
}

static int send_cmd(unsigned op, const uint8_t *data, size_t n) {
	uint8_t packet[27] = {1, op & 255, op >> 8, n};
	if (n > sizeof(packet) - 4)
		return -EINVAL;
	memcpy(packet + 4, data, n);
	int rc = platform_bt_write(packet, n + 4);
	erase_pin(packet, sizeof(packet));
	return rc;
}

static int signal_send(struct link *l, unsigned code, unsigned id, const uint8_t *data, size_t n) {
	if (l->head - l->tail >= 8 || n > 44)
		return -ENOBUFS;
	unsigned i = l->head++ % 8;
	uint8_t *p = l->signals[i].payload;
	p[0] = code;
	p[1] = id;
	put(p + 2, n);
	memcpy(p + 4, data, n);
	l->signals[i].len = n + 4;
	return 0;
}

static int transmit(struct link *l) {
	if (!l->credits)
		return 0;
	if (l->sent == l->total) {
		uint16_t cid = SIGNAL;
		int len;
		if (l->tail != l->head) {
			unsigned i = l->tail++ % 8;
			len = l->signals[i].len;
			memcpy(l->tx + 4, l->signals[i].payload, len);
		} else if (l->pan) {
			cid = l->cid;
			len = bt_pan_next(l->tx + 4, MTU);
			if (len <= 0)
				return len;
		} else {
			return 0;
		}
		put(l->tx, len);
		put(l->tx + 2, cid);
		l->total = len + 4;
		l->sent = 0;
	}
	uint8_t frame[5 + ACL_SIZE] = {2};
	size_t n = l->total - l->sent;
	if (n > ACL_SIZE)
		n = ACL_SIZE;
	put(frame + 1, l->handle | (l->sent ? 0x1000 : 0x2000));
	put(frame + 3, n);
	memcpy(frame + 5, l->tx + l->sent, n);
	l->credits--;
	l->sent += n;
	return platform_bt_write(frame, n + 5);
}

static int configure(struct link *l, uint8_t id, const uint8_t *p, size_t n) {
	if (n < 4 || get(p) != CID || !l->cid || get(p + 2))
		return -EPROTO;
	uint16_t mtu = 672;
	for (size_t i = 4; i < n;) {
		if (i + 2 > n || i + 2 + p[i + 1] > n)
			return -EPROTO;
		if (p[i] == 1 && p[i + 1] == 2)
			mtu = get(p + i + 2);
		i += 2 + p[i + 1];
	}
	uint8_t rsp[10] = {0};
	put(rsp, l->cid);
	if (mtu < MTU) {
		put(rsp + 4, 1);
		rsp[6] = 1;
		rsp[7] = 2;
		put(rsp + 8, MTU);
		return signal_send(l, 5, id, rsp, 10);
	}
	l->mtu = mtu;
	l->tx_ready = true;
	return signal_send(l, 5, id, rsp, 6);
}

static int signal_one(struct link *l, uint8_t code, uint8_t id, const uint8_t *p, size_t n) {
	uint8_t r[12] = {0};
	switch (code) {
	case 1:
		return -EPROTONOSUPPORT;
	case 2: /* No incoming services yet. */
		if (n != 4)
			return -EPROTO;
		put(r + 2, get(p + 2));
		put(r + 4, 2);
		return signal_send(l, 3, id, r, 8);
	case 3:
		if (n != 8 || id != 1 || l->phase != CHANNEL || get(p + 2) != CID)
			return -EPROTO;
		if (get(p + 4) == 1)
			return 0;
		if (get(p + 4) || get(p) < 0x40)
			return -ECONNREFUSED;
		l->cid = get(p);
		l->phase = CONFIG;
		put(r, l->cid);
		r[4] = 1;
		r[5] = 2;
		put(r + 6, MTU);
		return signal_send(l, 4, 2, r, 8);
	case 4:
		return configure(l, id, p, n);
	case 5:
		if (n < 6 || id != 2 || get(p) != CID || l->phase != CONFIG)
			return -EPROTO;
		if (get(p + 4) == 4)
			return 0;
		if (get(p + 4) || get(p + 2))
			return -EPROTONOSUPPORT;
		l->rx_ready = true;
		return 0;
	case 6:
		return -ECONNRESET;
	case 8:
		if (n <= 44)
			return signal_send(l, 9, id, p, n);
		break;
	case 10:
		if (n != 2)
			return -EPROTO;
		put(r, get(p));
		if (get(p) == 2)
			return signal_send(l, 11, id, r, 8);
		put(r + 2, 1);
		return signal_send(l, 11, id, r, 4);
	}
	return signal_send(l, 1, id, r, 2);
}

static int channel_data(struct link *l, uint16_t cid, const uint8_t *p, size_t n) {
	if (cid == CID && l->pan)
		return bt_pan_receive(p, n);
	if (cid != SIGNAL)
		return 0;
	while (n) {
		if (n < 4 || !p[1] || get(p + 2) > n - 4)
			return -EPROTO;
		size_t bytes = get(p + 2);
		int rc = signal_one(l, p[0], p[1], p + 4, bytes);
		if (rc)
			return rc;
		n -= bytes + 4;
		p += bytes + 4;
	}
	if (!l->pan && l->rx_ready && l->tx_ready) {
		int rc = bt_pan_start(l->request->local, l->request->remote, l->mtu);
		if (rc)
			return rc;
		l->pan = true;
		l->phase = NETWORK;
		l->deadline = tick() + 35000;
	}
	return 0;
}

static int fragment(struct link *l, uint16_t flags, const uint8_t *p, size_t n) {
	if ((flags & 0xfff) != l->handle)
		return 0;
	if ((flags & 0x3000) != 0x1000) {
		if (n < 4 || get(p) > MTU || l->got)
			return -EPROTO;
		l->needed = get(p) + 4;
	} else if (!l->got) {
		return -EPROTO;
	}
	if (n > l->needed - l->got)
		return -EPROTO;
	memcpy(l->rx + l->got, p, n);
	l->got += n;
	if (l->got != l->needed)
		return 0;
	l->got = 0;
	return channel_data(l, get(l->rx + 2), l->rx + 4, l->needed - 4);
}

static int event(struct link *l, uint8_t code, const uint8_t *p, size_t n) {
	struct bt_request *req = l->request;
	uint8_t r[23] = {0};
	switch (code) {
	case 3: /* Connection Complete */
		if (n != 11 || p[0] || memcmp(p + 3, req->remote, 6) || p[9] != 1 || l->phase != PAGE)
			return -ECONNREFUSED;
		l->handle = get(p + 1);
		l->phase = AUTHENTICATE;
		l->deadline = tick() + 60000;
		bt_link_update(BT_PAIRING, NULL);
		put(r, l->handle);
		return send_cmd(AUTH, r, 2);
	case 4:
		if (n != 10)
			return -EPROTO;
		memcpy(r, p, 6);
		r[6] = 0x0f;
		return send_cmd(REJECT, r, 7);
	case 5:
		if (n == 4 && get(p + 1) == l->handle) {
			l->handle = NO_HANDLE;
			l->active = false;
			return -ECONNRESET;
		}
		break;
	case 6: /* Authentication Complete */
		if (n != 3 || p[0] || get(p + 1) != l->handle || l->phase != AUTHENTICATE)
			return -EACCES;
		l->phase = SECURE;
		put(r, l->handle);
		r[2] = 1;
		return send_cmd(ENCRYPT, r, 3);
	case 8: /* Encryption Change */
		if (n != 4 || p[0] || !p[3] || get(p + 1) != l->handle)
			return -EACCES;
		if (l->phase != SECURE)
			break;
		bt_link_update(BT_CONFIGURING, NULL);
		l->phase = CHANNEL;
		l->deadline = tick() + 15000;
		put(r, BNEP);
		put(r + 2, CID);
		return signal_send(l, 2, 1, r, 4);
	case 14:
		if (n >= 4 && p[3] && get(p + 1) != REJECT)
			return -EIO;
		break;
	case 15:
		if (n >= 4 && p[0] && get(p + 2) != REJECT)
			return -EIO;
		break;
	case 19:
		if (!n || n != 1u + 4u * p[0])
			return -EPROTO;
		for (unsigned i = 1; i < n; i += 4) {
			if (get(p + i) == l->handle) {
				l->credits += get(p + i + 2);
				if (l->credits > CREDITS)
					l->credits = CREDITS;
			}
		}
		break;
	case 24: /* Link Key Notification */
		if (n != 23 || memcmp(p, req->remote, 6))
			return -EACCES;
		memcpy(req->key, p + 6, 16);
		req->bonded = true;
		break;
	case 22: /* PIN Code Request */
	case 23: /* Link Key Request */
		if (n != 6 || memcmp(p, req->remote, 6) || l->phase != AUTHENTICATE)
			return -EACCES;
		if (code == 23) {
			if (!req->bonded)
				return send_cmd(KEY_NEG, p, 6);
			memcpy(r, p, 6);
			memcpy(r + 6, req->key, 16);
			int result = send_cmd(KEY_REPLY, r, 22);
			erase_pin(r, sizeof(r));
			return result;
		}
		memcpy(r, p, 6);
		r[6] = strlen(req->pin);
		if (!r[6])
			return -EACCES;
		memcpy(r + 7, req->pin, r[6]);
		erase_pin(req->pin, sizeof(req->pin));
		int rc = send_cmd(PIN, r, sizeof(r));
		erase_pin(r, sizeof(r));
		return rc;
	}
	return 0;
}

/* Read a whole H4 frame once a type byte is available. */
static int read_frame(struct link *l) {
	uint8_t frame[ACL_SIZE + 5];
	int rc = platform_bt_read(frame, 1);
	if (rc <= 0)
		return rc;
	if (frame[0] != 2 && frame[0] != 4)
		return -EPROTO;
	unsigned hdr = frame[0] == 2 ? 5 : 3;
	unsigned total = hdr, at = 1;
	uint32_t deadline = tick() + 500;
	while (at < total) {
		rc = platform_bt_read(frame + at, total - at);
		if (rc < 0)
			return rc;
		if (!rc) {
			if ((int32_t)(tick() - deadline) >= 0)
				return -ETIMEDOUT;
			delay();
			continue;
		}
		at += rc;
		if (at == hdr) {
			total += hdr == 5 ? get(frame + 3) : frame[2];
			if (total > sizeof(frame))
				return -EMSGSIZE;
		}
	}
	if (l->closing) {
		if (hdr == 3 && frame[1] == 5 && frame[2] == 4 && get(frame + 4) == l->handle)
			l->active = false;
		if (hdr == 3 && frame[1] == 3 && frame[2] == 11 &&
		    !memcmp(frame + 6, l->request->remote, 6)) {
			/* A peer can finish paging just as we cancel it. */
			if (frame[3]) {
				l->active = false;
			} else {
				l->handle = get(frame + 4);
				uint8_t disc[] = {frame[4], frame[5], 0x13};
				send_cmd(DISCONNECT, disc, sizeof(disc));
			}
		}
		return 1;
	}
	rc = hdr == 5 ? fragment(l, get(frame + 1), frame + hdr, total - hdr)
	              : event(l, frame[1], frame + hdr, total - hdr);
	return rc ? rc : 1;
}

int bt_link_run(struct bt_request *req) {
	if (bt_link_cancelled())
		return 0;
	struct link *l = calloc(1, sizeof(*l));
	if (!l)
		return -ENOMEM;
	l->request = req;
	l->handle = NO_HANDLE;
	l->credits = CREDITS;
	l->deadline = tick() + 15000;
	uint8_t create[13] = {0};
	memcpy(create, req->remote, 6);
	put(create + 6, 0xcc18);
	create[8] = 1;
	create[12] = 1;
	int rc = send_cmd(CREATE, create, sizeof(create));
	l->active = !rc;
	while (!rc && !bt_link_cancelled()) {
		int received = read_frame(l);
		if (received < 0) {
			rc = received;
			break;
		}
		if (l->phase != ONLINE && (int32_t)(tick() - l->deadline) >= 0) {
			rc = -ETIMEDOUT;
			break;
		}
		if (l->phase == NETWORK) {
			char ip[16];
			rc = bt_pan_ipv4(ip);
			if (rc < 0)
				break;
			if (rc > 0) {
				bt_link_update(BT_CONNECTED, ip);
				l->phase = ONLINE;
			}
		}
		rc = transmit(l);
		if (!received)
			delay();
	}
	if (rc)
		printf("bluetooth: link phase %u error %d\n", (unsigned)l->phase, rc);
	if (l->pan)
		bt_pan_stop();
	if (l->active) {
		l->closing = true;
		if (l->handle != NO_HANDLE) {
			uint8_t disc[] = {0, 0, 0x13};
			put(disc, l->handle);
			send_cmd(DISCONNECT, disc, sizeof(disc));
		} else {
			send_cmd(CANCEL, req->remote, 6);
		}
		uint32_t deadline = tick() + 500;
		while (l->active && (int32_t)(tick() - deadline) < 0) {
			int n = read_frame(l);
			if (n < 0)
				break;
			if (!n)
				delay();
		}
	}
	free(l);
	return rc;
}
