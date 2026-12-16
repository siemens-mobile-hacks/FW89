/* SPDX-License-Identifier: MIT */
/*
 * hal/dsp against the mask ROM's boot loop, without the startup stream: start and reset with
 * the mask ID, DLOAD/DREAD and PLOAD/PREAD round trips, record limits, shared RAM, the
 * communication flags, the clock gate and the DSP-to-ARM interrupt lines (raised by software
 * through the SRC's set bit). The DSP clock selection is restored at the end.
 */
#include <stdint.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <pmb887x.h>

#include "../tap.h"

#define XRAM    0x1000u /* scratch data RAM: nothing runs there before the stream is sent */
#define PRAM    0x1B00u /* scratch program RAM, in the stream's free range */
#define SCRATCH 0x300u  /* shared words outside the boot area */

static volatile unsigned int irq_count[HAL_DSP_IRQ_LINES];
static volatile uint32_t irq_src;

static void on_irq(int irq, void *arg) {
	unsigned int line = (unsigned int)(uintptr_t)arg;

	irq_src = SCU_DSP_SRC(line);
	if ((unsigned int)irq == VIC_SCU_DSP0_IRQ + line)
		irq_count[line]++;
}

static void test_boot_records(void) {
	uint16_t out[8], in[8], big[4];
	unsigned int same = 0;

	for (unsigned int i = 0; i < 8; i++)
		out[i] = (uint16_t)(0xA5C3u ^ (i * 0x1111u));
	tap_eq_u32("DLOAD 8 words", 0, (uint32_t)hal_dsp_boot_write(HAL_DSP_DLOAD, XRAM, out, 8));
	tap_eq_u32("DREAD them", 0, (uint32_t)hal_dsp_boot_read(HAL_DSP_DREAD, XRAM, in, 8));
	for (unsigned int i = 0; i < 8; i++)
		same += in[i] == out[i];
	tap_eq_u32("DREAD returns the DLOAD words", 8, same);

	tap_eq_u32("PLOAD 4 words", 0, (uint32_t)hal_dsp_boot_write(HAL_DSP_PLOAD, PRAM, out, 4));
	tap_eq_u32("PREAD them", 0, (uint32_t)hal_dsp_boot_read(HAL_DSP_PREAD, PRAM, in, 4));
	same = 0;
	for (unsigned int i = 0; i < 4; i++)
		same += in[i] == out[i];
	tap_eq_u32("PREAD returns the PLOAD words", 4, same);

	tap_ok(hal_dsp_boot_write(HAL_DSP_DREAD, XRAM, big, 1) < 0, "write with a read type refused");
	tap_ok(hal_dsp_boot_read(HAL_DSP_PLOAD, XRAM, big, 1) < 0, "read with a write type refused");
	tap_ok(hal_dsp_boot_write(HAL_DSP_DLOAD, XRAM, big, HAL_DSP_BOOT_MAX_WORDS + 1) < 0,
	        "record over the boot area refused");
	tap_eq_u32("flag 0 idle after the records", 0, hal_dsp_flags() & 1u);
}

static void test_shared_and_flags(void) {
	uint16_t w[4] = {0x1234, 0x5678, 0x9ABC, 0xDEF0}, r[4] = {0};

	hal_dsp_shared_write(SCRATCH, w, 4);
	hal_dsp_shared_read(SCRATCH, r, 4);
	tap_ok(r[0] == w[0] && r[3] == w[3], "shared write/read");
	tap_eq_u32("shared word at ARM 0xF6001000 + 2n", 0x5678,
	        *(volatile uint16_t *)(DSP_RAM_BASE + 2 * (SCRATCH + 1)));
	const int32_t samples[] = {0x56781234, (int32_t)0xDEF09ABC};
	uint16_t stereo[8] = {0};
	hal_dsp_shared_write_s32(SCRATCH, samples, 2);
	hal_dsp_shared_read_stride(SCRATCH, stereo + 1, 4, 2);
	tap_ok(stereo[0] == 0 && stereo[1] == w[0] && stereo[3] == w[1] && stereo[5] == w[2] &&
	                stereo[6] == 0 && stereo[7] == w[3],
	        "split 32-bit words and read one interleaved channel");
	hal_dsp_shared_fill(SCRATCH, 0xBEEF, 3);
	tap_ok(hal_dsp_shared_get(SCRATCH + 2) == 0xBEEF && hal_dsp_shared_get(SCRATCH + 3) == w[3],
	        "fill stops after n words");
	hal_dsp_shared_set(SCRATCH, 0x0042);
	tap_eq_u32("set/get", 0x0042, hal_dsp_shared_get(SCRATCH));

	_Alignas(2) const uint8_t bytes[] = {0xFF, 0x12, 0x34, 0x56, 0x78, 0x9A};
	hal_dsp_shared_write_be(SCRATCH, bytes + 1, 5);
	hal_dsp_shared_read(SCRATCH, r, 4);
	tap_ok(r[0] == 0x1234 && r[1] == 0x5678 && r[2] == 0x9A00 && r[3] == w[3],
	        "unaligned big-endian bytes, odd tail padded");
	hal_dsp_shared_write_be(SCRATCH, bytes, 4);
	hal_dsp_shared_write_be(SCRATCH, bytes, 0);
	hal_dsp_shared_read(SCRATCH, r, 4);
	tap_ok(r[0] == 0xFF12 && r[1] == 0x3456 && r[2] == 0x9A00 && r[3] == w[3],
	        "even and empty byte writes stop at the boundary");

	hal_dsp_flags_set(1u << 12);
	tap_eq_u32("flag 12 set", 1u << 12, hal_dsp_flags() & (1u << 12));
	hal_dsp_flags_clear(1u << 12);
	tap_eq_u32("flag 12 cleared", 0, hal_dsp_flags() & (1u << 12));
}

static void test_irq(void) {
	for (unsigned int line = 0; line < HAL_DSP_IRQ_LINES; line++) {
		uint64_t start;

		tap_eq_u32(
		        "attach", 0, (uint32_t)hal_dsp_irq_attach(line, on_irq, (void *)(uintptr_t)line));
		irq_count[line] = 0;
		SCU_DSP_SRC(line) = SCU_DSP_SRC(line) | MOD_SRC_SETR;
		start = hal_time_us();
		while (irq_count[line] == 0 && hal_time_us() - start < 10000)
			;
		tap_eq_u32("line raised by software: handler ran once", 1, irq_count[line]);
		tap_eq_u32("request cleared before the handler", 0, irq_src & MOD_SRC_SRR);
		hal_dsp_irq_enable(line, false);
		SCU_DSP_SRC(line) = SCU_DSP_SRC(line) | MOD_SRC_SETR;
		hal_udelay(1000);
		tap_eq_u32("disabled line: no call", 1, irq_count[line]);
		SCU_DSP_SRC(line) = MOD_SRC_CLRR;
	}
	tap_ok(hal_dsp_irq_attach(HAL_DSP_IRQ_LINES, on_irq, 0) < 0, "line 4 refused");
	tap_ok(hal_dsp_irq_attach(0, 0, 0) < 0, "no handler refused");
}

HALTEST_SUITE(dsp) {
	uint32_t con2 = CGU_CON2 & (CGU_CON2_DSP_CLKSEL | CGU_CON2_MS_CLKSEL);
	uint16_t mask = 0;

	tap_eq_u32("start", 0, (uint32_t)hal_dsp_start(&mask));
	tap_eq_u32("mask ROM ID", fw89_board()->dsp_rom, mask);
	tap_eq_u32("DSP_CLC = RMC 1", 0x100, DSP_CLC);
	tap_eq_u32("CGU_CON2 DSP on PHASE1, MS on PLL",
	        CGU_CON2_DSP_CLKSEL_PHASE1 | CGU_CON2_MS_CLKSEL_PLL,
	        CGU_CON2 & (CGU_CON2_DSP_CLKSEL | CGU_CON2_MS_CLKSEL));
	tap_eq_u32("PHASE1 powered", CGU_OSC_PHASE1_POWER_UP | CGU_OSC_PHASE1_BYPASS_N,
	        CGU_OSC & (CGU_OSC_PHASE1_POWER_UP | CGU_OSC_PHASE1_BYPASS_N));

	test_boot_records();
	test_shared_and_flags();

	hal_dsp_clock(false);
	tap_eq_u32("gated: DSP_CLKSEL disabled", CGU_CON2_DSP_CLKSEL_DISABLE,
	        CGU_CON2 & CGU_CON2_DSP_CLKSEL);
	mask = 0;
	tap_eq_u32("reset", 0, (uint32_t)hal_dsp_reset(&mask));
	tap_eq_u32("mask ROM ID after reset", fw89_board()->dsp_rom, mask);
	tap_eq_u32("clock on again after reset", CGU_CON2_DSP_CLKSEL_PHASE1,
	        CGU_CON2 & CGU_CON2_DSP_CLKSEL);
	test_boot_records();

	test_irq();

	hal_dsp_clock(false);
	CGU_CON2 = (CGU_CON2 & ~(CGU_CON2_DSP_CLKSEL | CGU_CON2_MS_CLKSEL)) | con2;
}
