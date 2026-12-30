// SPDX-License-Identifier: MIT
#include "intel_chip.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PARTS  (CHIP_SIZE / CHIP_PART)
#define BLOCKS (CHIP_SIZE / CHIP_BLOCK)

enum mode { ARRAY, STATUS, ID, CFI };
enum op { NONE, PROGRAM, ERASE, LOCK };

uint32_t intel_ebu_buscon[8];
uint64_t intel_now;
uint32_t intel_erase_us, intel_program_us, intel_suspend_us;
uint32_t intel_irq_after_busy_us;
bool intel_stuck_next, intel_no_buffer;
unsigned intel_buffer_words, intel_bad, intel_erases, intel_programs, intel_suspends, intel_resumes, intel_commands;
char intel_bad_what[160];

static uint8_t *mem;
static enum mode mode[PARTS];
static bool locked[BLOCKS];
static uint16_t sr;
static uint16_t setup; /* the first cycle of a two-cycle command */
static uint32_t setup_part, words_left, words;
static bool counting;
static struct {
	uint32_t off;
	uint16_t value;
} buffer[512];
static struct {
	enum op op;
	uint32_t block, part;
	uint64_t end;
	bool stuck, suspending, suspended;
	uint64_t left, suspend_at;
} busy, outer;

static void bad(const char *fmt, ...) {
	if (intel_bad++ == 0) {
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(intel_bad_what, sizeof(intel_bad_what), fmt, ap);
		va_end(ap);
	}
}

void intel_init(void) {
	if (!mem)
		mem = malloc(CHIP_SIZE);
	memset(mem, 0xFF, CHIP_SIZE);
	memset(mode, 0, sizeof(mode));
	memset(&busy, 0, sizeof(busy));
	memset(&outer, 0, sizeof(outer));
	for (unsigned i = 0; i < BLOCKS; i++)
		locked[i] = true;
	for (unsigned i = 0; i < 8; i++)
		intel_ebu_buscon[i] = 1u << 31;
	sr = 0x80;
	setup = 0;
	words_left = 0;
	counting = false;
	intel_erase_us = 900000;
	intel_program_us = 500;
	intel_suspend_us = 20;
	intel_irq_after_busy_us = 0;
	intel_stuck_next = intel_no_buffer = false;
	intel_buffer_words = intel_bad = intel_erases = intel_programs = intel_suspends = intel_resumes = intel_commands = 0;
	intel_bad_what[0] = 0;
}

uint8_t *intel_mem(uint32_t addr) {
	return mem + (addr - CHIP_BASE);
}

static void end(void) {
	if (busy.op == ERASE)
		memset(mem + busy.block * CHIP_BLOCK, 0xFF, CHIP_BLOCK);
	if (busy.op == PROGRAM)
		for (uint32_t i = 0; i < words; i++) {
			mem[buffer[i].off] &= (uint8_t)buffer[i].value;
			mem[buffer[i].off + 1] &= (uint8_t)(buffer[i].value >> 8);
		}
	busy.op = NONE;
	busy.suspending = false;
	sr |= 0x80;
	if (outer.op == ERASE) {
		busy = outer;
		outer.op = NONE;
		sr |= 0x40;
	}
}

static void tick(void) {
	if (busy.op == NONE || busy.suspended)
		return;
	if (!busy.stuck && intel_now >= busy.end) {
		end();
	} else if (busy.suspending && intel_now >= busy.suspend_at) {
		busy.suspending = false;
		busy.suspended = true;
		busy.left = busy.end - intel_now;
		sr |= busy.op == ERASE ? 0xC0 : 0x84;
	}
}

void intel_release(void) {
	busy.stuck = false;
	busy.end = intel_now;
	tick();
}

bool intel_busy(void) {
	tick();
	return busy.op != NONE;
}

bool intel_suspended(void) {
	return busy.suspended;
}

static bool running(void) {
	return busy.op != NONE && !busy.suspended;
}

static uint8_t cfi_byte(uint32_t i) {
	static const struct {
		uint8_t at, value;
	} t[] = {
	        {0x10, 'Q'}, {0x11, 'R'}, {0x12, 'Y'}, {0x14, 0x02}, {0x15, 0x40}, {0x1F, 6}, {0x20, 9},
	        {0x21, 10}, {0x23, 1}, {0x24, 1}, {0x25, 2}, {0x27, 26}, {0x2A, 10}, {0x2C, 1},
	        {0x2D, 0xFF}, {0x30, 0x04}, {0x40, 'P'}, {0x41, 'R'}, {0x42, 'I'}, {0x43, '1'},
	        {0x44, '3'}, {0x45, 0x06}, {0x46, 0x02}, {0x49, 1}, {0x50, 1}, {0x51, PARTS}, {0x56, 1},
	        {0x57, CHIP_PART / CHIP_BLOCK - 1}, {0x5A, CHIP_BLOCK >> 16},
	};
	for (unsigned k = 0; k < sizeof(t) / sizeof(t[0]); k++)
		if (t[k].at == i)
			return t[k].value;
	return 0;
}

uint16_t intel_read(uint32_t addr) {
	uint32_t off = addr - CHIP_BASE, p = off / CHIP_PART;

	intel_now++;
	tick();
	if (off >= CHIP_SIZE) {
		bad("read outside the chip at %08x", addr);
		return 0;
	}
	if (setup == 0xE9 && p == setup_part)
		return intel_no_buffer ? 0 : 0x80;
	if (mode[p] == STATUS || (running() && p == busy.part)) {
		if (mode[p] == ARRAY)
			bad("data read at %08x of a busy partition", addr);
		if (busy.suspending && intel_irq_after_busy_us) {
			/* The CPU services an interrupt between reading busy and checking the time. */
			intel_now += intel_irq_after_busy_us;
			intel_irq_after_busy_us = 0;
		}
		return sr;
	}
	if (mode[p] == ID)
		return off % CHIP_BLOCK == 4 ? locked[off / CHIP_BLOCK] : off % 0x10000 == 0 ? 0x20 : 0x8819;
	if (mode[p] == CFI)
		return cfi_byte((off & 0xFFFF) / 2);
	if ((busy.suspended && off / CHIP_BLOCK == busy.block) ||
	        (outer.op && off / CHIP_BLOCK == outer.block))
		bad("data read at %08x of a half-erased block", addr);
	return (uint16_t)(mem[off] | mem[off + 1] << 8);
}

uint16_t intel_peek(uint32_t addr) {
	uint32_t off = addr - CHIP_BASE, p = off / CHIP_PART;

	tick();
	if (mode[p] != ARRAY || (running() && p == busy.part))
		return sr;
	/* The cells of a block whose erase is suspended hold anything. */
	if (busy.suspended && off / CHIP_BLOCK == busy.block)
		return 0x5555;
	return (uint16_t)(mem[off] | mem[off + 1] << 8);
}

const void *(*intel_racy)(uint32_t addr);

const void *intel_ptr(uint32_t addr) {
	if (intel_racy)
		return intel_racy(addr);
	intel_read(addr & ~1u);
	uint32_t p = (addr - CHIP_BASE) / CHIP_PART;
	if (mode[p] != ARRAY)
		bad("data read at %08x of a partition in mode %d", addr, mode[p]);
	return intel_mem(addr);
}

static void begin(enum op op, uint32_t off, uint32_t us) {
	if (op == PROGRAM && busy.op == ERASE)
		outer = busy;
	busy.op = op;
	busy.block = off / CHIP_BLOCK;
	busy.part = off / CHIP_PART;
	busy.end = intel_now + us;
	busy.stuck = intel_stuck_next;
	busy.suspended = busy.suspending = false;
	intel_stuck_next = false;
	mode[busy.part] = STATUS;
	sr &= ~0x80;
}

static void refuse(uint32_t p, uint16_t bits) {
	mode[p] = STATUS;
	sr |= bits;
}

static void second_cycle(uint32_t off, uint32_t p, uint16_t value) {
	uint16_t first = setup;

	setup = 0;
	if (p != setup_part) {
		bad("command %02x continued in another partition", first);
		return;
	}
	switch (first) {
		case 0x20:
			if (value != 0xD0)
				refuse(p, 0x30);
			else if (locked[off / CHIP_BLOCK])
				refuse(p, 0x22);
			else {
				intel_erases++;
				begin(ERASE, off, intel_erase_us);
			}
			return;
		case 0x41:
			words = 1;
			buffer[0].off = off;
			buffer[0].value = value;
			if (locked[off / CHIP_BLOCK]) {
				refuse(p, 0x12);
				return;
			}
			intel_programs++;
			begin(PROGRAM, off, intel_program_us);
			return;
		case 0x60:
			if (value != 0xD0 && value != 0x01) {
				refuse(p, 0x30);
				return;
			}
			locked[off / CHIP_BLOCK] = value == 0x01;
			mode[p] = STATUS;
			return;
		case 0xBC:
			mode[p] = STATUS;
			for (uint32_t i = 0; i < CHIP_BLOCK; i++)
				if (mem[off / CHIP_BLOCK * CHIP_BLOCK + i] != 0xFF) {
					sr |= 0x20;
					break;
				}
			return;
		case 0xE9:
			if (!counting) {
				counting = true;
				words = 0;
				intel_buffer_words = words_left = value + 1u;
				setup = 0xE9;
				return;
			}
			if (words_left) {
				buffer[words].off = off;
				buffer[words++].value = value;
				words_left--;
				setup = 0xE9;
				return;
			}
			counting = false;
			if (value != 0xD0)
				refuse(p, 0x30);
			else if (locked[off / CHIP_BLOCK])
				refuse(p, 0x12);
			else {
				intel_programs++;
				begin(PROGRAM, off, intel_program_us);
			}
			return;
		default:
			bad("setup %02x", first);
	}
}

void intel_write(uint32_t addr, uint16_t value) {
	uint32_t off = addr - CHIP_BASE, p = off / CHIP_PART;

	intel_now++;
	intel_commands++;
	tick();
	if (off >= CHIP_SIZE || (intel_ebu_buscon[4] & 1u << 31)) {
		bad("write at %08x outside the chip or its window", addr);
		return;
	}
	/* M18 discards an unfinished load on the stock's write to the partner block. */
	if (setup == 0xE9 && counting && words && value == 0xFFFF &&
	        off == (buffer[0].off ^ CHIP_BLOCK)) {
		setup = 0;
		counting = false;
		return;
	}
	if (setup) {
		second_cycle(off, p, value);
		return;
	}
	if (busy.op != NONE && p == busy.part && value == 0xB0) {
		if (!busy.suspended && !busy.suspending) {
			intel_suspends++;
			busy.suspending = true;
			busy.suspend_at = intel_now + intel_suspend_us;
		}
		mode[p] = STATUS;
		return;
	}
	if (busy.suspended && p == busy.part && value == 0xD0) {
		intel_resumes++;
		busy.suspended = false;
		busy.end = intel_now + busy.left;
		mode[p] = STATUS;
		sr &= ~0xC4;
		if (outer.op)
			sr |= 0x40;
		return;
	}
	switch (value) {
		case 0xFF:
			if (running() && p == busy.part)
				bad("read array to the busy partition");
			mode[p] = ARRAY;
			return;
		case 0x70:
			mode[p] = STATUS;
			return;
		case 0x50:
			if (running())
				bad("clear status while busy");
			sr = !busy.suspended ? 0x80 : busy.op == ERASE ? 0xC0 : 0x84;
			return;
		case 0x90:
			mode[p] = ID;
			return;
		case 0x98:
			mode[p] = CFI;
			return;
		case 0xB0:
			return;
		case 0x20:
		case 0x41:
		case 0x60:
		case 0xBC:
		case 0xE9:
			if (busy.op != NONE && !(busy.op == ERASE && busy.suspended &&
			        busy.block != off / CHIP_BLOCK && p == busy.part &&
			        (value == 0x41 || value == 0xE9 || value == 0x60))) {
				bad("command %02x at %08x with an operation open", value, addr);
				return;
			}
			setup = value;
			setup_part = p;
			counting = false;
			return;
		default:
			bad("command %04x at %08x", value, addr);
	}
}
