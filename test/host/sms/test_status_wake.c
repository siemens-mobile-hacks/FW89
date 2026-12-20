/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <fcntl.h>
#include <poll.h>
#include "status_wake.h"

static int wake[2];
static atomic_bool pending;
static bool inject;

ssize_t __real_read(int fd, void *buf, size_t len);
ssize_t __wrap_read(int fd, void *buf, size_t len) {
	ssize_t n = __real_read(fd, buf, len);
	if (fd == wake[0] && n > 0 && inject) {
		inject = false;
		status_notify(wake[1], &pending);
	}
	return n;
}

int main(void) {
	assert(pipe(wake) == 0);
	for (int i = 0; i < 2; i++)
		assert(fcntl(wake[i], F_SETFL, O_NONBLOCK) == 0);
	struct pollfd pfd = {.fd = wake[0], .events = POLLIN};
	status_notify(wake[1], &pending);
	inject = true;
	status_drain(wake[0], &pending);
	assert(!inject && poll(&pfd, 1, 0) == 0);
	/* The loop has sampled registration. A later call must wake it. */
	status_notify(wake[1], &pending);
	status_notify(wake[1], &pending);
	assert(poll(&pfd, 1, 0) == 1);
	char bytes[2];
	assert(read(wake[0], bytes, sizeof(bytes)) == 1);
	close(wake[0]);
	close(wake[1]);
	return 0;
}
