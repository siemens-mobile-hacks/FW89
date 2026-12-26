/* SPDX-License-Identifier: MIT */
/*
 * The phone's memcpy and memset (os/nuttx/arch/pmb887x) under qemu-arm, byte for byte: every
 * alignment of source and destination, every length to 200 and some long ones, nothing written
 * outside, the return value, and copies onto a place below that overlaps, as memmove() makes
 * them.
 */
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>

/* Under other names (CMakeLists.txt): the test's own libc must not depend on them. */
void *fw89_memcpy(void *dst, const void *src, size_t n);
void *fw89_memset(void *dst, int c, size_t n);

#define ROOM 5000
static uint8_t src[ROOM] __attribute__((aligned(32))), got[ROOM] __attribute__((aligned(32)));
static uint8_t want[ROOM];
static int fails, runs;

static void compare(const char *what, int to, int from, int n) {
	runs++;
	for (int i = 0; i < ROOM; i++)
		if (got[i] != want[i]) {
			if (fails++ < 10)
				printf("FAIL %s to %d from %d, %d bytes: at %d %02x, want %02x\n", what, to, from, n,
				        i, got[i], want[i]);
			return;
		}
}

static void check(int to, int from, int n) {
	for (int i = 0; i < ROOM; i++)
		got[i] = want[i] = (uint8_t)(i * 7 + 3);
	for (int i = 0; i < n; i++)
		want[to + i] = src[from + i];
	if (fw89_memcpy(got + to, src + from, (size_t)n) != got + to)
		fails++;
	compare("copy", to, from, n);

	for (int i = 0; i < ROOM; i++)
		got[i] = want[i] = src[i];
	for (int i = 0; i < n; i++)
		want[to + i] = src[to + from + i];
	fw89_memcpy(got + to, got + to + from, (size_t)n);
	compare("copy down", to, from, n);

	for (int i = 0; i < ROOM; i++)
		got[i] = want[i] = src[i];
	for (int i = 0; i < n; i++)
		want[to + i] = (uint8_t)(0x85 + from);
	if (fw89_memset(got + to, 0x7785 + from, (size_t)n) != got + to)
		fails++;
	compare("set", to, from, n);
}

int main(void) {
	static const int lengths[] = {255, 256, 257, 1023, 1500, 4096};
	uint32_t s = 1;
	for (int i = 0; i < ROOM; i++) {
		s = s * 1103515245 + 12345;
		src[i] = (uint8_t)(s >> 16);
	}
	for (int n = 0; n <= 200; n++)
		for (int to = 32; to < 36; to++)
			for (int from = 0; from < 4; from++)
				check(to, from, n);
	for (int to = 0; to < 32; to++)
		for (int from = 0; from < 36; from++) {
			check(to, from, 47 + (to + from) % 50);
			check(to, from, lengths[(to + from) % 6]);
		}
	printf("%s memcpy and memset: %d of %d cases\n", fails ? "FAIL" : "PASS", runs - fails, runs);
	return fails != 0;
}
