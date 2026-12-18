/* SPDX-License-Identifier: MIT */
/*
 * Erase drives' progress (platform/sgold_storage.h) and the timing of its block erases.
 *
 * Console line, at the end of every reset that began erasing (doc/hw/nor-flash.md, fact 4):
 *   storage: erase timing blocks=<n> erased=<n> kib=<k> erase_ms=<ms> avg_ms=<ms> min_ms=<ms>
 *            max_ms=<ms> format_ms=<ms> check_ms=<ms> delay_ms=<ms> result=<0|-errno>
 */
#include <nuttx/config.h>

#include <stdatomic.h>
#include <stdio.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include <nuttx/syslog/syslog.h>

#include "fw89_storage_progress.h"

static atomic_uint g_done, g_total, g_phase, g_delay;
static struct {
	bool running;
	unsigned kib, erased;
	uint32_t start, format, check, min, max;
	uint64_t sum;
} t;

uint32_t storage_progress_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

void fw89_storage_progress(unsigned *done, unsigned *total, enum fw89_storage_phase *phase) {
	*phase = (enum fw89_storage_phase)atomic_load(&g_phase);
	*total = atomic_load(&g_total);
	*done = atomic_load(&g_done);
}

void fw89_storage_test_delay(unsigned ms) {
	atomic_store(&g_delay, ms);
}

void storage_progress_begin(unsigned total, unsigned block_kib) {
	t.running = true;
	t.kib = block_kib;
	t.erased = 0;
	t.sum = 0;
	t.min = UINT32_MAX;
	t.max = 0;
	t.start = storage_progress_ms();
	t.format = t.check = t.start;
	atomic_store(&g_done, 0);
	atomic_store(&g_total, total);
	atomic_store(&g_phase, FW89_STORAGE_PHASE_ERASE);
}

void storage_progress_block(uint32_t started_ms, bool erased) {
	if (atomic_load(&g_phase) != FW89_STORAGE_PHASE_ERASE)
		return;
	unsigned delay = atomic_load(&g_delay);
	if (delay && erased)
		usleep(delay * 1000u);
	if (erased) {
		uint32_t ms = storage_progress_ms() - started_ms;
		t.erased++;
		t.sum += ms;
		t.min = ms < t.min ? ms : t.min;
		t.max = ms > t.max ? ms : t.max;
	}
	atomic_fetch_add(&g_done, 1);
}

void storage_progress_phase(enum fw89_storage_phase phase) {
	uint32_t now = storage_progress_ms();
	if (phase == FW89_STORAGE_PHASE_FORMAT)
		t.format = now;
	else if (phase == FW89_STORAGE_PHASE_CHECK)
		t.check = now;
	atomic_store(&g_phase, phase);
}

void storage_progress_end(int result) {
	enum fw89_storage_phase phase = (enum fw89_storage_phase)atomic_load(&g_phase);
	uint32_t now = storage_progress_ms();
	if (!t.running)
		return;
	t.running = false;
	if (phase == FW89_STORAGE_PHASE_ERASE)
		t.format = t.check = now;
	else if (phase == FW89_STORAGE_PHASE_FORMAT)
		t.check = now;
	if (!(setlogmask(0) & LOG_MASK(LOG_WARNING)))
		return;
	/* One syslog_write(), as hal_log's lines: syslog() writes a longer line in SYSLOG_BUFSIZE
	   pieces, and the UI's progress lines land between them. */
	char line[256];
	int len = snprintf(line, sizeof(line),
	        "storage: erase timing blocks=%u erased=%u kib=%u erase_ms=%lu avg_ms=%lu min_ms=%lu "
	        "max_ms=%lu format_ms=%lu check_ms=%lu delay_ms=%u result=%d\n",
	        atomic_load(&g_done), t.erased, t.kib, (unsigned long)(t.format - t.start),
	        (unsigned long)(t.erased ? t.sum / t.erased : 0), (unsigned long)(t.erased ? t.min : 0),
	        (unsigned long)t.max, (unsigned long)(t.check - t.format),
	        (unsigned long)(now - t.check), atomic_load(&g_delay), result);
	if (len < 0)
		return;
	if ((size_t)len >= sizeof(line)) {
		len = sizeof(line) - 1;
		line[len - 1] = '\n';
	}
	syslog_write(line, (size_t)len);
}
