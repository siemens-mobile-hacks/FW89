/* SPDX-License-Identifier: MIT */
#pragma once

#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <unistd.h>

static inline void status_notify(int fd, atomic_bool *pending) {
	if (fd < 0 || atomic_exchange(pending, true))
		return;
	while (write(fd, "", 1) < 0 && errno == EINTR)
		;
}

static inline void status_drain(int fd, atomic_bool *pending) {
	char drain[16];
	while (fd >= 0 && read(fd, drain, sizeof(drain)) > 0)
		;
	/* Keep notifications coalesced through the last read. Rearming
	 * earlier could consume a newly queued byte and leave pending set.
	 * The caller samples both registration and call state next. */
	(void)atomic_exchange(pending, false);
}
