/* SPDX-License-Identifier: MIT */
/* The "ssh" library stays open while its server or a shell's command runs in its code. */
#include <assert.h>
#include <errno.h>
#include <string.h>

#include <bluetooth/service.h>
#include <platform/ssh.h>

static bool running, ends_at_stop = true;
static int opens, closes, stops, start_rc;

static int start(const char *ip, const char *password) {
	(void)ip, (void)password;
	running = !start_rc;
	return start_rc;
}

static void stop(void) {
	stops++;
	if (ends_at_stop)
		running = false;
}

static bool is_running(void) {
	return running;
}

static int library_open(const char *name, const char *const *names, unsigned n, void **addrs,
        const void **handle) {
	assert(!strcmp(name, "ssh") && n == 3);
	for (unsigned i = 0; i < n; i++)
		addrs[i] = !strcmp(names[i], "platform_ssh_start")  ? (void *)start
		           : !strcmp(names[i], "platform_ssh_stop") ? (void *)stop
		                                                    : (void *)is_running;
	*handle = &opens;
	opens++;
	return 0;
}

static void library_close(const void *handle) {
	assert(handle == &opens && !running);
	closes++;
}

int main(void) {
	assert(platform_ssh_start("192.168.44.2", "x") == -ENOPKG);
	static const struct bluetooth_library_ops ops = {library_open, library_close};
	bluetooth_set_library_ops(&ops);

	start_rc = -EINVAL;
	assert(platform_ssh_start("192.168.44.2", "x") == -EINVAL && opens == 1 && closes == 1);
	start_rc = 0;
	assert(!platform_ssh_start("192.168.44.2", "x") && platform_ssh_running());
	assert(platform_ssh_start("192.168.44.2", "x") == -EBUSY);
	platform_ssh_stop();
	assert(stops == 1 && closes == 2 && !platform_ssh_running());
	platform_ssh_stop();
	assert(stops == 1 && closes == 2);

	ends_at_stop = false;
	assert(!platform_ssh_start("192.168.44.2", "x"));
	platform_ssh_stop();
	assert(closes == 2 && platform_ssh_running());
	assert(platform_ssh_start("192.168.44.2", "x") == -EBUSY);
	running = false;
	assert(!platform_ssh_running() && closes == 3);
	assert(!platform_ssh_start("192.168.44.2", "x") && opens == 4);
	return 0;
}
