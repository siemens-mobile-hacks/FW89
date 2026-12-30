// SPDX-License-Identifier: MIT
#include "adb.h"
#include <errno.h>
#include <fcntl.h>
#include <platform/pan_net.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char hello[] = "FW89-INTERNET/1\n";

static bool handshake(void) {
	uint64_t end = pan_net_time_ms() + 5000;
	char buf[sizeof hello - 1];
	size_t got = 0;
	while (got < sizeof buf) {
		uint64_t now = pan_net_time_ms();
		struct pollfd in = {.fd = 0, .events = POLLIN};
		if (now >= end || poll(&in, 1, end - now) <= 0)
			return false;
		ssize_t n = read(0, buf + got, sizeof buf - got);
		if (n <= 0 || memcmp(buf + got, hello + got, n))
			return false;
		got += n;
	}
	return true;
}

// Two-byte network-order length, then one Ethernet frame. An idle PC sends
// empty frames so losing a shell without getting EOF cannot strand the route.
static int relay(int tap) {
	uint8_t rx[PAN_FRAME], tx[PAN_FRAME + 2];
	size_t used = 0, want = 2, sent = 0, pending = sizeof hello - 1;
	memcpy(tx, hello, pending);
	uint64_t last = pan_net_time_ms();
	for (;;) {
		bool deliver = used == want;
		struct pollfd fds[] = {
			{.fd = deliver ? -1 : 0, .events = POLLIN},
			{.fd = pending ? 1 : -1, .events = POLLOUT},
			{.fd = tap, .events = (pending ? 0 : POLLIN) | (deliver ? POLLOUT : 0)},
		};
		uint64_t idle = pan_net_time_ms() - last;
		if (idle >= 20000)
			return -ETIMEDOUT;
		if (poll(fds, 3, 20000 - idle) < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		if ((fds[0].revents | fds[1].revents | fds[2].revents) & (POLLERR | POLLHUP | POLLNVAL))
			return 0;
		if (fds[0].revents & POLLIN) {
			ssize_t n = read(0, rx + used, want - used);
			if (n <= 0)
				return n < 0 ? -errno : 0;
			last = pan_net_time_ms();
			used += n;
			if (used == 2 && want == 2) {
				size_t len = (rx[0] << 8) | rx[1];
				if (len && (len < 14 || len > PAN_FRAME))
					return -EINVAL;
				want = len ? len : 2;
				used = 0;
			}
		}
		if (fds[1].revents & POLLOUT) {
			ssize_t n = write(1, tx + sent, pending);
			if (n > 0) {
				sent += n;
				pending -= n;
			} else if (n < 0 && errno != EAGAIN && errno != EINTR) {
				return -errno;
			}
		}
		if (fds[2].revents & POLLIN) {
			ssize_t n = read(tap, tx + 2, PAN_FRAME);
			if (n > 0) {
				tx[0] = n >> 8;
				tx[1] = n;
				sent = 0;
				pending = n + 2;
			} else if (n < 0 && errno != EAGAIN && errno != EINTR) {
				return -errno;
			}
		}
		if (fds[2].revents & POLLOUT) {
			ssize_t n = write(tap, rx, used);
			if (n < 0 && (errno == EAGAIN || errno == EINTR))
				continue;
			if (n < 0 && errno != ENOBUFS)
				return -errno;
			used = 0;
			want = 2;
		}
	}
}

int adb_internet(void) {
	if (!handshake() || fcntl(1, F_SETFL, O_NONBLOCK) < 0) {
		fprintf(stderr, "Expected tools/adb_internet.py handshake\n");
		return 1;
	}
	int tap = adb_net_open();
	if (tap < 0) {
		fprintf(stderr, "ADB Internet: %s (%d)\n",
		        tap == -EBUSY ? "gateway already in use" : "cannot start interface", tap);
		return 1;
	}
	int rc = relay(tap);
	adb_net_close();
	if (rc)
		fprintf(stderr, "ADB Internet: relay stopped (%d)\n", rc);
	return rc != 0;
}
