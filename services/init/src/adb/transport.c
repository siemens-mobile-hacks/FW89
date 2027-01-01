// SPDX-License-Identifier: MIT
#include "adb.h"
#include <platform/board.h>
#include <platform/paths.h>
#include <storaged/storaged.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

const char *adb_model(void) {
	struct platform_board_device dev;
	platform_board_device(&dev);
	return dev.model;
}
#ifdef FW89_ADB_USB
#include <usb/device.h>

struct usb_buffer {
	unsigned pos, len;
	bool busy;
	uint8_t bytes[64];
};
static int usb_input(void *ctx, void *buf, size_t n, int timeout) {
	struct usb_buffer *u = ctx;
	(void)timeout;
	/* Drain consecutive full packets straight into the ADB payload.
	 * Return on an empty FIFO so disk traffic and workers get a turn. */
	if (!u->len && n >= sizeof u->bytes) {
		size_t have = 0;
		while (n - have >= sizeof u->bytes) {
			int k = usb_adb_read((uint8_t *)buf + have, sizeof u->bytes);
			if (k < 0)
				return -1;
			have += k;
			if (k != sizeof u->bytes)
				break;
		}
		u->busy |= have != 0;
		return (int)have;
	}
	if (!u->len) {
		int k = usb_adb_read(u->bytes, sizeof u->bytes);
		if (k < 0)
			return -1;
		if (!k)
			return 0;
		u->pos = 0;
		u->len = k;
	}
	if (n > u->len)
		n = u->len;
	u->busy = true;
	memcpy(buf, u->bytes + u->pos, n);
	u->pos += n;
	u->len -= n;
	return n;
}
static bool usb_output(void *ctx, const void *p, size_t n) {
	struct usb_buffer *u = ctx;
	u->busy = true;
	/* The host reads the size from the ADB header. On an exact multiple
	 * of 64, an extra ZLP would become the next header read. */
	bool ok = usb_adb_send(p, n);
	if (!ok)
		printf("adb: USB send failed (%u bytes)\n", (unsigned)n);
	return ok;
}
static bool usb_client(bool active) {
	static struct usb_buffer u;
	static unsigned generation;
	if (!active || generation != usb_session_id()) {
		adb_usb_poll(NULL);
		u.pos = u.len = 0;
		if (!active)
			return false;
		generation = usb_session_id();
	}
	u.busy = false;
	if (!adb_usb_poll(&(struct adb_io){&u, usb_input, usb_output, false, adb_model()}))
		u.pos = u.len = 0;
	return u.busy;
}

void adb_usb_init(void) {
	storaged_usb_debug(usb_client);
}
#endif
#ifdef FW89_ADB_PAN
#include <arpa/inet.h>
#include <bluetooth/service.h>
#include <errno.h>
#include <fcntl.h>
#include <fw89/random.h>
#include <mbedtls/rsa.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define KEY_FILE FW89_VAR_SETTINGS "/adb.host"
static atomic_bool enabled, busy;
static struct in_addr address;
static int listener = -1;
struct peer {
	int fd;
	time_t deadline;
};
static bool live(void) {
	struct bluetooth_status bt;
	bluetooth_status(&bt);
	struct in_addr ip;
	return enabled && bt.link == BT_CONNECTED && inet_pton(AF_INET, bt.ip, &ip) == 1 &&
	       ip.s_addr == address.s_addr;
}
static int pan_input(void *ctx, void *p, size_t n, int timeout) {
	struct peer *s = ctx;
	if (!live() || (s->deadline && time(NULL) > s->deadline))
		return -1;
	struct pollfd f = {.fd = s->fd, .events = POLLIN};
	int rc = poll(&f, 1, timeout);
	if (rc < 0 && errno == EINTR)
		return 0;
	if (rc <= 0)
		return rc;
	int k = recv(s->fd, p, n, 0);
	if (k < 0 && (errno == EAGAIN || errno == EINTR))
		return 0;
	return k > 0 ? k : -1;
}
static bool pan_output(void *ctx, const void *buf, size_t n) {
	struct peer *s = ctx;
	const uint8_t *p = buf;
	if (n == 24 && !memcmp(p, "CNXN", 4))
		s->deadline = 0;
	while (n) {
		struct pollfd f = {.fd = s->fd, .events = POLLOUT};
		int rc = poll(&f, 1, 3000);
		if (rc < 0 && errno == EINTR)
			continue;
		if (rc <= 0)
			return false;
		int k = send(s->fd, p, n, 0);
		if (k < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		if (k <= 0)
			return false;
		p += k;
		n -= k;
	}
	return true;
}
bool adb_token(uint8_t token[20]) {
	return fw89_random_fill(token, 20) == 0;
}
bool adb_verify(uint8_t token[20], const uint8_t sig[256]) {
	// Only a locally provisioned public key can authorize a host.
	FILE *f = fopen(KEY_FILE, "rb");
	if (!f)
		return false;
	uint8_t modulus[256];
	bool ok = fread(modulus, 1, sizeof modulus, f) == sizeof modulus && fgetc(f) == EOF;
	fclose(f);
	if (!ok)
		return false;
	return adb_signature(modulus, token, sig);
}
static void *server(void *arg) {
	(void)arg;
	while (live()) {
		struct pollfd f = {.fd = listener, .events = POLLIN};
		int rc = poll(&f, 1, 250);
		if (rc < 0 && errno == EINTR)
			continue;
		if (rc < 0)
			break;
		if (!rc)
			continue;
		int fd = accept(listener, NULL, NULL);
		if (fd < 0)
			continue;
		fcntl(fd, F_SETFL, O_NONBLOCK);
		struct peer peer = {fd, time(NULL) + 15};
		adb_run((struct adb_io){&peer, pan_input, pan_output, true, adb_model()});
		close(fd);
	}
	close(listener);
	listener = -1;
	enabled = false;
	busy = false;
	return NULL;
}
static int start(void) {
	if (atomic_exchange(&busy, true))
		return 1;
	struct bluetooth_status bt;
	bluetooth_status(&bt);
	if (bt.link != BT_CONNECTED || inet_pton(AF_INET, bt.ip, &address) != 1 || !address.s_addr ||
	        access(KEY_FILE, R_OK))
		goto fail;
	listener = socket(AF_INET, SOCK_STREAM, 0);
	if (listener < 0)
		goto fail;
	struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr = address, .sin_port = htons(5555)};
	if (bind(listener, (struct sockaddr *)&addr, sizeof addr) || listen(listener, 1))
		goto fail;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 24576);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_t t;
	enabled = true;
	int rc = pthread_create(&t, &attr, server, NULL);
	pthread_attr_destroy(&attr);
	if (!rc) {
		printf("adb: listening %s:5555\n", bt.ip);
		return 0;
	}
fail:
	if (listener >= 0)
		close(listener);
	listener = -1;
	enabled = false;
	busy = false;
	printf("adb: need connected PAN, " KEY_FILE " and free port 5555\n");
	return 1;
}
#else
bool adb_token(uint8_t token[20]) {
	(void)token;
	return false;
}
bool adb_verify(uint8_t token[20], const uint8_t sig[256]) {
	(void)token;
	(void)sig;
	return false;
}
#endif
int adb_control(int argc, char **argv) {
	if (argc == 1 || (argc == 2 && !strcmp(argv[1], "status"))) {
		bool usb_enabled = false;
#ifdef FW89_ADB_USB
		struct storaged_usb_status status;
		storaged_usb_get(&status);
		usb_enabled = status.adb;
#endif
		printf("adb: usb=%d pan=%d\n", (int)usb_enabled,
#ifdef FW89_ADB_PAN
		        (int)enabled
#else
		        0
#endif
		);
		return 0;
	}
	if (argc == 3 && (!strcmp(argv[2], "on") || !strcmp(argv[2], "off"))) {
#ifdef FW89_ADB_USB
		if (!strcmp(argv[1], "usb")) {
			bool on = !strcmp(argv[2], "on");
			if (storaged_usb_action(on ? STORAGED_USB_ADB_ON : STORAGED_USB_ADB_OFF) < 0) {
				printf("adb: USB busy\n");
				return 1;
			}
			printf("adb: USB %s\n", argv[2]);
			return 0;
		}
#endif
#ifdef FW89_ADB_PAN
		if (!strcmp(argv[1], "pan")) {
			if (!strcmp(argv[2], "on"))
				return start();
			enabled = false;
			printf("adb: PAN stopped\n");
			return 0;
		}
#endif
	}
	printf("adb: status | serial"
#ifdef FW89_ADB_USB
	        " | usb on/off"
#endif
#ifdef FW89_ADB_PAN
	        " | pan on/off"
#endif
	        "\n");
	return 2;
}
