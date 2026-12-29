// SPDX-License-Identifier: MIT
#include "adb.h"
#include <platform/logring.h>
#include <errno.h>
#include <stdlib.h>
#include <termios.h>
#include <stdio.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

struct serial {
	int fd;
	unsigned pos, size;
	uint32_t last;
	uint16_t tx, rx;
	uint8_t buf[1032];
};
static uint32_t now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000u + t.tv_nsec / 1000000;
}
static bool put(int fd, const uint8_t *p, unsigned n) {
	while (n) {
		int w = write(fd, p, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return false;
		p += w;
		n -= w;
	}
	return true;
}
// CRC covers the sequence and length too. A gap ends the connection, never replay a command.
static bool send_frame(struct serial *s, const uint8_t *p, uint16_t n) {
	uint16_t h[2] = {n, s->tx++};
	uint32_t crc = logring_crc32(logring_crc32(0, h, sizeof h), p, n);
	return put(s->fd, (void *)h, 4) && put(s->fd, (void *)&crc, 4) && put(s->fd, p, n);
}
static bool output(void *ctx, const void *data, size_t n) {
	const uint8_t *p = data;
	while (n) {
		unsigned part = n > 1024 ? 1024 : n;
		if (!send_frame(ctx, p, part))
			return false;
		p += part;
		n -= part;
	}
	return true;
}
static int input(void *ctx, void *data, size_t n, int ms) {
	struct serial *s = ctx;
	if (now() - s->last > 6000)
		return -1;
	if (!s->size) {
		struct pollfd f = {.fd = s->fd, .events = POLLIN};
		if (poll(&f, 1, ms) <= 0)
			return 0;
		unsigned want = 8;
		if (s->pos >= 8) {
			uint16_t len;
			memcpy(&len, s->buf, 2);
			want += len;
		}
		int k = read(s->fd, s->buf + s->pos, want - s->pos);
		if (k <= 0)
			return -1;
		s->pos += k;
		if (s->pos < 8)
			return 0;
		uint16_t h[2];
		uint32_t crc;
		memcpy(h, s->buf, 4);
		memcpy(&crc, s->buf + 4, 4);
		unsigned size = h[0];
		if (size > 1024 || h[1] != s->rx)
			return -1;
		if (s->pos < 8u + size)
			return 0;
		if (crc != logring_crc32(logring_crc32(0, h, 4), s->buf + 8, size))
			return -1;
		s->rx++;
		s->last = now();
		s->pos = 0;
		if (!size)
			return send_frame(s, NULL, 0) ? 0 : -1;
		s->size = size;
		s->pos = 8;
	}
	if (n > s->size)
		n = s->size;
	memcpy(data, s->buf + s->pos, n);
	s->pos += n;
	s->size -= n;
	if (!s->size)
		s->pos = 0;
	return n;
}
static bool receive(int fd, uint8_t *p, unsigned n, unsigned timeout) {
	uint32_t start = now();
	while (n) {
		unsigned elapsed = now() - start;
		if (elapsed >= timeout)
			return false;
		struct pollfd f = {.fd = fd, .events = POLLIN};
		int rc = poll(&f, 1, timeout - elapsed);
		if (rc < 0 && errno == EINTR)
			continue;
		if (rc <= 0)
			return false;
		int k = read(fd, p, n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return false;
		p += k;
		n -= k;
	}
	return true;
}
// Rate zero leaves the console clock alone. A failed probe returns to the
// console without passing any test bytes to the ADB packet parser.
static bool negotiate(struct serial *s, const uint32_t *rates, size_t count) {
	char banner[256] = "FW89-ADB/2";
	unsigned len = strlen(banner);
	for (size_t i = 0; i < count; i++) {
		int k = snprintf(banner + len, sizeof banner - len, " %lu", (unsigned long)rates[i]);
		if (k <= 0 || (unsigned)k >= sizeof banner - len)
			return false;
		len += k;
	}
	banner[len++] = '\n';
	uint8_t request[5];
	if (!put(s->fd, (uint8_t *)banner, len) || !receive(s->fd, request, 5, 1500))
		return false;
	uint32_t rate;
	memcpy(&rate, request, 4);
	if (request[4] != 0) // Reserved. Only plain serial frames are supported.
		return false;
	if (rate) {
		size_t i = 0;
		while (i < count && rates[i] != rate)
			i++;
		if (i == count)
			return false;
	}
	if (!put(s->fd, (const uint8_t *)"GO\n", 3))
		return false;
	if (rate) {
		struct termios t;
		// Match the AT+IPR guard time after the last byte at the old rate.
		if (tcdrain(s->fd) < 0)
			return false;
		usleep(40000);
		if (tcgetattr(s->fd, &t) < 0 || cfsetspeed(&t, rate) < 0 ||
		        tcsetattr(s->fd, TCSADRAIN, &t) < 0)
			return false;
	}
	usleep(100000);
	for (unsigned i = 0; i < 512; i++)
		s->buf[i] = (i * 73u) ^ (i >> 2);
	if (!put(s->fd, s->buf, 512) || !receive(s->fd, s->buf + 512, 512, 750) ||
	        memcmp(s->buf, s->buf + 512, 512))
		return false;
	return put(s->fd, (const uint8_t *)"OK\n", 3);
}
void adb_serial(int fd, const uint32_t *rates, size_t count) {
	struct serial *port = calloc(1, sizeof *port);
	if (!port)
		return;
	port->fd = fd;
	if (rates ? negotiate(port, rates, count) : put(fd, (const uint8_t *)"FW89-ADB/1\n", 11)) {
		port->last = now();
		adb_run((struct adb_io){port, input, output, false, adb_model()});
	}
	free(port);
}
