/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <mediad/picture.h>

static void round_trip(unsigned w, unsigned h, bool noisy) {
	char path[] = "screenshot-XXXXXX";
	int fd = mkstemp(path);
	assert(fd >= 0);
	size_t bytes = w * h * sizeof(uint16_t);
	uint16_t *pixels = malloc(bytes);
	assert(pixels);
	uint32_t seed = 1;
	for (unsigned i = 0; i < w * h; i++) {
		seed = seed * 1664525u + 1013904223u;
		pixels[i] = noisy ? seed >> 16 : (i / w < h / 2 ? 0xf800 : 0x07ff);
	}
	assert(pic_write_png(fd, pixels, w, h) == 0);
	assert(close(fd) == 0);
	struct pic_opts opts = {.max_w = w, .max_h = h};
	struct pic *image = NULL;
	assert(pic_open(path, &opts, &image) == 0);
	assert(image->info.format == PIC_PNG && image->w == w && image->h == h);
	assert(!memcmp(image->px, pixels, bytes));
	pic_close(image);
	assert(unlink(path) == 0);
	free(pixels);
}

int main(void) {
	round_trip(132, 176, false);
	round_trip(240, 320, true);
	uint16_t pixel = 0;
	assert(pic_write_png(-1, &pixel, 1, 1) < 0);
	return 0;
}
