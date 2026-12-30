// SPDX-License-Identifier: MIT
// Binary shell-v2 uploads. Keep the request behind
// the payload so the updater can move both out of the heap in order.
#include "adb.h"
#include <errno.h>
#include <malloc.h>
#include <mbedtls/sha256.h>
#include <miniz.h>
#include <platform/logring.h>
#include <platform/updater.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ui/ui.h>
#include <unistd.h>

static int read_part(void *p, uint32_t len) {
	for (;;) {
		struct pollfd in = {.fd = 0, .events = POLLIN};
		int ret = poll(&in, 1, 30000);
		if (ret < 0 && errno == EINTR)
			continue;
		if (ret <= 0)
			return -1;
		ssize_t n = read(0, p, len > 4096 ? 4096 : len);
		if (n < 0 && errno == EINTR)
			continue;
		return (int)n;
	}
}

static int receive(void *dst, uint32_t len) {
	uint8_t *p = dst;
	while (len) {
		int n = read_part(p, len);
		if (n <= 0)
			return -1;
		p += n;
		len -= n;
	}
	return 0;
}

/* Raw shell-v2 stdin has no length. Leave room for the UI, ADB and the
 * updater, even when the largest free block is nearly the whole heap. */
static uint32_t reserve(struct ui_upload *upload) {
	struct mallinfo m = mallinfo();
	const int spare = 512 * 1024;
	if (m.fordblks <= spare)
		return 0;
	int available = m.fordblks - spare;
	if (available > m.mxordblk)
		available = m.mxordblk;
	if (available <= (int)UPDATER_RAM_RESERVE + 4096)
		return 0;
	uint32_t room = (available - UPDATER_RAM_RESERVE - 4096) & ~31u;
	if (room > UPDATER_RAM_LIMIT)
		room = UPDATER_RAM_LIMIT;
	upload->data = aligned_alloc(32, room + UPDATER_RAM_RESERVE);
	return upload->data ? room : 0;
}

static const char no_room[] = "not enough contiguous RAM, restart the phone and retry";
static const char incomplete[] = "incomplete transfer";
static const char damaged[] = "invalid or damaged FW89 firmware image";

static const char *archive(struct ui_upload *upload, const uint8_t *head) {
	uint32_t room = reserve(upload);
	if (room < 256)
		return no_room;
	memcpy(upload->data, head, 256);
	upload->size = 256;
	while (upload->size < room) {
		int n = read_part(upload->data + upload->size, room - upload->size);
		if (n <= 0)
			return n ? incomplete : NULL;
		upload->size += n;
	}
	uint8_t extra;
	return read_part(&extra, 1) ? no_room : NULL;
}

static uint32_t word(const uint8_t *p) {
	uint32_t value;
	memcpy(&value, p, sizeof value);
	return value;
}

/* Same header and sector samples as tools/sgold/contract.py and Start. */
static uint32_t sample(uint32_t sum, const uint8_t *p, unsigned bytes) {
	for (unsigned i = 0; i < bytes; i += 4)
		sum = (sum << 1 | sum >> 31) + word(p + i);
	return sum;
}

struct binary {
	tdefl_compressor z;
	mbedtls_sha256_context sha;
	uint8_t block[4096 + 32];
};

static const char *compress_image(struct ui_upload *upload, struct binary *bin, const uint8_t *head) {
#ifdef FW89_SGOLD_FULL
	const bool body = true;
#else
	const bool body = false;
#endif
	uint32_t base = body ? 0xa0840000u : 0xa0080000u;
	uint32_t size = word(head + 92), entry = word(head + 4) - base;
	if (memcmp(head + 60, "CJKTFW89", 8) || word(head + 56) != base ||
	        (body && memcmp(head + 224, "BODY", 4)) || size > 0x1000000 ||
	        size < 288 || size % 4 || entry < 256 || entry >= size || entry % 4)
		return damaged;
	upload->unpacked = size;
	uint32_t room = reserve(upload);
	if (!room)
		return no_room;
	if (tdefl_init(&bin->z, NULL, NULL, TDEFL_GREEDY_PARSING_FLAG | 8) != TDEFL_STATUS_OKAY ||
	        mbedtls_sha256_starts(&bin->sha, 0))
		return "cannot start image checks";
	uint8_t *p = bin->block;
	memcpy(p, head, 256);
	uint32_t sum = body ? sample(0, head, 252) : 0;
	for (uint32_t at = 0; at < size;) {
		/* Keep the final 32-byte sample together even for a short last sector. */
		uint32_t left = size - at, n = left <= sizeof bin->block ? left : 4096;
		uint32_t have = at ? 0 : 256;
		if (receive(p + have, n - have))
			return incomplete;
		upload->crc = logring_crc32(upload->crc, p, n);
		size_t in = n, out = room - upload->size;
		bool last = n == left;
		tdefl_status result = tdefl_compress(&bin->z, p, &in, upload->data + upload->size,
		        &out, last ? TDEFL_FINISH : TDEFL_NO_FLUSH);
		if (in != n || result != (last ? TDEFL_STATUS_DONE : TDEFL_STATUS_OKAY))
			return no_room;
		upload->size += out;

		/* Hash the original linked bytes with the seal fields zeroed. */
		if (body) {
			if (n >= 4096 && (at + 4096) % 0x20000 == 0)
				sum = sample(sum, p + 4096 - 32, 32);
			if (last && size % 0x20000)
				sum = sample(sum, p + n - 32, 32);
			if (last) {
				if (sum != word(head + 252) || memcmp(p + n - 16, head + 100, 16))
					return damaged;
				memset(p + n - 16, 0, 16);
			}
			if (!at)
				memset(p + 252, 0, 4);
		}
		if (!at)
			memset(p + 100, 0, 32);
		if (mbedtls_sha256_update(&bin->sha, p, n))
			return damaged;
		at += n;
	}
	uint8_t digest[32];
	if (mbedtls_sha256_finish(&bin->sha, digest) || memcmp(digest, head + 100, 32))
		return damaged;

	/* Some cable tools pad out the last erase block with erased bytes. */
	uint32_t padding = 0;
	for (;;) {
		int n = read_part(p, sizeof bin->block);
		if (n <= 0)
			return n ? incomplete : NULL;
		padding += n;
		if (padding >= 0x40000)
			return damaged;
		for (int i = 0; i < n; i++)
			if (p[i] != 0xff)
				return damaged;
	}
}

static int direct(void) {
	struct ui_upload upload = {0};
	uint8_t head[256];
	const char *error;
	if (receive(head, sizeof head))
		error = incomplete;
	else if (!memcmp(head, "PK\003\004", 4))
		error = archive(&upload, head);
	else {
		struct binary *bin = malloc(sizeof(*bin));
		if (!bin)
			error = no_room;
		else {
			mbedtls_sha256_init(&bin->sha);
			error = compress_image(&upload, bin, head);
			mbedtls_sha256_free(&bin->sha);
			free(bin);
		}
	}
	if (error) {
		/* adb may still be writing when a header or checksum fails.
		 * Finish the shell-v2 input before replying so USB can deliver
		 * the error and exit status. Bound the drain for oversized input. */
		if (error != incomplete) {
			uint32_t left = 16u * 1024u * 1024u;
			while (left >= sizeof head) {
				int n = read_part(head, sizeof head);
				if (n <= 0)
					break;
				left -= n;
			}
		}
	} else {
		/* The length is now known. Return unused space before the UI
		 * allocates the updater program and renders its progress page.
		 * NuttX shrinks in place, preserving the 32-byte alignment. */
		uint8_t *data = realloc(upload.data, updater_ram_span(upload.size) + UPDATER_RAM_RESERVE);
		if (data)
			upload.data = data;
		if (!data || (uintptr_t)data % 32)
			error = no_room;
	}
	if (error)
		printf("install: FAIL %s\n", error);
	int ret = error ? 1 : ui_adb_install(&upload);
	if (ret)
		free(upload.data);
	return ret;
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
		printf("install: FAIL %s\n", no_room);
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

int adb_install_ram(bool raw) {
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	if (pthread_mutex_trylock(&lock)) {
		puts("install: FAIL busy");
		return 1;
	}
	int ret = raw ? direct() : install();
	pthread_mutex_unlock(&lock);
	return ret;
}
