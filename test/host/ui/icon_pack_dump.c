/* SPDX-License-Identifier: MIT */
/*
 * Prints what ui/theme/icon_pack.c makes of .7cicons files, for test_icon_pack.py: the manifest,
 * and each picture with the CRC of its pixels, or an error. "KEY@MAX" looks a key up in the file
 * before it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lodepng.h>

#include "ui/icon_pack.h"

/* The allocator, without mediad's. */
void *lodepng_malloc(size_t size);
void *lodepng_realloc(void *ptr, size_t size);
void lodepng_free(void *ptr);
void *lodepng_malloc(size_t size) {
	return malloc(size);
}
void *lodepng_realloc(void *ptr, size_t size) {
	return realloc(ptr, size);
}
void lodepng_free(void *ptr) {
	free(ptr);
}

static void print_found(const struct ui_pack *p, const char *arg) {
	char key[128];
	snprintf(key, sizeof(key), "%s", arg);
	char *at = strchr(key, '@');
	*at = '\0';
	unsigned max = (unsigned)atoi(at + 1);
	const struct ui_pack_item *it = ui_pack_find(p, key, max);
	const struct ui_pack_item *f = ui_pack_find_frames(p, key, max);
	printf("%s %s %d %d\n", arg, it ? p->keys + it->key : "-", it ? it->size : 0, f ? f->size : 0);
}

int main(int argc, char **argv) {
	struct ui_pack *p = NULL;
	for (int i = 1; i < argc; i++) {
		if (strchr(argv[i], '@')) {
			if (p)
				print_found(p, argv[i]);
			continue;
		}
		ui_pack_close(p);
		int ret = ui_pack_open(argv[i], &p);
		printf("file %d\n", ret);
		if (ret)
			continue;
		const struct fw89_icon_pack_info *f = &p->info;
		printf("%s|%s|%s|%s|%s|%s|%d|%d|%u|%u\n", f->id, f->name, f->version, f->author, f->licence,
		        f->fallback, (int)f->group, p->mono, f->images, f->animations);
		for (unsigned k = 0; k < p->n; k++) {
			const struct ui_pack_item *it = &p->items[k];
			size_t n = ui_pack_bytes(p, it);
			uint8_t *px = malloc(n);
			ret = px ? ui_pack_pixels(p, it, px) : -1;
			printf("%s %u %u %u %u ", p->keys + it->key, it->size, it->frame, it->fps, it->frames);
			if (ret)
				printf("%d\n", ret);
			else
				printf("%08X\n", lodepng_crc32(px, n));
			free(px);
		}
	}
	ui_pack_close(p);
	return 0;
}
