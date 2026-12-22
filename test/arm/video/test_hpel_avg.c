// SPDX-License-Identifier: MIT
/* The ARMv5TE averages of hpeldsp (avg_pixels_tab[0..1][0..2]: whole, x2 and y2 half-pel,
 * 16 and 8 wide) against FFmpeg's C code and diagonal put against a scalar reference.
 * Every source alignment, heights 1 to 16, a block
 * with a gap to its neighbours, random pixels and the extremes. "bench c|arm N" runs N 16 x 16
 * B-frame averages (one of each kind, unaligned sources) for instruction counts (icount.py). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "libavcodec/hpeldsp.h"
#include "libavutil/cpu.h"

#if !HAVE_ARMV5TE || defined(__thumb__)
#error "This test requires ARMv5TE code"
#endif

static int g_flags;

int av_get_cpu_flags(void) {
	return g_flags;
}

#define STRIDE 48

static uint8_t g_src[STRIDE * 24], g_ref[STRIDE * 20], g_got[STRIDE * 20];

static uint32_t rnd(void) {
	static uint32_t s = 0x9E3779B9;
	s ^= s << 13;
	s ^= s >> 17;
	s ^= s << 5;
	return s;
}

static void fill(uint8_t *p, size_t n, int mode) {
	for (size_t i = 0; i < n; i++)
		p[i] = mode == 0 ? (uint8_t)rnd() : mode == 1 ? 0xFF : mode == 2 ? 0 : (i & 1) * 0xFF;
}

int main(int argc, char **argv) {
	HpelDSPContext c, a;

	g_flags = 0;
	ff_hpeldsp_init(&c, 0);
	g_flags = AV_CPU_FLAG_ARMV5TE;
	ff_hpeldsp_init(&a, 0);
	if (a.avg_pixels_tab[1][0] == c.avg_pixels_tab[1][0]) {
		printf("FAIL hpel avg: no ARMv5TE functions\n");
		return 1;
	}
	if (argc == 4 && !strcmp(argv[1], "bench")) {
		HpelDSPContext *d = strcmp(argv[2], "arm") ? &c : &a;
		int n = atoi(argv[3]);
		fill(g_src, sizeof(g_src), 0);
		fill(g_got, sizeof(g_got), 0);
		for (int i = 0; i < n; i++)
			for (int k = 0; k < 3; k++)
				d->avg_pixels_tab[0][k](g_got, g_src + 1 + k, STRIDE, 16);
		printf("%02x\n", g_got[n % 256]);
		return 0;
	}
	int cases = 0, fails = 0;
	for (int mode = 0; mode < 6; mode++)
		for (int size = 0; size < 2; size++)
			for (int kind = 0; kind < 5; kind++)
				for (int align = 0; align < 4; align++)
					for (int h = 1; h <= 16; h++) {
						int w = size ? 8 : 16;
						fill(g_src, sizeof(g_src), mode < 4 ? mode : 0);
						fill(g_ref, sizeof(g_ref), mode < 4 ? (mode + 1) % 4 : 0);
						memcpy(g_got, g_ref, sizeof(g_ref));
						const uint8_t *src = g_src + STRIDE + 4 + align;
						uint8_t *dst = (uint8_t *)g_ref + STRIDE + 8;
						uint8_t *out = g_got + STRIDE + 8;
						if (kind < 3) {
							c.avg_pixels_tab[size][kind](dst, src, STRIDE, h);
							a.avg_pixels_tab[size][kind](out, src, STRIDE, h);
						} else {
							/* Both dispatch tables use ARM for diagonal put. */
							int stride = STRIDE;
							if (mode >= 4) {
								src += h * STRIDE;
								dst += h * STRIDE;
								out += h * STRIDE;
								stride = -STRIDE;
							}
							int bias = kind == 3 ? 2 : 1;
							for (int y = 0; y < h; y++)
								for (int x = 0; x < w; x++) {
									int i = y * stride + x;
									int top = src[i] + src[i + 1];
									int bottom = src[i + stride] + src[i + stride + 1];
									dst[i] = (top + bottom + bias) >> 2;
								}
							if (kind == 3)
								a.put_pixels_tab[size][3](out, src, stride, h);
							else
								a.put_no_rnd_pixels_tab[size][3](out, src, stride, h);
						}
						cases++;
						if (memcmp(g_ref, g_got, sizeof(g_ref))) {
							int at = 0;
							while (g_ref[at] == g_got[at])
								at++;
							if (fails++ < 6)
								printf("FAIL w %d kind %d align %d h %d mode %d: byte %d,%d %02x, "
								       "want %02x\n",
								        w, kind, align, h, mode, at % STRIDE, at / STRIDE, g_got[at],
								        g_ref[at]);
						}
					}
	printf("%s hpel avg: %d of %d cases\n", fails ? "FAIL" : "PASS", cases - fails, cases);
	return fails != 0;
}
