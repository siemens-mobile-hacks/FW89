/* SPDX-License-Identifier: MIT */
/* One worker owns H4 from reset through power-down. UI calls only touch the snapshot. */
#include "link.h"
#include <platform/paths.h>
#include <platform/ssh.h>
#include <safefile/safefile.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PAN_FILE
#define PAN_FILE FW89_VAR_SETTINGS "/pan"
#endif
#include <platform/bluetooth.h>
#include <platform/board.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum {
	INQUIRY = 0x0401, REMOTE_NAME = 0x0419,
	RESET = 0x0c03, WRITE_NAME = 0x0c13, WRITE_SCAN = 0x0c1a, WRITE_CLASS = 0x0c24,
	READ_VERSION = 0x1001, READ_ADDRESS = 0x1009,
	INQUIRY_DONE = 1, RESULT = 2, CONNECTION_REQUEST = 4, NAME_DONE = 7, COMPLETE = 14, STATUS = 15,
	RESULT_RSSI = 0x22, EXTENDED_RESULT = 0x2f,
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct bluetooth_status snapshot;
static struct bt_request request;
struct bond {
	uint8_t version, local[6], remote[6], key[16];
};

static struct bond saved;
static bool restore;

static void forget(void) {
	restore = false;
	memset(&saved, 0, sizeof(saved));
	if (unlink(PAN_FILE) && errno != ENOENT)
		puts("bluetooth: cannot remove PAN settings");
}

static void remember(void) {
	if (!request.bonded)
		return;
	struct bond b = {.version = 1};
	memcpy(b.local, request.local, 6);
	memcpy(b.remote, request.remote, 6);
	memcpy(b.key, request.key, 16);
	if (!memcmp(&b, &saved, sizeof(b)))
		return;
	safefile_mkdirs(FW89_VAR_SETTINGS);
	if (safefile_replace(PAN_FILE, &b, sizeof(b)))
		puts("bluetooth: cannot save PAN settings");
	else
		saved = b;
}

static uint8_t detected[8][6];

bool bt_link_cancelled(void) {
	pthread_mutex_lock(&lock);
	bool cancel = snapshot.state == BT_STOPPING || snapshot.link == BT_DISCONNECTING;
	pthread_mutex_unlock(&lock);
	return cancel;
}

void bt_link_update(enum bt_link link, const char *ip) {
	pthread_mutex_lock(&lock);
	if (snapshot.link != BT_DISCONNECTING && snapshot.state != BT_STOPPING) {
		if (link == BT_CONNECTED)
			remember();
		snapshot.link = link;
		if (ip)
			snprintf(snapshot.ip, sizeof(snapshot.ip), "%s", ip);
	}
	pthread_mutex_unlock(&lock);
}

static bool pending(void) {
	pthread_mutex_lock(&lock);
	bool active = snapshot.link == BT_CONNECTING || snapshot.link == BT_DISCONNECTING;
	pthread_mutex_unlock(&lock);
	return active;
}

struct packet {
	uint8_t event;
	uint8_t len;
	uint8_t data[255];
};

struct peer {
	uint8_t addr[6];
	uint8_t repetition;
	uint8_t clock[2];
};

bool bluetooth_supported(void) {
	/* Every phone with the BRF6150 (doc/hw/bluetooth.md, "Connections"). */
	const char *board = platform_board_name();
	return strcmp(board, "el71") == 0 || strcmp(board, "e71") == 0 ||
	       strcmp(board, "s75") == 0 || strcmp(board, "s68") == 0;
}

void bluetooth_status(struct bluetooth_status *out) {
	pthread_mutex_lock(&lock);
	snapshot.ssh = platform_ssh_running();
	*out = snapshot;
	pthread_mutex_unlock(&lock);
}

static enum bt_state state(void) {
	pthread_mutex_lock(&lock);
	enum bt_state s = snapshot.state;
	pthread_mutex_unlock(&lock);
	return s;
}

static uint32_t now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec * 1000u + (uint32_t)t.tv_nsec / 1000000u;
}

static void pause_ms(unsigned ms) {
	struct timespec delay = {.tv_nsec = ms * 1000000L};
	nanosleep(&delay, NULL);
}

static void address(char out[18], const uint8_t *a) {
	snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
}

static int read_bytes(uint8_t *p, size_t size, uint32_t deadline, bool closing) {
	while (size) {
		if (!closing && state() == BT_STOPPING)
			return -ECANCELED;
		if ((int32_t)(now() - deadline) >= 0)
			return -ETIMEDOUT;
		int n = platform_bt_read(p, size);
		if (n < 0)
			return n;
		if (!n) {
			pause_ms(1);
			continue;
		}
		size -= n;
		p += n;
	}
	return 0;
}

/* Page scan permits remote name requests. Refuse all incoming links until
 * FW89 has an explicit authorization flow. Only the worker reads events. */
static int receive(struct packet *p, uint32_t deadline, bool closing, bool idle) {
	uint8_t h[3];
	int rc;
	if (idle) {
		rc = platform_bt_read(h, 1);
		if (rc <= 0)
			return rc < 0 ? rc : -EAGAIN;
	}
	rc = read_bytes(h + idle, sizeof(h) - idle, deadline, closing);
	if (rc)
		return rc;
	if (h[0] != 4) {
		uint8_t more[16];
		int n = platform_bt_read(more, sizeof(more));
		printf("bluetooth: not an H4 event: %02x %02x %02x +", h[0], h[1], h[2]);
		for (int i = 0; i < n; i++)
			printf(" %02x", more[i]);
		printf("\n");
		return -EPROTO;
	}
	p->event = h[1];
	p->len = h[2];
	rc = read_bytes(p->data, p->len, deadline, closing);
	if (!rc && p->event == CONNECTION_REQUEST && p->len == 10) {
		uint8_t reject[] = {1, 0x0a, 0x04, 7, 0, 0, 0, 0, 0, 0, 0x0f};
		memcpy(reject + 4, p->data, 6);
		rc = platform_bt_write(reject, sizeof(reject));
	}
	return rc;
}

static int command(unsigned op, const uint8_t *params, uint8_t len, struct packet *reply) {
	uint8_t cmd[259] = {1, op & 255, op >> 8, len};
	if (len)
		memcpy(cmd + 4, params, len);
	int rc = platform_bt_write(cmd, 4u + len);
	bool closing = op == WRITE_SCAN && params[0] == 0;
	uint32_t deadline = now() + (closing ? 300 : 2500);
	while (!rc) {
		rc = receive(reply, deadline, closing, false);
		if (rc)
			break;
		bool status = reply->event == STATUS;
		if (!status && reply->event != COMPLETE)
			continue;
		if (reply->len < 4) {
			printf("bluetooth: cmd %04x short event %u len %u\n", op, reply->event, reply->len);
			return -EPROTO;
		}
		const uint8_t *a = reply->data + (status ? 2 : 1);
		if ((a[0] | ((unsigned)a[1] << 8)) == op) {
			uint8_t code = reply->data[status ? 0 : 3];
			if (code)
				printf("bluetooth: cmd %04x %s hci status 0x%02x\n", op,
				       status ? "command-status" : "complete", code);
			return code ? -EIO : 0;
		}
		printf("bluetooth: cmd %04x got reply for %04x\n", op, a[0] | ((unsigned)a[1] << 8));
	}
	if (rc)
		printf("bluetooth: cmd %04x failed %d\n", op, rc);
	return rc;
}

/* Informational: a controller that refuses it still starts. */
static void version(char *out, size_t size) {
	struct packet p;
	snprintf(out, size, "unknown");
	if (command(READ_VERSION, NULL, 0, &p) || p.event != COMPLETE || p.len != 12)
		return;
	const uint8_t *v = p.data + 4;
	snprintf(out, size, "hci=%u rev=0x%04x lmp=%u sub=0x%04x mfr=%u", v[0], v[1] | v[2] << 8, v[3],
	         v[6] | v[7] << 8, v[4] | v[5] << 8);
}

/* The board's name in capitals: the local name is "FW89 <EL71|E71|S75|S68>". */
static const char *local_name(const char *board) {
	static char name[8];
	for (size_t i = 0; i < sizeof(name) - 1 && board[i]; i++)
		name[i] = (char)(board[i] >= 'a' && board[i] <= 'z' ? board[i] - 'a' + 'A' : board[i]);
	name[strlen(board) < sizeof(name) - 1 ? strlen(board) : sizeof(name) - 1] = '\0';
	return name;
}

/* Logs one line with the result, for the release image's dmesg.log. */
static int setup(void) {
	struct packet p;
	static uint8_t name[248];
	static const uint8_t phone[] = {4, 2, 0};
	static const uint8_t inquiry_scan = 3;
	const char *step = "hci-reset";
	char addr[18] = "", ver[64] = "";
	snprintf((char *)name, sizeof(name), "FW89 %s", local_name(platform_board_name()));
	int rc = command(RESET, NULL, 0, &p);
	printf("bluetooth: hci reset %d\n", rc);
	if (!rc) {
		version(ver, sizeof(ver));
		step = "read-address";
		rc = command(READ_ADDRESS, NULL, 0, &p);
	}
	if (!rc && (p.event != COMPLETE || p.len != 10)) {
		printf("bluetooth: read address event %u len %u\n", p.event, p.len);
		rc = -EPROTO;
	}
	if (!rc) {
		address(addr, p.data + 4);
		pthread_mutex_lock(&lock);
		memcpy(snapshot.address, addr, sizeof(addr));
		memcpy(request.local, p.data + 4, 6);
		pthread_mutex_unlock(&lock);
		step = "write-name";
		rc = command(WRITE_NAME, name, sizeof(name), &p);
	}
	if (!rc) {
		step = "write-class";
		rc = command(WRITE_CLASS, phone, sizeof(phone), &p);
	}
	if (!rc) {
		step = "write-scan";
		rc = command(WRITE_SCAN, &inquiry_scan, 1, &p);
	}
	printf("bluetooth: setup %d\n", rc);
	if (rc)
		printf("bluetooth: start failed board=%s step=%s error=%d\n", platform_board_name(), step, rc);
	else
		printf("bluetooth: controller ready board=%s bdaddr=%s %s\n", platform_board_name(), addr, ver);
	return rc;
}

static void found(struct peer *peers, const struct packet *p) {
	/* Standard results have three repetition/reserved bytes. RSSI replaces one. */
	unsigned stride = p->event == EXTENDED_RESULT ? 254 : 14;
	if (!p->len || 1u + p->data[0] * stride != p->len)
		return;
	for (unsigned i = 0; i < p->data[0]; i++) {
		const uint8_t *r = p->data + 1 + i * stride;
		pthread_mutex_lock(&lock);
		unsigned n = snapshot.count, j = 0;
		while (j < n && memcmp(peers[j].addr, r, 6))
			j++;
		if (j == n && n < 8) {
			memcpy(peers[n].addr, r, 6);
			peers[n].repetition = r[6];
			memcpy(peers[n].clock, r + (p->event == RESULT ? 12 : 11), 2);
			address(snapshot.devices[n].address, r);
			memcpy(detected[n], r, 6);
			snapshot.count++;
		}
		pthread_mutex_unlock(&lock);
	}
}

static int resolve(unsigned i, const struct peer *peer) {
	uint8_t req[10];
	memcpy(req, peer->addr, 6);
	req[6] = peer->repetition;
	req[7] = 0;
	req[8] = peer->clock[0];
	req[9] = peer->clock[1] | 0x80;
	struct packet p;
	int rc = command(REMOTE_NAME, req, sizeof(req), &p);
	uint32_t deadline = now() + 6500;
	while (!rc) {
		rc = receive(&p, deadline, false, false);
		if (rc || p.event != NAME_DONE || p.len < 7 || memcmp(p.data + 1, req, 6))
			continue;
		if (p.data[0])
			return 0;
		pthread_mutex_lock(&lock);
		char *s = snapshot.devices[i].name;
		size_t n = 0;
		while (n < 63 && n + 7 < p.len && p.data[n + 7]) {
			uint8_t c = p.data[n + 7];
			s[n++] = c < 32 || c == 127 ? ' ' : (char)c;
		}
		s[n] = 0;
		pthread_mutex_unlock(&lock);
		break;
	}
	return rc;
}

static int discover(void) {
	const uint8_t giac[] = {0x33, 0x8b, 0x9e, 4, 8};
	struct packet p;
	struct peer peers[8];
	int rc = command(INQUIRY, giac, sizeof(giac), &p);
	uint32_t deadline = now() + 8000;
	while (!rc) {
		rc = receive(&p, deadline, false, false);
		if (rc)
			break;
		if (p.event == RESULT || p.event == RESULT_RSSI || p.event == EXTENDED_RESULT)
			found(peers, &p);
		if (p.event == INQUIRY_DONE) {
			if (p.len != 1 || p.data[0])
				return -EIO;
			pthread_mutex_lock(&lock);
			unsigned count = snapshot.count;
			pthread_mutex_unlock(&lock);
			for (unsigned i = 0; i < count; i++) {
				rc = resolve(i, peers + i);
				if (rc)
					break;
			}
			break;
		}
	}
	return rc;
}

static void *worker(void *arg) {
	(void)arg;
	printf("bluetooth: power on\n");
	int rc = platform_bt_open();
	printf("bluetooth: transport open %d\n", rc);
	if (rc)
		printf("bluetooth: start failed board=%s step=transport error=%d\n", platform_board_name(), rc);
	else
		rc = setup();
	while (!rc) {
		pthread_mutex_lock(&lock);
		if (snapshot.state != BT_STOPPING) {
			if (restore && !memcmp(saved.local, request.local, 6)) {
				memcpy(request.remote, saved.remote, 6);
				memcpy(request.key, saved.key, 16);
				request.bonded = true;
				address(snapshot.peer, request.remote);
				/* Retry in Settings works even before the first discovery. */
				memcpy(detected[0], request.remote, 6);
				memcpy(snapshot.devices[0].address, snapshot.peer, sizeof(snapshot.peer));
				snapshot.count = 1;
				snapshot.link = BT_CONNECTING;
			}
			restore = false;
			snapshot.state = BT_READY;
		}
		pthread_mutex_unlock(&lock);
		while (state() == BT_READY) {
			if (pending()) {
				int result = bt_link_run(&request);
				pthread_mutex_lock(&lock);
				platform_ssh_stop();
				request.bonded = false;
				memset(request.key, 0, sizeof(request.key));
				memset(request.pin, 0, sizeof(request.pin));
				if (snapshot.link == BT_DISCONNECTING)
					result = 0;
				snapshot.link = result ? BT_LINK_ERROR : BT_DISCONNECTED;
				snapshot.link_error = result;
				snapshot.ip[0] = 0;
				pthread_mutex_unlock(&lock);
				if (state() == BT_STOPPING)
					break;
				continue;
			}
			struct packet p;
			rc = receive(&p, now() + 500, false, true);
			if (rc == -EAGAIN) {
				rc = 0;
				pause_ms(50);
			} else if (rc) {
				break;
			}
		}
		if (rc || state() == BT_STOPPING)
			break;
		rc = discover();
	}
	if (rc && rc != -ECANCELED) {
		printf("bluetooth: stopped with error %d\n", rc);
		platform_bt_dump("service");
	}
	if (!rc || rc == -ECANCELED) {
		struct packet p;
		const uint8_t off = 0;
		command(WRITE_SCAN, &off, 1, &p);
	}
	platform_bt_close();
	pthread_mutex_lock(&lock);
	memset(request.pin, 0, sizeof(request.pin));
	if (snapshot.state == BT_STOPPING)
		snapshot = (struct bluetooth_status){0};
	else {
		snapshot.state = BT_ERROR;
		snapshot.error = rc;
	}
	pthread_mutex_unlock(&lock);
	return NULL;
}

static int enable(bool on, bool shutdown) {
	if (!bluetooth_supported())
		return -ENOTSUP;
	pthread_mutex_lock(&lock);
	int err = 0;
	if (!on && !shutdown)
		forget();
	if (snapshot.state == BT_OFF || snapshot.state == BT_ERROR) {
		snapshot = (struct bluetooth_status){0};
		if (on) {
			snapshot.state = BT_STARTING;
			pthread_t thread;
			pthread_attr_t attr;
			pthread_attr_init(&attr);
			pthread_attr_setstacksize(&attr, 16384);
			err = pthread_create(&thread, &attr, worker, NULL);
			pthread_attr_destroy(&attr);
			if (err) {
				snapshot.state = BT_ERROR;
				snapshot.error = -err;
			} else {
				pthread_detach(thread);
			}
		}
	} else if (!on) {
		snapshot.state = BT_STOPPING;
	} else if (snapshot.state == BT_STOPPING) {
		err = EBUSY;
	}
	pthread_mutex_unlock(&lock);
	return -err;
}

static bool read_bond(const char *path, struct bond *b) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	bool valid = read(fd, b, sizeof(*b)) == sizeof(*b) && b->version == 1;
	close(fd);
	return valid;
}

static bool bond_valid(const char *tmp, void *ctx) {
	(void)ctx;
	struct bond b;
	return read_bond(tmp, &b);
}

void bluetooth_restore(void) {
	if (!bluetooth_supported())
		return;
	struct bond b;
	if (safefile_recover(PAN_FILE, bond_valid, NULL) < 0)
		return;
	if (read_bond(PAN_FILE, &b)) {
		pthread_mutex_lock(&lock);
		saved = b;
		restore = snapshot.state == BT_OFF;
		pthread_mutex_unlock(&lock);
		enable(true, false);
	}
}

int bluetooth_enable(bool on) {
	return enable(on, false);
}

int bluetooth_discover(void) {
	if (!bluetooth_supported())
		return -ENOTSUP;
	pthread_mutex_lock(&lock);
	int err = 0;
	if (snapshot.state != BT_READY ||
	    (snapshot.link != BT_DISCONNECTED && snapshot.link != BT_LINK_ERROR))
		err = -EBUSY;
	else {
		snapshot.link = BT_DISCONNECTED;
		snapshot.link_error = 0;
		snapshot.peer[0] = 0;
		memset(snapshot.devices, 0, sizeof(snapshot.devices));
		snapshot.count = 0;
		snapshot.state = BT_SCANNING;
	}
	pthread_mutex_unlock(&lock);
	return err;
}

int bluetooth_connect(const char *addr, const char *pin) {
	if (!bluetooth_supported())
		return -ENOTSUP;
	if (!addr || !pin || !*pin || strlen(pin) > 16 || strspn(pin, "0123456789") != strlen(pin))
		return -EINVAL;
	pthread_mutex_lock(&lock);
	int rc = -EBUSY;
	if (snapshot.state == BT_READY &&
	    (snapshot.link == BT_DISCONNECTED || snapshot.link == BT_LINK_ERROR)) {
		rc = -ENOENT;
		for (unsigned i = 0; i < snapshot.count; i++) {
			if (strcmp(addr, snapshot.devices[i].address))
				continue;
			memcpy(request.remote, detected[i], 6);
			memcpy(request.pin, pin, strlen(pin) + 1);
			memcpy(snapshot.peer, snapshot.devices[i].address, sizeof(snapshot.peer));
			snapshot.link = BT_CONNECTING;
			snapshot.link_error = 0;
			rc = 0;
			break;
		}
	}
	pthread_mutex_unlock(&lock);
	return rc;
}

int bluetooth_ssh(const char *password) {
	if (password && (strlen(password) < 12 || strlen(password) > 16 ||
	        strspn(password, "0123456789") != strlen(password)))
		return -EINVAL;
	pthread_mutex_lock(&lock);
	int rc = 0;
	if (!password)
		platform_ssh_stop();
	else if (snapshot.state != BT_READY || snapshot.link != BT_CONNECTED || !snapshot.ip[0])
		rc = -ENOTCONN;
	else {
		/* NuttX requires both cases and punctuation. The keypad supplies the digits. */
		char full[20];
		snprintf(full, sizeof(full), "Fw!%s", password);
		rc = platform_ssh_start(snapshot.ip, full);
		volatile char *p = full;
		for (size_t i = 0; i < sizeof(full); i++)
			p[i] = 0;
	}
	pthread_mutex_unlock(&lock);
	return rc;
}

int bluetooth_disconnect(void) {
	if (!bluetooth_supported())
		return -ENOTSUP;
	pthread_mutex_lock(&lock);
	forget();
	if (snapshot.link == BT_LINK_ERROR) {
		snapshot.link = BT_DISCONNECTED;
		snapshot.link_error = 0;
	} else if (snapshot.link != BT_DISCONNECTED) {
		snapshot.link = BT_DISCONNECTING;
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

void bluetooth_shutdown(void) {
	if (enable(false, true) == 0) {
		for (unsigned i = 0; i < 100 && state() == BT_STOPPING; i++)
			pause_ms(10);
	}
}
