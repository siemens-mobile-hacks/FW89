/* SPDX-License-Identifier: MIT */
#include "s66_sdram.h"

/*
 * A fake SDRAM behind CS1: the controller puts AWIDTH + 7 halfword address bits on the column
 * lines (16-bit port), the part decodes only its own column bits, so a controller column wider
 * than the part folds the high column bits away. The emulator's SDRAM never folds (wide = 0).
 */
#define CELLS 0x1000u

struct fake {
	unsigned controller_columns, part_columns;
	uint16_t cell[CELLS];
	uint32_t highest; /* highest byte offset touched */
};

static unsigned cell_of(struct fake *f, uint32_t offset) {
	uint32_t h = offset / 2;
	uint32_t column = h & ((1u << f->controller_columns) - 1);
	uint32_t row = h >> f->controller_columns;
	if (offset > f->highest)
		f->highest = offset;
	return ((row << f->part_columns) | (column & ((1u << f->part_columns) - 1))) % CELLS;
}

static unsigned awidth(uint32_t sdrmcon) {
	return (sdrmcon >> 12) & 3;
}

/* hal_sgold_start(): the 16 MiB type programmed, two writes, one read back. */
static struct s66_sdram probe(struct fake *f) {
	struct s66_sdram first = s66_sdram_type(S66_PROBE_NEAR);
	f->controller_columns = awidth(first.sdrmcon) + 7;
	f->cell[cell_of(f, 0)] = S66_PROBE_NEAR;
	f->cell[cell_of(f, S66_PROBE_FAR_AT)] = S66_PROBE_FAR;
	return s66_sdram_type(f->cell[cell_of(f, 0)]);
}

static int check_types(void) {
	struct s66_sdram wide = s66_sdram_type(S66_PROBE_NEAR), narrow = s66_sdram_type(S66_PROBE_FAR);

	/* What the stock computes in the emulator (doc/hw/sgold-startup.md) and what runs on the
	 * owner's S66 (the diagnostic of 2026-12-17). */
	if (wide.sdrmcon != 0x20D52070u || wide.addrsel != 0xA8000030u)
		return 10;
	if (narrow.sdrmcon != 0x208D1070u || narrow.addrsel != 0xA8000040u)
		return 11;
	/* PAGEM follows AWIDTH; BANKM puts the two bank bits at the top of the window. */
	for (unsigned i = 0; i < 2; i++) {
		struct s66_sdram t = i ? narrow : wide;
		unsigned window_bits = 27 - ((t.addrsel >> 4) & 0xF);
		if (((t.sdrmcon >> 19) & 7) != awidth(t.sdrmcon))
			return 12;
		if (((t.sdrmcon >> 22) & 7) + 19 + 2 != window_bits)
			return 13;
	}
	return 0;
}

static int check_probe(void) {
	/* An 8 MiB part with 256 columns: the hardware's fold of 0x200 onto 0. */
	struct fake part8 = {.part_columns = 8};
	struct s66_sdram t = probe(&part8);
	if (t.sdrmcon != 0x208D1070u || t.addrsel != 0xA8000040u)
		return 20;
	if (awidth(t.sdrmcon) + 7 != part8.part_columns)
		return 21;
	if (part8.highest >= (8u << 20))
		return 22;

	/* A 16 MiB part with 512 columns keeps the 16 MiB type. */
	struct fake part16 = {.part_columns = 9};
	t = probe(&part16);
	if (t.sdrmcon != 0x20D52070u || t.addrsel != 0xA8000030u)
		return 23;

	/* The emulator: no fold, whatever the part. */
	struct fake emulator = {.part_columns = 16};
	t = probe(&emulator);
	return t.sdrmcon == 0x20D52070u ? 0 : 24;
}

int main(void) {
	const uint32_t valid[] = {0x0087CFFF, 0x008FDFFF, 0x0097EFFF, 0x009FFFFF};
	const uint32_t valid16[] = {0x00C7CFFF, 0x00CFDFFF, 0x00D7EFFF, 0x00DFFFFF};
	for (unsigned i = 0; i < 4; ++i) {
		if (!s66_loader_timing(valid[i], S66_RAM_WINDOW_8M))
			return 1;
		/* A window that isn't the measured size's. */
		if (!s66_loader_timing(valid16[i], S66_RAM_WINDOW_16M) ||
		        s66_loader_timing(valid16[i], S66_RAM_WINDOW_8M) ||
		        s66_loader_timing(valid[i], S66_RAM_WINDOW_16M))
			return 5;
		for (unsigned bit = 0; bit < 32; ++bit)
			if (s66_loader_timing(valid[i] ^ (UINT32_C(1) << bit), S66_RAM_WINDOW_8M))
				return 2;
		for (unsigned page = 0; page < 8; ++page) {
			uint32_t word = (valid[i] & ~(7u << 19)) | (page << 19);
			if (s66_loader_timing(word, S66_RAM_WINDOW_8M) != (i == page))
				return 3;
		}
	}
	if (s66_loader_timing(0x20D52070, S66_RAM_WINDOW_16M))
		return 4;
	int r = check_types();
	return r ? r : check_probe();
}
