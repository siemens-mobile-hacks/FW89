/* SPDX-License-Identifier: MIT */
/*
 * platform/ssh.h from the "ssh" library package (os/nuttx/adapters/ssh.c, doc/pan-ssh.md): opened
 * from the apps store when the server starts and closed once its tasks are gone, so that the store
 * can write while no server runs. Its callers take turns (service.c).
 */
#include <errno.h>
#include <stddef.h>

#include <bluetooth/service.h>
#include <platform/ssh.h>

enum { F_START, F_STOP, F_RUNNING, F_COUNT };

static const char *const names[F_COUNT] = {"platform_ssh_start", "platform_ssh_stop",
        "platform_ssh_running"};

static const struct bluetooth_library_ops *ops;
static void *fn[F_COUNT];
static const void *handle;

void bluetooth_set_library_ops(const struct bluetooth_library_ops *o) {
	ops = o;
}

static void library_close(void) {
	const void *h = handle;
	handle = NULL;
	ops->close(h);
}

int platform_ssh_start(const char *ip, const char *password) {
	if (platform_ssh_running())
		return -EBUSY;
	int rc = ops ? ops->open("ssh", names, F_COUNT, fn, &handle) : -ENOPKG;
	if (rc) {
		handle = NULL;
		return rc;
	}
	rc = ((int (*)(const char *, const char *))fn[F_START])(ip, password);
	if (rc)
		library_close();
	return rc;
}

void platform_ssh_stop(void) {
	if (!handle)
		return;
	((void (*)(void))fn[F_STOP])();
	platform_ssh_running(); /* closes it, unless a shell's command still runs in its code */
}

bool platform_ssh_running(void) {
	if (!handle)
		return false;
	bool running = ((bool (*)(void))fn[F_RUNNING])();
	if (!running)
		library_close();
	return running;
}
