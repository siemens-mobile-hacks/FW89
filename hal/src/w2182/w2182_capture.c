/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include "w2182-capture.h"

#define STEP_US          100u
#define MEMORY_READY_US  10000u
#define READY_US         1000u
#define STOP_POLL_MS     5u
#define STOP_POLLS       100u
#define VIEW_TIMEOUT_US  1200000u
#define STILL_TIMEOUT_US 1500000u
#define JPEG_TIMEOUT_US  1000000u
/* The stock's waits around the reset, in GSM frames. */
#define RESET_MS  W2182_FRAMES_MS(1)
#define SETTLE_MS W2182_FRAMES_MS(2)

#define SOFT_RESET      0x148u
#define SOFT_RESET_JPEG 0x008u
#define SOFT_RESET_VIP  0x400u

static void wr(const struct w2182_io *io, uint32_t reg, uint32_t value) {
	w2182_seq_write(io, reg, value);
}

uint32_t w2182_read(const struct w2182_io *io, uint32_t reg) {
	io->bus_write16(W2182_BUS_STATUS_ATI, 0);
	io->bus_write32(W2182_BUS_DATA, W2182_BUS_REG_CMD + reg);
	return io->bus_read32(W2182_BUS_DATA);
}

void w2182_delay(const struct w2182_io *io, uint32_t us) {
	uint64_t start = io->time_us();
	while (io->time_us() - start <= us) {
	}
}

/* --- SDRAM ---------------------------------------------------------------------------------- */

/* The read of register 0 pushes the write out before the wait. */
static void step(const struct w2182_io *io, uint32_t reg, uint32_t value) {
	wr(io, reg, value);
	w2182_read(io, 0);
	w2182_delay(io, STEP_US);
}

static uint32_t power_before[2];

int w2182_memory_start(const struct w2182_io *io) {
	wr(io, 0x1c4, w2182_read(io, 0x1c4) & ~3u);
	/* The pads' drive, in the stock's three steps. */
	wr(io, 0x19c, 0x1ffd1003);
	wr(io, 0x19c, 0x3fdd3033);
	wr(io, 0x19c, 0x7ddd7333);
	wr(io, 0x188, 0x11ff1000);
	wr(io, 0x190, 0x9fff8000);
	wr(io, 0x1c0, 0x203f2000);
	wr(io, 0x180, w2182_read(io, 0x180) | 4);
	if ((w2182_read(io, 0x18c) & 0x70000000) != 0x70000000) {
		/* The first start since the chip's reset. */
		wr(io, 0x194, 0xff043f7f);
		step(io, 0x18c, 0x00080010);
		step(io, 0x18c, 0x700a0010);
		w2182_delay(io, STEP_US);
	}
	/* 7 column and 11 row bits, 2 banks, CL3; the reset value has bit 24 set, which is for the
	 * other memories. */
	wr(io, 0x1a0, 0x00080100);
	step(io, 0x198, 0x01700031);
	step(io, 0x18c, 0x00600011);
	step(io, 0x198, 0x01700031);
	step(io, 0x198, 0x81700031);
	step(io, 0x198, 0x01700031);
	step(io, 0x194, 0x2c002a4a);
	int ret = 0;
	uint64_t start = io->time_us();
	while (!(w2182_read(io, 0x1b8) & 1)) {
		if (io->time_us() - start > MEMORY_READY_US) {
			ret = -EIO;
			break;
		}
	}
	wr(io, 0x1cc, 0x03826a3c);
	wr(io, 0x1f4, 0x0001faf1);
	/* The chip's own power management, on while it works with the memory. */
	power_before[0] = w2182_read(io, 0x9c);
	power_before[1] = w2182_read(io, 0x98);
	wr(io, 0x9c, 0xe178);
	wr(io, 0x98, 0x00ff40d5);
	return ret;
}

void w2182_memory_stop(const struct w2182_io *io) {
	wr(io, 0x9c, power_before[0]);
	wr(io, 0x98, power_before[1]);
	wr(io, 0x194, 0xff002a4a);
	wr(io, 0x18c, 0x00680011);
	wr(io, 0x18c, 0x706a0011);
	wr(io, 0x18c, 0x706a0010);
}

void w2182_burst(const struct w2182_io *io, bool on) {
	io->bus_write16(W2182_BUS_STATUS_ATI, 6);
	uint8_t config = io->bus_read8(0);
	io->bus_write16(W2182_BUS_STATUS_ATI, 6);
	io->bus_write8(0, on ? config | 128 : config & 127);
	io->bus_write16(W2182_BUS_STATUS_ATI, 6);
	io->bus_read8(0);
}

static bool never_ready;

void w2182_memory_read(const struct w2182_io *io, uint32_t address, uint32_t *out, unsigned int n) {
	io->bus_write16(W2182_BUS_STATUS_ATI, 0);
	io->bus_write32(W2182_BUS_DATA, address);
	/* The first word only: the others come as fast as the bus takes them. */
	uint64_t start = 0;
	while (!never_ready && !(io->bus_read16(W2182_BUS_STATUS_ATI) & W2182_BUS_READY)) {
		if (!start)
			start = io->time_us();
		else if (io->time_us() - start > READY_US)
			never_ready = true;
	}
	io->bus_read32s(W2182_BUS_DATA, out, n);
}

static void memory_write(const struct w2182_io *io, uint32_t address, uint32_t value) {
	io->bus_write16(W2182_BUS_STATUS_ATI, 0);
	io->bus_write32(W2182_BUS_DATA, address);
	io->bus_write32(W2182_BUS_DATA, value);
}

static uint32_t memory_word(const struct w2182_io *io, uint32_t address) {
	uint32_t value;
	w2182_memory_read(io, address, &value, 1);
	return value;
}

/* Every bit both ways between neighbours, in turns with values that change little or not. */
static uint32_t pattern(unsigned int i) {
	static const uint32_t steps[] = {0x807f7f80, 0x7f80807f, 0x00ffff00, 0xff0000ff};
	uint32_t mixed = i * 0x9e3779b1u;
	return i & 4 ? steps[i & 3] : mixed ^ (mixed >> 15);
}

/* Past the largest frame and the line banks. */
#define CHECK_SDRAM (W2182_SDRAM_BASE + 0x1ff000u)
#define CHECK_SRAM  (W2182_SRAM_BASE + 0x1e000u)

static unsigned int compare(const uint32_t *got, struct w2182_memory_check *out) {
	unsigned int wrong = 0;
	for (unsigned int i = 0; i < W2182_CHECK_WORDS; i++) {
		uint32_t want = pattern(i);
		if (got[i] == want)
			continue;
		wrong++;
		if (!out)
			continue;
		if (!(out->rose | out->fell))
			out->first = i * 4;
		out->rose |= got[i] & ~want;
		out->fell |= want & ~got[i];
	}
	return wrong;
}

void w2182_memory_check(
        const struct w2182_io *io, bool write, uint32_t *work, struct w2182_memory_check *out) {
	*out = (struct w2182_memory_check){0};
	never_ready = false;
	if (write) {
		for (unsigned int i = 0; i < W2182_CHECK_WORDS; i++) {
			memory_write(io, CHECK_SDRAM + i * 4, pattern(i));
			memory_write(io, CHECK_SRAM + i * 4, pattern(i));
		}
	}
	for (unsigned int i = 0; i < W2182_CHECK_WORDS; i++)
		work[i] = memory_word(io, CHECK_SDRAM + i * 4);
	out->single = compare(work, out);
	w2182_burst(io, true);
	w2182_memory_read(io, CHECK_SDRAM, work, W2182_CHECK_WORDS);
	out->burst = compare(work, out);
	w2182_memory_read(io, CHECK_SRAM, work, W2182_CHECK_WORDS);
	out->sram = compare(work, NULL);
	w2182_burst(io, false);
	out->ready = !never_ready;
}

unsigned int w2182_memory_differs(const struct w2182_io *io, uint32_t address, uint32_t *work) {
	unsigned int differs = 0;
	w2182_burst(io, true);
	w2182_memory_read(io, address, work, W2182_CHECK_WORDS);
	w2182_burst(io, false);
	for (unsigned int i = 0; i < W2182_CHECK_WORDS; i++)
		differs += memory_word(io, address + i * 4) != work[i];
	return differs;
}

static bool lone(const uint8_t *p) {
	int before = p[-1], after = p[1], middle = (before + after) / 2;
	return abs(before - after) <= 16 && abs(p[0] - middle) > 40;
}

void w2182_view_check(const struct w2182_io *io, uint32_t *work, struct w2182_view_check *out) {
	uint32_t *again = work + W2182_CHECK_WORDS / 2, address = W2182_VIEW_BASE;
	const uint8_t *row = (const uint8_t *)work;
	*out = (struct w2182_view_check){0};
	w2182_burst(io, true);
	for (unsigned int plane = 0; plane < 3; plane++) {
		unsigned int width = plane ? 160 : 320, rows = plane ? 120 : 240;
		for (unsigned int y = 0; y < rows; y++, address += width) {
			w2182_memory_read(io, address, work, width / 4);
			w2182_memory_read(io, address, again, width / 4);
			for (unsigned int i = 0; i < width / 4; i++)
				out->changed += work[i] != again[i];
			for (unsigned int x = 1; x < width - 1; x++) {
				if (lone(row + x)) {
					out->lone[plane]++;
					out->places[(address + x) % 16]++;
				}
			}
		}
	}
	w2182_burst(io, false);
}

/* --- Capture -------------------------------------------------------------------------------- */

static void acknowledge(const struct w2182_io *io) {
	wr(io, 0x1350, 0x71f);
	wr(io, 0x13e8, 0x71f);
	wr(io, 0x139c, 0x71f);
}

int w2182_capture_stop(const struct w2182_io *io) {
	int ret = -ETIMEDOUT;
	wr(io, 0x820, 0);
	for (unsigned int i = 0; i < STOP_POLLS; i++) {
		if (w2182_read(io, 0x1350) & w2182_read(io, 0x139c) & W2182_STATUS_IDLE) {
			ret = 0;
			break;
		}
		io->sleep_ms(STOP_POLL_MS);
	}
	acknowledge(io);
	wr(io, 0xc28, 0);
	wr(io, 0xc10, w2182_read(io, 0xc10) & ~6u);
	return ret;
}

/* Without the reset the JPEG block, which also scales, keeps the last frame's size. */
static void reset(const struct w2182_io *io) {
	wr(io, SOFT_RESET, SOFT_RESET_VIP | SOFT_RESET_JPEG);
	io->sleep_ms(RESET_MS);
	wr(io, SOFT_RESET, 0);
	io->sleep_ms(SETTLE_MS);
	uint32_t control = w2182_read(io, 0xc10) & ~1u;
	wr(io, 0xc10, control | 1);
	wr(io, 0xc10, control);
	wr(io, 0xc28, 0);
	wr(io, 0xc10, 0);
	wr(io, 0xc2c, 0x2a15);
}

/* 1..3 line banks of 16 lines of 4:2:2 in SRAM, written by VIP and read by the output path. */
static void line_banks(const struct w2182_io *io, unsigned int width, unsigned int banks) {
	for (unsigned int i = 0; i < 3; i++) {
		uint32_t y = W2182_SRAM_BASE + 0xe40 + (banks - 1 - i) * width * 32;
		for (unsigned int j = 0; j < 3; j++) {
			uint32_t plane = i < banks ? y + (j ? width * (8 + 8 * j) : 0) : 0;
			wr(io, 0x130c + i * 12 + j * 4, plane);
			wr(io, 0x13a4 + i * 12 + j * 4, plane);
		}
	}
	for (unsigned int j = 0; j < 3; j++)
		wr(io, 0x13c8 + j * 4, 0);
}

static void output_bank(
        const struct w2182_io *io, unsigned int n, uint32_t base, unsigned int w, unsigned int h) {
	wr(io, 0x1358 + n * 12, base);
	wr(io, 0x135c + n * 12, base ? base + w * h : 0);
	wr(io, 0x1360 + n * 12, base ? base + w * h * 5 / 4 : 0);
}

#define ZOOM_1_1    0x110u
#define VIEW_HALVED 0x100u

static void run(const struct w2182_io *io, unsigned int width, uint32_t control) {
	wr(io, 0xc24, 0);
	wr(io, 0xc10, control);
	wr(io, 0xc10, control | 4);
	acknowledge(io);
	wr(io, 0x80c, width << 17);
	wr(io, 0x820, 1);
}

/* width x height from the sensor to w x h in SDRAM: the same, or half of it. */
static void configure(const struct w2182_io *io, unsigned int width, unsigned int height,
        unsigned int w, unsigned int h, bool view) {
	unsigned int top = height == 960 ? 32 : 0, banks = view ? 3 : 2;
	wr(io, 0x90, 0x2b0);
	wr(io, 0x808, 0x0fff0000);
	wr(io, 0x810, 0x4001);
	wr(io, 0x814, 0x810);
	wr(io, 0x818, 0);
	wr(io, 0x81c, 0);
	wr(io, 0x80c, 0);
	wr(io, 0x824, 0x18);
	wr(io, 0x810, 0x4081);
	wr(io, 0x828, 0);
	wr(io, 0x1398, 0);
	wr(io, 0x810, 0x4080);
	/* Bit 0: stop after one frame. */
	wr(io, 0x814, 0x811);
	wr(io, 0x81c, 5);
	wr(io, 0x808, ((top + height - 1) << 16) | top);
	wr(io, 0x1308, 0x20 | (banks - 1));
	wr(io, 0x133c, width);
	wr(io, 0x1340, 0xf0000 | (width - 1));
	wr(io, 0x1344, 15);
	wr(io, 0x1348, 8);
	wr(io, 0x134c, 0);
	reset(io);
	wr(io, 0xc10, 0x6000);
	wr(io, 0xc10, 0x86000);
	wr(io, 0xc10, 0x886000);
	wr(io, 0xc1c, (width << 16) | height);
	wr(io, 0x13a0, 0x86020);
	wr(io, 0x13f0, 0);
	line_banks(io, width, banks);
	wr(io, 0x13d4, width);
	wr(io, 0x13d8, ((view ? height - 1 : 15) << 16) | (width - 1));
	wr(io, 0x13dc, 0xf000f);
	wr(io, 0x13e0, 8);
	wr(io, 0x13e4, 0);
	/* The zoom stage only in the viewfinder: a whole line of 1280 never goes through it. */
	wr(io, 0xc28, view ? ZOOM_1_1 : 0);
	wr(io, 0x13ec, view ? 0x56 : 0);
	wr(io, 0x1354, 0x60060);
	output_bank(io, 0, view ? W2182_VIEW_BASE : W2182_STILL_BASE, w, h);
	output_bank(io, 1, 0, w, h);
	output_bank(io, 2, 0, w, h);
	output_bank(io, 3, 0, w, h);
	wr(io, 0x1388, w);
	wr(io, 0x138c, ((h - 1) << 16) | (w - 1));
	wr(io, 0x1390, view ? 0x70007 : 0xf000f);
	wr(io, 0x1394, 8);
	run(io, width, 0x886050 | (view ? VIEW_HALVED : 0));
}

void w2182_view_start(const struct w2182_io *io) {
	configure(io, 640, 480, 320, 240, true);
}

void w2182_view_again(const struct w2182_io *io) {
	/* w2182_capture_stop took the zoom stage and the scaler's mode out. */
	wr(io, 0xc28, ZOOM_1_1);
	run(io, 640, 0x886050 | VIEW_HALVED);
}

/* Until the one frame is in memory and the capture has stopped. */
static int frame_wait(const struct w2182_io *io, uint32_t timeout_us, const volatile bool *abort,
        struct w2182_still *out) {
	const uint32_t done = W2182_BANK_DONE(0) | W2182_BANK_ANY;
	uint64_t start = io->time_us();
	bool running = true;
	int ret = 0;
	*out = (struct w2182_still){0};
	for (;;) {
		out->us = (uint32_t)(io->time_us() - start);
		out->vip = w2182_read(io, 0x1350);
		out->out = w2182_read(io, 0x139c);
		if ((out->out & done) == done)
			break;
		if (running && (out->vip & 1)) {
			wr(io, 0x820, 0);
			running = false;
		}
		if (*abort)
			ret = -ECANCELED;
		else if (out->us > timeout_us)
			ret = -ETIMEDOUT;
		if (ret)
			break;
		io->sleep_ms(1);
	}
	out->vip_errors = w2182_read(io, 0x828) & 3;
	out->memory = w2182_read(io, 0x1b8);
	int stopped = w2182_capture_stop(io);
	return ret ? ret : stopped;
}

int w2182_view_wait(
        const struct w2182_io *io, const volatile bool *abort, struct w2182_still *out) {
	return frame_wait(io, VIEW_TIMEOUT_US, abort, out);
}

/*
 * Marks at the right end of lines down the luma plane and at the end of each chroma plane: a frame
 * that was not written there, or with another width or height, leaves some in place.
 */
#define MARKS      8u
#define MARK_WORDS 4u

static uint32_t mark_address(unsigned int i, unsigned int w, unsigned int h) {
	uint32_t luma = w * h, end;
	if (i < 6)
		end = ((h - 1) * i / 5 + 1) * w;
	else
		end = luma + luma / 4 * (i - 5);
	return W2182_STILL_BASE + end - MARK_WORDS * 4;
}

static uint32_t mark_word(unsigned int i, unsigned int k) {
	return 0x5a00c3ffu ^ (0x01173b59u * (i * MARK_WORDS + k + 1));
}

static uint32_t marks_left(const struct w2182_io *io, unsigned int w, unsigned int h) {
	uint32_t left = 0;
	for (unsigned int i = 0; i < MARKS; i++) {
		unsigned int same = 0;
		for (unsigned int k = 0; k < MARK_WORDS; k++) {
			uint32_t diff = memory_word(io, mark_address(i, w, h) + k * 4) ^ mark_word(i, k);
			for (unsigned int b = 0; b < 32; b += 8)
				same += !((diff >> b) & 255);
		}
		/* Bytes, half of them: a mark that a bad memory has damaged is still one. */
		if (same * 2 >= MARK_WORDS * 4)
			left |= 1u << i;
	}
	return left;
}

void w2182_still_start(const struct w2182_io *io, unsigned int w, unsigned int h) {
	for (unsigned int i = 0; i < MARKS; i++)
		for (unsigned int k = 0; k < MARK_WORDS; k++)
			memory_write(io, mark_address(i, w, h) + k * 4, mark_word(i, k));
	configure(io, w, h, w, h, false);
}

int w2182_still_wait(const struct w2182_io *io, unsigned int w, unsigned int h,
        const volatile bool *abort, struct w2182_still *out) {
	int ret = frame_wait(io, STILL_TIMEOUT_US, abort, out);
	out->marks = marks_left(io, w, h);
	if (!ret && out->marks)
		ret = -EIO;
	return ret;
}

/* --- JPEG ----------------------------------------------------------------------------------- */

/* The output is a stream through four banks of this many bytes, one behind the other. */
#define STREAM_PITCH 0xa00u
#define STREAM_ROWS  0x90u
#define STREAM_BANK  (STREAM_PITCH * STREAM_ROWS)

static void divisors(const struct w2182_io *io, const uint8_t reciprocals[64]) {
	for (unsigned int i = 0; i < 64; i += 4)
		wr(io, 0xc14,
		        (uint32_t)reciprocals[i] << 24 | (uint32_t)reciprocals[i + 1] << 16 |
		                (uint32_t)reciprocals[i + 2] << 8 | reciprocals[i + 3]);
}

int w2182_jpeg_encode(const struct w2182_io *io, unsigned int w, unsigned int h,
        const uint8_t reciprocals[128], const volatile bool *abort, struct w2182_jpeg *out) {
	const uint32_t done = W2182_BANK_DONE(0) | W2182_STATUS_IDLE | W2182_BANK_ANY;
	*out = (struct w2182_jpeg){0};
	reset(io);
	/* Bit 14 of 0xC10 selects the table that 0xC14 fills. */
	wr(io, 0xc10, 0);
	divisors(io, reciprocals);
	wr(io, 0xc10, 0x4000);
	divisors(io, reciprocals + 64);
	wr(io, 0xc10, 0x6000);
	wr(io, 0xc10, 0x86000);
	wr(io, 0xc10, 0x886000);
	wr(io, 0xc1c, (w << 16) | h);
	wr(io, 0x13f0, 0);
	wr(io, 0x13a0, 0x80060);
	wr(io, 0x13a4, W2182_STILL_BASE);
	wr(io, 0x13a8, W2182_STILL_BASE + w * h);
	wr(io, 0x13ac, W2182_STILL_BASE + w * h * 5 / 4);
	for (uint32_t reg = 0x13b0; reg < 0x13d4; reg += 4)
		wr(io, reg, 0);
	wr(io, 0x13d4, w);
	wr(io, 0x13d8, ((h - 1) << 16) | (w - 1));
	wr(io, 0x13dc, 0xf000f);
	wr(io, 0x13e0, 8);
	wr(io, 0x13e4, 0);
	wr(io, 0x13ec, 0);
	wr(io, 0x1354, 0x60043);
	for (unsigned int i = 0; i < 4; i++) {
		uint32_t bank = W2182_JPEG_BASE + i * STREAM_BANK;
		wr(io, 0x1358 + i * 12, bank);
		wr(io, 0x135c + i * 12, bank + STREAM_BANK / 2);
		wr(io, 0x1360 + i * 12, bank + STREAM_BANK * 3 / 4);
	}
	wr(io, 0x1388, STREAM_PITCH);
	wr(io, 0x138c, ((STREAM_ROWS - 1) << 16) | (STREAM_PITCH / 2 - 1));
	wr(io, 0x1390, 0xf);
	wr(io, 0x1394, 8);
	wr(io, 0x1398, 0);
	wr(io, 0xc24, 0);
	wr(io, 0xc10, 0x886002);
	wr(io, 0xc10, 0x882002);
	divisors(io, reciprocals);
	wr(io, 0xc10, 0x886002);
	divisors(io, reciprocals + 64);
	acknowledge(io);
	wr(io, 0x13f0, 1);
	uint64_t start = io->time_us();
	int ret = 0;
	for (;;) {
		out->us = (uint32_t)(io->time_us() - start);
		out->in = w2182_read(io, 0x13e8);
		out->out = w2182_read(io, 0x139c);
		if ((out->in & done) == done && (out->out & W2182_STATUS_IDLE))
			break;
		if (*abort)
			ret = -ECANCELED;
		else if (out->us > JPEG_TIMEOUT_US)
			ret = -ETIMEDOUT;
		if (ret)
			break;
		io->sleep_ms(1);
	}
	out->bytes = (w2182_read(io, 0xc20) & 0xfffff) * 4;
	wr(io, 0x13f0, 0);
	wr(io, 0xc10, 0x886000);
	acknowledge(io);
	/* A stream as long as the luma plane has caught up with what it is made from. */
	if (!ret && (out->bytes < 4 || out->bytes > w * h))
		ret = -EIO;
	return ret;
}
