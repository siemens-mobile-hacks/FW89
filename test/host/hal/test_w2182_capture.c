/* SPDX-License-Identifier: MIT */
/*
 * The W2182's memory and camera path (hal/src/w2182/w2182_capture.c) on a model of the chip that
 * is as strict as the real one seems to be: the scaler keeps a picture's size until its soft
 * reset, and the SDRAM damages data until its timing registers are set.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../lib/check.h"
#include "w2182-capture.h"

#define FRAME_US 133000u

static uint32_t regs[0x2000 / 4];
static uint8_t sdram[0x200000], sram[0x20000];
static uint8_t index_regs[32];
static uint32_t command;
static bool commanded;
static unsigned int selected;
static uint64_t now_us, frame_at;
static unsigned int kept_w, kept_h; /* the scaler's input size; 0 after a reset */
static unsigned int next_bank, frames;
static uint8_t divisor_table[2][64];
static unsigned int divisor_at;
static uint32_t stream_bytes = 96;
static uint8_t shade; /* of the next frame */

/* Faults. */
static bool no_reset, no_frames, no_power_up, bad_memory, stuck_status;
static unsigned int lost_rows; /* of a frame's end */

static uint32_t *reg(uint32_t address) {
	return &regs[address / 4];
}

static uint8_t *memory(uint32_t address) {
	if (address >= 0x100000 && address < 0x120000)
		return sram + address - 0x100000;
	if (address >= 0x800000 && address < 0xa00000)
		return sdram + address - 0x800000;
	return NULL;
}

static void plane(
        uint32_t base, unsigned int pitch, unsigned int w, unsigned int h, uint8_t value) {
	for (unsigned int y = 0; base && y < h; y++)
		for (unsigned int x = 0; x < w; x++)
			*memory(base + y * pitch + x) = (uint8_t)(value + x + y);
}

static void frame(void) {
	unsigned int shift = *reg(0xc10) >> 8 & 3, bank = next_bank;
	unsigned int w = kept_w >> shift, h = (kept_h >> shift) - lost_rows, pitch = *reg(0x1388);
	const uint32_t *pointers = reg(0x1358 + bank * 12);
	plane(pointers[0], pitch, w, h, shade);
	plane(pointers[1], pitch / 2, w / 2, h / 2, shade);
	plane(pointers[2], pitch / 2, w / 2, h / 2, shade);
	shade += 17;
	frames++;
	next_bank = bank < (*reg(0x1354) & 3) ? bank + 1 : 0;
	uint32_t status = 0x200u | 1u | 2u << bank;
	*reg(0x1350) |= status;
	*reg(0x139c) = (*reg(0x139c) & 0x11e) | status | bank << 5 | (frames & 31) << 11;
	if (*reg(0x814) & 1)
		*reg(0x820) = 0;
}

static void run_until(uint64_t time) {
	while ((*reg(0x820) & 1) && !no_frames && frame_at <= time) {
		now_us = frame_at;
		frame_at += FRAME_US;
		frame();
	}
	now_us = time;
}

static void write_reg(uint32_t address, uint32_t value) {
	if (address == 0x1350 || address == 0x139c || address == 0x13e8) {
		*reg(address) &= ~(value & 0x21f);
		return;
	}
	if (address == 0x148 && (value & 0x408) == 0x408 && !no_reset)
		kept_w = 0;
	if (address == 0x148 && (value & 8))
		divisor_at = 0;
	if (address == 0xc14) {
		for (int i = 0; i < 4; i++)
			divisor_table[*reg(0xc10) >> 14 & 1][divisor_at + (unsigned)i] =
			        (uint8_t)(value >> (24 - 8 * i));
		divisor_at = (divisor_at + 4) % 64;
	}
	if (address == 0x13f0 && (value & 1) && !no_frames) {
		CHECK_INT(*reg(0xc10), 0x886002);
		CHECK_INT(*reg(0xc1c), 1280u << 16 | 1024);
		CHECK_INT(*reg(0x13a4), W2182_STILL_BASE);
		memset(memory(*reg(0x1358)), 0x55, stream_bytes);
		memory(*reg(0x1358))[stream_bytes - 2] = 0xff;
		memory(*reg(0x1358))[stream_bytes - 1] = 0xd9;
		*reg(0xc20) = stream_bytes / 4;
		*reg(0x13e8) = 0x303;
		*reg(0x139c) = 0x303;
	}
	if (address == 0x820 && (value & 1) && !(*reg(0x820) & 1)) {
		if (!kept_w) {
			kept_w = *reg(0xc1c) >> 16;
			kept_h = *reg(0xc1c) & 0xffff;
			next_bank = 0;
		}
		frame_at = now_us + FRAME_US;
	}
	*reg(address) = value;
}

static uint32_t read_reg(uint32_t address) {
	uint32_t value = *reg(address);
	if (address == 0x1350 || address == 0x139c)
		value |= !(*reg(0x820) & 1) && !stuck_status ? 0x100 : 0;
	if (address == 0x1b8)
		value = !no_power_up && (*reg(0x18c) & 1) && *reg(0x1a0) == 0x00080100;
	return value;
}

static uint32_t read_memory(uint32_t address) {
	uint32_t value;
	memcpy(&value, memory(address), 4);
	bool sdram_off = address >= 0x800000 && (bad_memory || *reg(0x1cc) != 0x03826a3c);
	return sdram_off && address % 64 == 8 ? value | 0x00100000 : value;
}

static void bus_write16(uint32_t off, uint16_t value) {
	CHECK_INT(off, W2182_BUS_STATUS_ATI);
	commanded = false;
	selected = value & 31;
}

static uint16_t bus_read16(uint32_t off) {
	(void)off;
	now_us++;
	return W2182_BUS_READY;
}

static void bus_write32(uint32_t off, uint32_t value) {
	(void)off;
	now_us++;
	if (!commanded) {
		command = value;
		commanded = true;
	} else if (command & 0xf00000) {
		CHECK(memory(command) != NULL);
		memcpy(memory(command), &value, 4);
		command += 4;
	} else {
		write_reg(command - W2182_BUS_REG_CMD, value);
	}
}

static uint32_t bus_read32(uint32_t off) {
	(void)off;
	run_until(now_us + 1);
	return command & 0xf00000 ? read_memory(command) : read_reg(command - W2182_BUS_REG_CMD);
}

static void bus_read32s(uint32_t off, uint32_t *out, unsigned int n) {
	(void)off;
	/* More than a word from one address only with the prefetch on. */
	CHECK(n == 1 || (index_regs[6] & 128));
	for (unsigned int i = 0; i < n; i++)
		out[i] = read_memory(command + i * 4);
}

static void bus_write8(uint32_t off, uint8_t value) {
	(void)off;
	index_regs[selected] = value;
}

static uint8_t bus_read8(uint32_t off) {
	(void)off;
	return index_regs[selected];
}

static void sleep_ms(uint32_t ms) {
	run_until(now_us + ms * 1000u);
}

static uint64_t time_us(void) {
	return ++now_us;
}

static const struct w2182_io io = {
        .bus_write16 = bus_write16,
        .bus_read16 = bus_read16,
        .bus_write32 = bus_write32,
        .bus_read32 = bus_read32,
        .bus_read32s = bus_read32s,
        .bus_write8 = bus_write8,
        .bus_read8 = bus_read8,
        .sleep_ms = sleep_ms,
        .time_us = time_us,
};

static void reset_chip(void) {
	memset(regs, 0, sizeof(regs));
	memset(index_regs, 0, sizeof(index_regs));
	memset(sdram, 0xa5, sizeof(sdram));
	*reg(0x180) = 0x343;
	*reg(0x1a0) = 0x01080100;
	kept_w = kept_h = next_bank = frames = 0;
	no_reset = no_frames = no_power_up = bad_memory = stuck_status = false;
	lost_rows = 0;
	shade = 3;
}

static void test_memory(void) {
	static uint32_t work[W2182_CHECK_WORDS];
	struct w2182_memory_check r;
	reset_chip();
	w2182_memory_check(&io, true, work, &r);
	CHECK(r.single > 0);
	CHECK(r.burst > 0);
	CHECK_INT(r.rose, 0x00100000);
	CHECK_INT(r.fell, 0);
	CHECK_INT(r.sram, 0);
	CHECK(r.ready);
	CHECK_INT(w2182_memory_start(&io), 0);
	CHECK_INT(*reg(0x180), 0x347);
	w2182_memory_check(&io, false, work, &r);
	CHECK_INT(r.single, 0);
	CHECK_INT(r.burst, 0);
	CHECK_INT(r.rose | r.fell, 0);
	CHECK_INT(index_regs[6] & 128, 0);
	no_power_up = true;
	CHECK_INT(w2182_memory_start(&io), -EIO);
}

static void test_view(void) {
	const volatile bool stop = true, go = false;
	unsigned int bank = 9;
	reset_chip();
	CHECK_INT(w2182_memory_start(&io), 0);
	w2182_view_start(&io);
	CHECK_INT(w2182_view_wait(&io, &go, &bank), 0);
	CHECK_INT(bank, 0);
	CHECK_INT(*memory(W2182_VIEW_BANK(0)), 3);
	CHECK(!w2182_view_overwritten(&io, bank));
	CHECK_INT(w2182_view_wait(&io, &go, &bank), 0);
	CHECK_INT(bank, 1);
	CHECK_INT(*memory(W2182_VIEW_BANK(1) + 319 + 239 * 320), (3 + 17 + 319 + 239) & 255);
	/* The chip writes the bank again from the end of the next frame on. */
	sleep_ms(FRAME_US / 1000 - 10);
	CHECK(!w2182_view_overwritten(&io, bank));
	sleep_ms(20);
	CHECK(w2182_view_overwritten(&io, bank));
	/* It is stopped with the last whole frame in memory. */
	CHECK_INT(w2182_view_wait(&io, &go, &bank), 0);
	uint8_t last = shade;
	CHECK_INT(w2182_view_hold(&io, &bank), 0);
	sleep_ms(3 * FRAME_US / 1000);
	CHECK_INT(shade, last);
	CHECK(!(*reg(0x820) & 1));
	w2182_view_start(&io);
	CHECK_INT(w2182_view_wait(&io, &stop, &bank), -ECANCELED);
	no_frames = true;
	CHECK_INT(w2182_view_wait(&io, &go, &bank), -ETIMEDOUT);
}

static int still(unsigned int h, struct w2182_still *r) {
	const volatile bool go = false;
	w2182_still_start(&io, 1280, h);
	return w2182_still_wait(&io, 1280, h, &go, r);
}

static void test_still(void) {
	struct w2182_still r;
	const volatile bool go = false, stop = true;
	unsigned int bank;
	reset_chip();
	CHECK_INT(w2182_memory_start(&io), 0);
	w2182_view_start(&io);
	CHECK_INT(w2182_view_wait(&io, &go, &bank), 0);
	CHECK_INT(w2182_capture_stop(&io), 0);
	CHECK_INT(still(1024, &r), 0);
	CHECK_INT(r.marks, 0);
	/* The zoom stage's lines are too short for a whole one of 1280. */
	CHECK_INT(*reg(0x13ec), 0);
	CHECK_INT(*reg(0xc28), 0);
	uint8_t first = *memory(W2182_STILL_BASE);
	CHECK_INT(*memory(W2182_STILL_BASE + 1280 * 1024 - 1), (uint8_t)(first + 1279 + 1023));
	CHECK_INT(still(960, &r), 0);
	CHECK_INT(*reg(0x808), (991u << 16) | 32);

	/* What the first field test saved: a frame of the viewfinder's size, reported as done. */
	w2182_view_start(&io);
	CHECK_INT(w2182_view_wait(&io, &go, &bank), 0);
	CHECK_INT(w2182_view_wait(&io, &go, &bank), 0);
	CHECK_INT(w2182_capture_stop(&io), 0);
	no_reset = true;
	CHECK_INT(still(1024, &r), -EIO);
	CHECK((r.out & W2182_BANK_ANY) != 0);
	CHECK_INT(r.marks, 0xff);
	no_reset = false;

	lost_rows = 16;
	CHECK_INT(still(1024, &r), -EIO);
	CHECK_INT(r.marks, 0xe0);
	/* Marks that the memory damages still count. */
	bad_memory = true;
	CHECK_INT(still(1024, &r), -EIO);
	CHECK_INT(r.marks, 0xe0);
	bad_memory = false;
	lost_rows = 0;

	no_frames = true;
	CHECK_INT(still(1024, &r), -ETIMEDOUT);
	CHECK_INT(r.marks, 0xff);
	w2182_still_start(&io, 1280, 1024);
	CHECK_INT(w2182_still_wait(&io, 1280, 1024, &stop, &r), -ECANCELED);
	no_frames = false;
	stuck_status = true;
	CHECK_INT(w2182_capture_stop(&io), -ETIMEDOUT);
	CHECK_INT(still(1024, &r), -ETIMEDOUT);
	stuck_status = false;
	CHECK_INT(still(1024, &r), 0);
}

static void test_jpeg(void) {
	const volatile bool go = false;
	struct w2182_still r;
	struct w2182_jpeg j;
	uint8_t reciprocals[128];
	for (unsigned int i = 0; i < 128; i++)
		reciprocals[i] = (uint8_t)(i + 1);
	reset_chip();
	CHECK_INT(w2182_memory_start(&io), 0);
	CHECK_INT(still(1024, &r), 0);
	CHECK_INT(w2182_jpeg_encode(&io, 1280, 1024, reciprocals, &go, &j), 0);
	CHECK_INT(j.bytes, stream_bytes);
	CHECK(!memcmp(divisor_table, reciprocals, sizeof(reciprocals)));
	const uint8_t *data = memory(W2182_JPEG_BASE);
	CHECK(w2182_jpeg_plausible(data, j.bytes));
	CHECK(!w2182_jpeg_plausible(data, j.bytes - 1));
	no_frames = true;
	CHECK_INT(w2182_jpeg_encode(&io, 1280, 1024, reciprocals, &go, &j), -ETIMEDOUT);
	no_frames = false;
	/* A stream longer than the luma has run over the picture it is made from. */
	stream_bytes = 1280 * 1024 + 4;
	CHECK_INT(w2182_jpeg_encode(&io, 1280, 1024, reciprocals, &go, &j), -EIO);

	static const uint8_t filled[] = {1, 0xff, 0, 2, 0xff, 0xff, 0xff, 0xd9};
	static const uint8_t marker[] = {1, 0xff, 0xc4, 2, 3, 4, 0xff, 0xd9};
	CHECK(w2182_jpeg_plausible(filled, sizeof(filled)));
	CHECK(!w2182_jpeg_plausible(marker, sizeof(marker)));
}

int main(void) {
	test_jpeg();
	test_memory();
	test_view();
	test_still();
	return check_result("test_w2182_capture");
}
