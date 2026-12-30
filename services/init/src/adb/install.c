// SPDX-License-Identifier: MIT
// A binary, length-delimited shell-v2 upload. Keep the request behind
// the payload so the updater can move both out of the heap in order.
#include "adb.h"
#include <errno.h>
#include <platform/logring.h>
#include <platform/updater.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ui/ui.h>
#include <unistd.h>

static int receive(void *dst, uint32_t len) {
	uint8_t *p = dst;
	while (len) {
		struct pollfd in = {.fd = 0, .events = POLLIN};
		int ret = poll(&in, 1, 30000);
		if (ret < 0 && errno == EINTR)
			continue;
		if (ret <= 0)
			return -1;
		ssize_t n = read(0, p, len > 4096 ? 4096 : len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		p += n;
		len -= n;
	}
	return 0;
}

// Pace the PC by what reached RAM, not by adb's host-side buffers.
static int upload_bytes(struct ui_upload *upload) {
	for (uint32_t at = 0; at < upload->size;) {
		uint32_t n = upload->size - at;
		if (n > 131072)
			n = 131072;
		puts(at ? "NEXT" : "READY");
		if (receive(upload->data + at, n))
			return -1;
		at += n;
	}
	return 0;
}

static int install(void) {
	uint32_t h[4];
	puts("FW89-INSTALL/1");
	if (receive(h, sizeof h) || !h[0] || h[0] > UPDATER_RAM_LIMIT || (h[2] && h[2] < 256) ||
	        (!h[2] && h[3])) {
		puts("install: FAIL invalid length or header");
		return 1;
	}
	struct ui_upload upload = {.size = h[0], .unpacked = h[2], .crc = h[3]};
	upload.data = aligned_alloc(32, updater_ram_span(upload.size) + UPDATER_RAM_RESERVE);
	if (!upload.data) {
		puts("install: FAIL not enough contiguous RAM, restart the phone and retry");
		return 1;
	}
	int ret = 1;
	if (upload_bytes(&upload)) {
		puts("install: FAIL incomplete transfer");
	} else if (logring_crc32(0, upload.data, upload.size) != h[1]) {
		puts("install: FAIL transfer CRC");
	} else {
		char commit[4];
		puts("RECEIVED");
		if (receive(commit, sizeof commit) || memcmp(commit, "GO!\n", 4))
			puts("install: FAIL cancelled");
		else
			ret = ui_adb_install(&upload);
	}
	if (ret)
		free(upload.data);
	return ret;
}

int adb_install_ram(void) {
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	if (pthread_mutex_trylock(&lock)) {
		puts("install: FAIL busy");
		return 1;
	}
	int ret = install();
	pthread_mutex_unlock(&lock);
	return ret;
}
