/* SPDX-License-Identifier: MIT */
/* From 7cmOS (os/linux/ntp.c, MIT, 2026 FW89 contributors), for IPv4 and GPRS's delays. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "sntp.h"

#define NS INT64_C(1000000000)

static uint32_t word(const uint8_t *p) {
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* The clock spans 2000 to 2099, which crosses the rollover of NTP's seconds in 2036. */
static int64_t stamp(const uint8_t *p) {
	int64_t sec = (int64_t)word(p) - 2208988800LL;
	if (sec < 946684800)
		sec += INT64_C(1) << 32;
	if (sec >= 4102444800LL || (!word(p) && !word(p + 4)))
		return -1;
	return sec * NS + ((word(p + 4) * NS) >> 32);
}

int sntp_decode(const uint8_t *r, size_t n, const uint8_t cookie[8], int64_t elapsed_ns,
        int64_t *utc_ns) {
	if (n < 48)
		return -EBADMSG;
	unsigned leap = r[0] >> 6, version = (r[0] >> 3) & 7, mode = r[0] & 7;
	if (mode != 4 || version < 3 || version > 4 || memcmp(r + 24, cookie, 8))
		return -EBADMSG;
	if (!r[1])
		return -EBUSY; /* it asks to be left alone for a while */
	if (leap == 3 || r[1] > 15 || elapsed_ns < 0 || elapsed_ns > SNTP_WAIT_MS * (NS / 1000))
		return -EBADMSG;
	int64_t rx = stamp(r + 32), tx = stamp(r + 40);
	if (rx < 0 || tx < rx || tx - rx > elapsed_ns + 50000000)
		return -EBADMSG;
	int64_t transit = elapsed_ns - (tx - rx);
	*utc_ns = tx + (transit > 0 ? transit / 2 : 0);
	return 0;
}

#ifdef FW89_SGOLD_SHELL
/* The SGOLD shell's NuttX is built without the resolver. */
int sntp_fetch(const char *host, uint16_t port, int64_t *offset_ns) {
	(void)host;
	(void)port;
	(void)offset_ns;
	return -ENETUNREACH;
}
#else
static int64_t mono_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * NS + ts.tv_nsec;
}

static int random_bytes(uint8_t *out, size_t n) {
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -errno;
	ssize_t got = read(fd, out, n);
	close(fd);
	return got == (ssize_t)n ? 0 : -EIO;
}

static int exchange(const struct sockaddr *addr, socklen_t len, int64_t *offset_ns) {
	/* The transmit timestamp is random, not the time: only the server's answer repeats it. */
	uint8_t packet[48] = {0x23}, reply[128];
	int rc = random_bytes(packet + 40, 8);
	if (rc)
		return rc;
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0)
		return -errno;
	int64_t start = mono_ns();
	if (connect(fd, addr, len) || send(fd, packet, sizeof(packet), 0) != sizeof(packet)) {
		rc = -errno;
		close(fd);
		return rc;
	}
	rc = -ETIMEDOUT;
	for (;;) {
		int64_t left = SNTP_WAIT_MS - (mono_ns() - start) / 1000000;
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		if (left <= 0)
			break;
		int n = poll(&pfd, 1, (int)left);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			rc = -errno;
		if (n <= 0)
			break;
		ssize_t got = recv(fd, reply, sizeof(reply), MSG_DONTWAIT);
		if (got < 0 && (errno == EAGAIN || errno == EINTR))
			continue;
		if (got < 0) {
			rc = -errno;
			break;
		}
		int64_t now = mono_ns(), utc;
		rc = sntp_decode(reply, (size_t)got, packet + 40, now - start, &utc);
		if (!rc)
			*offset_ns = utc - now;
		break;
	}
	close(fd);
	return rc;
}

int sntp_fetch(const char *host, uint16_t port, int64_t *offset_ns) {
	struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *list;
	if (getaddrinfo(host, NULL, &hints, &list))
		return -EHOSTUNREACH;
	int rc = -EHOSTUNREACH;
	unsigned tries = 0;
	for (struct addrinfo *p = list; p && rc && tries < 3; p = p->ai_next, tries++) {
		struct sockaddr_in sa = *(struct sockaddr_in *)p->ai_addr;
		sa.sin_port = htons(port);
		rc = exchange((struct sockaddr *)&sa, sizeof(sa), offset_ns);
	}
	freeaddrinfo(list);
	return rc;
}
#endif
