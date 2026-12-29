/* SPDX-License-Identifier: MIT */
/* hal/src/boot/sgold_flash.h: the SGOLD stocks' NOR set-up per die against their emulator traces
 * (doc/hw/sgold-startup.md facts 9-10, doc/hw/flash-chips.md fact 10). */
#include <stdio.h>
#include <stdlib.h>

#include "sgold_flash.h"

static int failures;

#define EXPECT(cond)                                                                       \
	do {                                                                               \
		if (!(cond)) {                                                             \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);         \
			failures++;                                                        \
		}                                                                          \
	} while (0)

static const struct sgold_found i880d = {0x0089, 0x880D, 0, 0x0001, 25};
static const struct sgold_found i881c = {0x0089, 0x881C, 0, 0x0001, 25};
static const struct sgold_found ws256n = {0x0001, 0x227E, 0x2230, 0x0002, 25};
static const struct sgold_found s2218 = {0x0001, 0x227E, 0x2218, 0x0002, 24};
static const struct sgold_found s2204 = {0x0001, 0x227E, 0x2204, 0x0002, 24};
static const struct sgold_found none = {0};

/* The stock S66v34 and the owner's S66 with 880D alone (fact 9 sub-fact 4). */
static void test_880d(void) {
	struct sgold_flash f;

	EXPECT(sgold_flash_of(&i880d, &none, SGOLD_LAYOUT_A, &f));
	const struct sgold_cs *c = &f.cs[0];
	EXPECT(c->kind == SGOLD_BURST && c->config_cmd == SGOLD_CONFIG_INTEL);
	EXPECT(c->window == 0xA0000020u);
	EXPECT(c->async_buscon == 0x00520600u && c->async_busap == 0x89725220u);
	EXPECT(c->step1 == 0xA0520600u && c->step2 == 0xA0520E00u);
	EXPECT(c->burst_buscon == 0xA2520E00u && c->burst_busap == 0x89321220u);
	EXPECT(c->bfcon_init == 0x3u && c->bfcon_step == 0x4203u && c->bfcon == 0x4B43u);
	EXPECT(c->config == 0x20CFu);
	EXPECT(f.cs[1].kind == SGOLD_NONE);
	/* Layout B stocks (C75v24, CX75v25) write the same. */
	struct sgold_flash b;
	EXPECT(sgold_flash_of(&i880d, &none, SGOLD_LAYOUT_B, &b));
	EXPECT(b.cs[0].burst_buscon == c->burst_buscon && b.cs[0].bfcon == c->bfcon);
}

/* SK65v50 with 880D + 881C: CS2 A2000021 / 0052266F / 42D84911, asynchronous. */
static void test_880d_881c(void) {
	struct sgold_flash f;

	EXPECT(sgold_flash_of(&i880d, &i881c, SGOLD_LAYOUT_A, &f));
	EXPECT(f.cs[0].burst_buscon == 0xA2520E00u);
	EXPECT(f.cs[1].kind == SGOLD_ASYNC && f.cs[1].window == 0xA2000020u);
	EXPECT(f.cs[1].async_buscon == 0x0052266Fu && f.cs[1].async_busap == 0x42D84911u);
}

/* The S29WS256N: C75v24 and CX75v25 BUSAP0 81B21220 and one AMD configuration write; the
 * layout A stocks that drive it write 17C0, the newer layout B ones 1FC0. */
static void test_ws256n(void) {
	struct sgold_flash a, b;

	EXPECT(sgold_flash_of(&ws256n, &none, SGOLD_LAYOUT_A, &a));
	EXPECT(sgold_flash_of(&ws256n, &none, SGOLD_LAYOUT_B, &b));
	EXPECT(a.cs[0].burst_busap == 0x81B21220u && b.cs[0].burst_busap == 0x81B21220u);
	EXPECT(a.cs[0].config_cmd == SGOLD_CONFIG_AMD_D0 && a.cs[0].config == 0x17C0u);
	EXPECT(b.cs[0].config == 0x1FC0u);
}

/* Other AMD dies take C0 at the value's address; the 2204's timing record has no asynchronous
 * part, its alias keeps only the geometry. */
static void test_amd_c0(void) {
	struct sgold_flash f;

	EXPECT(sgold_flash_of(&s2204, &none, SGOLD_LAYOUT_A, &f));
	EXPECT(f.cs[0].config_cmd == SGOLD_CONFIG_AMD_C0 && f.cs[0].config == 0x32000u);
	EXPECT(f.cs[0].window == 0xA0000030u);
	EXPECT(f.cs[0].async_buscon == 0x00420600u && f.cs[0].async_busap == 0);
	EXPECT(f.cs[0].burst_buscon == 0xA1520E00u && f.cs[0].burst_busap == 0x80928911u);
	EXPECT(f.cs[0].bfcon == 0x4943u);
	/* 2204 is in layout A's ID table only. */
	EXPECT(!sgold_flash_of(&s2204, &none, SGOLD_LAYOUT_B, &f));
}

/* The pairs of ebu_init_final: 2218 + 2218 at A1000000, both in burst; 880D + 2218 at
 * A2000000. */
static void test_pairs(void) {
	struct sgold_flash f;

	EXPECT(sgold_flash_of(&s2218, &s2218, SGOLD_LAYOUT_A, &f));
	EXPECT(f.cs[0].window == 0xA0000030u && f.cs[1].window == 0xA1000030u);
	EXPECT(f.cs[1].kind == SGOLD_BURST && f.cs[1].config == 0x63000u);
	EXPECT(f.cs[1].bfcon == f.cs[0].bfcon);
	EXPECT(sgold_flash_of(&i880d, &s2218, SGOLD_LAYOUT_B, &f));
	EXPECT(f.cs[1].kind == SGOLD_BURST && f.cs[1].window == 0xA2000030u);
	EXPECT(sgold_flash_of(&ws256n, &s2218, SGOLD_LAYOUT_A, &f));
	EXPECT(f.cs[1].kind == SGOLD_NONE);
}

static void test_replacement_pairs(void) {
	const struct sgold_found i8819 = {0x0089, 0x8819, 0, 0x0001, 25};
	const struct sgold_found *pairs[][2] = {
	        {&i880d, &i880d}, {&i880d, &ws256n}, {&ws256n, &ws256n},
	        {&ws256n, &i881c}, {&ws256n, &i880d}, {&i880d, &i8819}};
	for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
		struct sgold_flash f;
		EXPECT(sgold_flash_of(pairs[i][0], pairs[i][1], SGOLD_LAYOUT_A, &f));
		EXPECT(f.cs[0].kind == SGOLD_BURST && f.cs[0].window == 0xA0000020u);
		EXPECT(f.cs[1].kind == SGOLD_ASYNC && f.cs[1].window == 0xA2000020u);
		EXPECT(f.cs[1].async_buscon == 0x80520637u && f.cs[1].async_busap == 0xFFFFFFFFu);
		EXPECT(f.cs[1].config_cmd == SGOLD_CONFIG_NONE);
	}
}

/* No burst where no stock bursts: 881C on CS0 (the stocks stop), dies outside the table, a
 * command set the stock's configuration write refuses, nothing on CS0. */
static void test_async_kept(void) {
	struct sgold_flash f;
	struct sgold_found perf = i880d, unknown = {0x0089, 0x8866, 0, 0x0001, 25};

	perf.cmdset = 0x0200;
	EXPECT(!sgold_flash_of(&i881c, &none, SGOLD_LAYOUT_A, &f));
	EXPECT(!sgold_flash_of(&unknown, &none, SGOLD_LAYOUT_A, &f));
	EXPECT(!sgold_flash_of(&perf, &none, SGOLD_LAYOUT_A, &f));
	EXPECT(!sgold_flash_of(&none, &i880d, SGOLD_LAYOUT_A, &f));
	EXPECT(f.cs[0].kind == SGOLD_NONE && f.cs[1].kind == SGOLD_NONE);
}

static void test_layout(void) {
	EXPECT(sgold_layout("S66") == SGOLD_LAYOUT_A && sgold_layout("S65") == SGOLD_LAYOUT_A);
	EXPECT(sgold_layout("SK65") == SGOLD_LAYOUT_A && sgold_layout("") == SGOLD_LAYOUT_A);
	EXPECT(sgold_layout("CX75") == SGOLD_LAYOUT_B && sgold_layout("ME75") == SGOLD_LAYOUT_B);
}

int main(void) {
	test_880d();
	test_880d_881c();
	test_ws256n();
	test_amd_c0();
	test_pairs();
	test_replacement_pairs();
	test_async_kept();
	test_layout();
	if (failures)
		return EXIT_FAILURE;
	puts("sgold_flash: ok");
	return 0;
}
