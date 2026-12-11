/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "cut.h"

#define EXIT_CUT     100
#define EXIT_REACHED 64 /* added to fn's return value when step n failed */

ssize_t __real_write(int fd, const void *buf, size_t n);
ssize_t __real_pwrite(int fd, const void *buf, size_t n, off_t off);
int __real_fsync(int fd);
int __real_rename(const char *from, const char *to);
int __real_unlink(const char *path);

static unsigned armed, steps;
static enum cut_mode cut_mode;
static bool reached;

/* True when this step is to fail; dies here for a cut. */
static bool step(void) {
	if (!armed)
		return false;
	steps++;
	if (steps < armed || (steps > armed && cut_mode != CUT_FAIL_ALL && cut_mode != CUT_FAIL_ROFS))
		return false;
	reached = true;
	if (cut_mode == CUT_STOP || cut_mode == CUT_HALF)
		_exit(EXIT_CUT);
	errno = cut_mode == CUT_FAIL_ROFS ? EROFS : EIO;
	return true;
}

static bool half_cut(void) {
	return armed && steps + 1 == armed && cut_mode == CUT_HALF;
}

ssize_t __wrap_write(int fd, const void *buf, size_t n) {
	if (half_cut() && n > 1)
		__real_write(fd, buf, n / 2);
	return step() ? -1 : __real_write(fd, buf, n);
}

ssize_t __wrap_pwrite(int fd, const void *buf, size_t n, off_t off) {
	if (half_cut() && n > 1)
		__real_pwrite(fd, buf, n / 2, off);
	return step() ? -1 : __real_pwrite(fd, buf, n, off);
}

int __wrap_fsync(int fd) {
	return step() ? -1 : __real_fsync(fd);
}

int __wrap_unlink(const char *path) {
	return step() ? -1 : __real_unlink(path);
}

int __wrap_rename(const char *from, const char *to) {
	struct stat st;

	if (stat(from, &st) < 0)
		return -1;
	if (stat(to, &st) == 0) {
		if (step())
			return -1;
		__real_unlink(to);
	}
	return step() ? -1 : __real_rename(from, to);
}

void cut_arm(unsigned n, enum cut_mode mode) {
	armed = n;
	steps = 0;
	cut_mode = mode;
	reached = false;
}

enum cut_result cut_run(unsigned n, enum cut_mode mode, int (*fn)(void *ctx), void *ctx, int *ret) {
	int status;

	fflush(NULL);
	pid_t pid = fork();
	if (pid == 0) {
		cut_arm(n, mode);
		int r = fn(ctx) & 0x3F;
		_exit(reached ? EXIT_REACHED + r : r);
	}
	if (pid < 0 || waitpid(pid, &status, 0) < 0 || !WIFEXITED(status))
		return CUT_ERROR;
	int code = WEXITSTATUS(status);
	if (code == EXIT_CUT)
		return CUT_CUT;
	if (ret)
		*ret = code & 0x3F;
	return code & EXIT_REACHED ? CUT_FAILED : CUT_NOT_REACHED;
}
