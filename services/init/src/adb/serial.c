// SPDX-License-Identifier: MIT
#include "adb.h"
#include <platform/logring.h>
#include <errno.h>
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
		if (h[0] > 1024 || h[1] != s->rx)
			return -1;
		if (s->pos < 8u + h[0])
			return 0;
		if (crc != logring_crc32(logring_crc32(0, h, 4), s->buf + 8, h[0]))
			return -1;
		s->rx++;
		s->last = now();
		s->pos = 0;
		if (!h[0])
			return send_frame(s, NULL, 0) ? 0 : -1;
		s->size = h[0];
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
void adb_serial(int fd) {
	struct serial port = {.fd = fd, .last = now()};
	adb_run((struct adb_io){&port, input, output, false, adb_model()});
}
