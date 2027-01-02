/* SPDX-License-Identifier: MIT */
/* powerd's file writer (src/io.c) while a USB host holds /data: nothing queued is lost. */
#undef NDEBUG
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdlib.h>

#include <powerd/powerd.h>

#undef POWERD_CHARGE_LOG
#undef POWERD_CHARGE_LOG_OLD
#define POWERD_CHARGE_LOG     "test-io.log"
#define POWERD_CHARGE_LOG_OLD "test-io.old.log"
#define HELD_RETRY_S          1

/* SCHED_FIFO needs a privilege on the host. */
#undef PTHREAD_EXPLICIT_SCHED
#define PTHREAD_EXPLICIT_SCHED PTHREAD_INHERIT_SCHED

#include "io.c"

static atomic_bool busy, full;
static atomic_int unsaved; /* POWERD_REQ_UNSAVED's errno */
static atomic_int saved = -1;
static const struct settings_key key = {.def = 1, .min = 0, .max = 100};
const struct settings_ns powerd_settings_ns, powerd_battery_ns;

const struct settings_key *powerd_setting_key(int id) {
	return id == 1 ? &key : NULL;
}

int bus_call(struct bus *b, enum bus_endpoint dst, uint16_t type, const void *data, size_t len,
        struct bus_msg *reply, int timeout_ms) {
	(void)b;
	(void)dst;
	(void)type;
	(void)data;
	(void)len;
	(void)reply;
	(void)timeout_ms;
	return -ENOENT;
}

int bus_send(struct bus *b, enum bus_endpoint dst, uint16_t type, const void *data, size_t len) {
	struct powerd_req req;
	assert(b && dst == BUS_EP_POWERD && type == POWERD_REQ_UNSAVED && len == sizeof(req));
	memcpy(&req, data, sizeof(req));
	assert(req.id == 1 && powerd_setting_get(1) != 50);
	unsaved = req.value;
	return 0;
}

struct settings *settings_open(const struct settings_ns *ns, const char *dir, struct bus *bus) {
	(void)ns;
	(void)dir;
	(void)bus;
	return (struct settings *)&busy;
}

void settings_close(struct settings *s) {
	(void)s;
}

int settings_set_int(struct settings *s, uint16_t id, int32_t value) {
	(void)s;
	assert(id == 1);
	if (busy)
		return -EBUSY;
	if (full)
		return -ENOSPC;
	saved = value;
	return 0;
}

int32_t settings_get_int(struct settings *s, uint16_t id) {
	(void)s;
	(void)id;
	return saved < 0 ? key.def : saved;
}

bool platform_log_enabled(void) {
	return true;
}

int safefile_mkdirs(const char *dir) {
	(void)dir;
	return 0;
}

int platform_log_dir(void) {
	return busy ? -EBUSY : 0;
}

int platform_volume_tidy(const char *mount, uint32_t room) {
	(void)mount;
	(void)room;
	return 0;
}

static void expect_log(const char *want) {
	char got[256];
	FILE *f = fopen(POWERD_CHARGE_LOG, "r");
	size_t n = f ? fread(got, 1, sizeof(got) - 1, f) : 0;
	if (f)
		fclose(f);
	got[n] = 0;
	if (strcmp(got, want)) {
		fprintf(stderr, "log: got '%s', want '%s'\n", got, want);
		abort();
	}
}

int main(void) {
	unlink(POWERD_CHARGE_LOG);
	powerd_io_start((struct bus *)&busy);
	powerd_charge_log_line("a", 1000);
	assert(powerd_io_flush(5000) == 0);
	expect_log("a\n");

	busy = true;
	assert(powerd_setting_set(1, 42) == 0);
	powerd_charge_log_line("b", 1000);
	powerd_charge_log_line("c", 1000);
	/* A switch-off doesn't wait its whole time for a host that keeps the volume. */
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	assert(powerd_io_flush(60000) == -ETIMEDOUT);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	assert(t1.tv_sec - t0.tv_sec < 30);
	assert(saved == -1 && powerd_setting_get(1) == 42);
	expect_log("a\n");

	busy = false; /* the writer comes back by itself */
	for (int i = 0; i < 100 && saved != 42; i++)
		usleep(100000);
	assert(saved == 42);
	assert(powerd_io_flush(5000) == 0);
	expect_log("a\nb\nc\n");

	/* A full disk: the saved value holds again, and powerd hears of it. */
	full = true;
	assert(powerd_setting_set(1, 50) == 0);
	assert(powerd_io_flush(5000) == 0);
	assert(powerd_setting_get(1) == 42 && unsaved == -ENOSPC);
	full = false;
	assert(powerd_setting_set(1, 50) == 0);
	assert(powerd_io_flush(5000) == 0);
	assert(saved == 50 && powerd_setting_get(1) == 50);
	assert(powerd_setting_set(1, 42) == 0);
	assert(powerd_io_flush(5000) == 0);

	/* The battery's state, in its own file, goes the same way, a changed one only. */
	powerd_state_save(1, 77);
	assert(powerd_io_flush(5000) == 0);
	assert(saved == 77 && powerd_state_get(1) == 77 && powerd_setting_get(1) == 42);
	saved = 0;
	powerd_state_save(1, 77);
	assert(powerd_io_flush(5000) == 0);
	assert(saved == 0);

	/* More than the queue holds: the count of what went is written once. */
	busy = true;
	for (int i = 0; i < LINES + 3; i++)
		powerd_charge_log_line("d", 1000);
	busy = false;
	assert(powerd_io_flush(5000) == 0);
	FILE *f = fopen(POWERD_CHARGE_LOG, "r");
	char line[64];
	unsigned lines = 0, notes = 0;
	while (f && fgets(line, sizeof(line), f)) {
		lines += strcmp(line, "d\n") == 0;
		notes += strcmp(line, "(3 lines dropped)\n") == 0;
	}
	fclose(f);
	assert(lines == LINES && notes == 1);
	unlink(POWERD_CHARGE_LOG);
	puts("test_io: passed");
	return 0;
}
