/* SPDX-License-Identifier: MIT */
/*
 * mq_open() for the host tests. Linux allows 256 queues on the computer and 800 KiB of them a
 * user, for all the tests running at that moment: one that finds none left waits for another to
 * end.
 */
#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <stdarg.h>
#include <time.h>

mqd_t __real_mq_open(const char *name, int flags, ...);
mqd_t __wrap_mq_open(const char *name, int flags, ...);

mqd_t __wrap_mq_open(const char *name, int flags, ...) {
	va_list ap;
	if (!(flags & O_CREAT))
		return __real_mq_open(name, flags);
	va_start(ap, flags);
	mode_t mode = va_arg(ap, mode_t);
	struct mq_attr *attr = va_arg(ap, struct mq_attr *);
	va_end(ap);
	for (int tries = 0;; tries++) {
		mqd_t q = __real_mq_open(name, flags, mode, attr);
		if (q != (mqd_t)-1 || (errno != EMFILE && errno != ENOSPC) || tries == 300)
			return q;
		nanosleep(&(struct timespec){0, 100000000}, NULL);
	}
}
