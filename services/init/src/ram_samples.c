/* SPDX-License-Identifier: MIT */
/*
 * RAM-boot builds with --samples (FW89_RAMBOOT_SAMPLES) carry assets/samples in the payload and
 * write them to /data/music/samples before mediad starts, for phones without a card.
 *
 * Console line: fw89_main: samples <n> files, <k> KiB (or the first error)
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>

#include "ram_samples.h"

struct ram_sample {
	const char *name;
	const uint8_t *data;
	uint32_t size;
};

extern const struct ram_sample ram_samples[];

#define SAMPLES_DIR "/data/music/samples"

void ram_samples_install(void) {
	unsigned int n = 0;
	unsigned long bytes = 0;
	char path[96];

	mkdir("/data/music", 0755);
	mkdir(SAMPLES_DIR, 0755);
	for (const struct ram_sample *s = ram_samples; s->name; s++) {
		snprintf(path, sizeof(path), SAMPLES_DIR "/%s", s->name);
		FILE *f = fopen(path, "wb");
		size_t done = f ? fwrite(s->data, 1, s->size, f) : 0;
		if (!f || fclose(f) != 0 || done != s->size) {
			printf("fw89_main: samples FAIL %s %d\n", s->name, -errno);
			return;
		}
		n++;
		bytes += s->size;
	}
	printf("fw89_main: samples %u files, %lu KiB\n", n, bytes >> 10);
}
