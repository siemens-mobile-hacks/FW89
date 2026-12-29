// SPDX-License-Identifier: MIT
/* The S29WS256N model of amd_chip.h. CFI values: the datasheet's tables (Rev. *B, 12.x). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "amd_chip.h"

#define WRITE_PROTECTED (1u << 31)
#define UNLOCK1         0xAAAu /* byte offset of word 0x555 within any 4 KiB */
#define UNLOCK2         0x554u
#define BUSY_READS      6
#define ERASE_READS     40

uint32_t amd_ebu_addrsel[8], amd_ebu_buscon[8];
struct amd_cycle amd_log[AMD_LOG_MAX];
unsigned amd_nlog, amd_bad;
char amd_bad_what[160];
unsigned amd_word_programs, amd_buffer_programs, amd_erases;
enum amd_inject amd_inject_next;
unsigned amd_fault_in;
bool amd_fault_after, amd_any_cycle;
uint32_t (*amd_clock_us)(void);
unsigned amd_early;

enum mode {
	READ,
	CFI,
	AUTOSELECT
};
enum seq {
	IDLE,
	U1,
	U2,
	PGM,
	BUF_COUNT,
	BUF_LOAD,
	BUF_CONFIRM,
	E1,
	E2,
	E3,
	AB1,
	AB2,
	DYB_PROGRAM,
	DYB_DATA,
	DYB_EXIT,
	DYB_END
};
enum op {
	NONE,
	PROGRAM,
	ERASE,
	ABORTED
};

struct die {
	uint8_t *mem;
	enum mode mode;
	uint32_t mode_bank; /* autoselect: the bank it reads in */
	enum seq seq;
	bool dyb[AMD_SECTORS];
	bool ppb[AMD_SECTORS];
	uint32_t dyb_target;
	/* the busy operation */
	enum op op;
	uint32_t op_bank, op_addr, op_sector;
	int reads_left; /* < 0: never ends */
	uint32_t since;
	bool word;
	bool dq5, toggle;
	bool suspended, finish_on_suspend, late_suspend;
	uint32_t suspend_at;
	bool erase_paused;
	uint32_t erase_addr;
	int erase_reads;
	uint16_t last; /* the last word programmed, for DQ7# */
	/* the write buffer being loaded */
	uint32_t buf_sector, buf_page, buf_left, buf_n;
	uint32_t buf_addr[32];
	uint16_t buf_data[32];
};

static struct die g_dies[AMD_DIES];

static const uint16_t CFI_TABLE[][2] = {
        {0x10, 'Q'},    {0x11, 'R'},    {0x12, 'Y'},    {0x13, 0x02},   {0x15, 0x40},
        {0x1B, 0x17},   {0x1C, 0x19},   {0x1F, 0x06},   {0x20, 0x09},   {0x21, 0x0A},
        {0x23, 0x04},   {0x24, 0x04},   {0x25, 0x03},   {0x27, 0x19},   {0x28, 0x01},
        {0x2A, 0x06},   {0x2C, 0x03},   {0x2D, 0x03},   {0x2F, 0x80},   {0x31, 0xFD},
        {0x34, 0x02},   {0x35, 0x03},   {0x37, 0x80},   {0x40, 'P'},    {0x41, 'R'},
        {0x42, 'I'},    {0x43, '1'},    {0x44, '4'},    {0x45, 0x0100}, {0x46, 0x02},
        {0x47, 0x01},   {0x49, 0x08},   {0x4A, 0xF3},   {0x4B, 0x01},   {0x4D, 0x85},
        {0x4E, 0x95},   {0x4F, 0x01},   {0x50, 0x01},   {0x51, 0x01},   {0x52, 0x07},
        {0x53, 0x14},   {0x54, 0x14},   {0x55, 0x05},   {0x56, 0x05},   {0x57, 0x10},
        {0x58, 0x13},   {0x67, 0x13},
};

static void bad(const char *fmt, ...) {
	if (amd_bad++ == 0) {
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(amd_bad_what, sizeof(amd_bad_what), fmt, ap);
		va_end(ap);
	}
}

static struct die *die_of(uint32_t addr, uint32_t *off) {
	if (addr < AMD_BASE || addr - AMD_BASE >= AMD_DIES * AMD_DIE_SIZE) {
		fprintf(stderr, "amd: access outside the flash at %08x\n", addr);
		abort();
	}
	*off = (addr - AMD_BASE) % AMD_DIE_SIZE;
	return &g_dies[(addr - AMD_BASE) / AMD_DIE_SIZE];
}

/* Sector index within a die: 4 x 32 KiB, 254 x 128 KiB, 4 x 32 KiB. */
static unsigned sector_index(uint32_t off) {
	if (off < 0x20000)
		return off / 0x8000;
	if (off >= AMD_DIE_SIZE - 0x20000)
		return 258 + (off - (AMD_DIE_SIZE - 0x20000)) / 0x8000;
	return 4 + (off - 0x20000) / 0x20000;
}

static uint32_t sector_off(uint32_t off) {
	if (off < 0x20000 || off >= AMD_DIE_SIZE - 0x20000)
		return off & ~0x7FFFu;
	return off & ~0x1FFFFu;
}

uint32_t amd_sector_start(uint32_t addr) {
	uint32_t off;
	die_of(addr, &off);
	return addr - off + sector_off(off);
}

uint32_t amd_sector_size(uint32_t addr) {
	uint32_t off;
	die_of(addr, &off);
	return off < 0x20000 || off >= AMD_DIE_SIZE - 0x20000 ? 0x8000 : 0x20000;
}

uint8_t *amd_mem(uint32_t addr) {
	uint32_t off;
	return die_of(addr, &off)->mem + off;
}

void amd_init(bool dyb_all) {
	for (unsigned i = 0; i < AMD_DIES; i++) {
		struct die *d = &g_dies[i];
		uint8_t *mem = d->mem ? d->mem : malloc(AMD_DIE_SIZE);
		*d = (struct die){.mem = mem};
		memset(mem, 0xFF, AMD_DIE_SIZE);
		for (unsigned s = 0; s < AMD_SECTORS; s++)
			d->dyb[s] = dyb_all;
	}
	memset(amd_ebu_addrsel, 0, sizeof(amd_ebu_addrsel));
	for (unsigned i = 0; i < 8; i++)
		amd_ebu_buscon[i] = WRITE_PROTECTED;
	amd_ebu_addrsel[0] = AMD_BASE | 1;
	amd_ebu_addrsel[2] = (AMD_BASE + AMD_DIE_SIZE) | 1;
	amd_inject_next = AMD_OK;
	amd_bad = 0;
	amd_bad_what[0] = 0;
	amd_word_programs = amd_buffer_programs = amd_erases = 0;
	amd_log_clear();
}

void amd_log_clear(void) {
	amd_nlog = 0;
}

void amd_set_dyb(uint32_t addr, bool protected) {
	uint32_t off;
	struct die *d = die_of(addr, &off);
	d->dyb[sector_index(off)] = protected;
}

void amd_set_ppb(uint32_t addr) {
	uint32_t off;
	struct die *d = die_of(addr, &off);
	d->ppb[sector_index(off)] = true;
}

bool amd_busy(uint32_t addr) {
	uint32_t off;
	return die_of(addr, &off)->op != NONE;
}

static uint16_t word_at(struct die *d, uint32_t off) {
	return (uint16_t)(d->mem[off] | d->mem[off + 1] << 8);
}

static void finish(struct die *d) {
	if (d->op == PROGRAM && !d->dyb[d->op_sector]) {
		for (uint32_t i = 0; i < d->buf_n; i++) {
			d->mem[d->buf_addr[i]] &= (uint8_t)d->buf_data[i];
			d->mem[d->buf_addr[i] + 1] &= (uint8_t)(d->buf_data[i] >> 8);
		}
	} else if (d->op == ERASE && !d->dyb[d->op_sector]) {
		uint32_t start = sector_off(d->op_addr);
		memset(d->mem + start, 0xFF, sector_index(start) < 4 || sector_index(start) >= 258
		        ? 0x8000 : 0x20000);
	}
	d->op = NONE;
}

void amd_complete(uint32_t addr) {
	uint32_t off;
	struct die *d = die_of(addr, &off);

	if (d->op != NONE)
		finish(d);
}

static void start(struct die *d, enum op op, uint32_t off) {
	d->op = op;
	d->op_addr = off;
	d->op_bank = off / AMD_BANK_SIZE;
	d->op_sector = sector_index(off);
	d->dq5 = false;
	d->word = false;
	d->since = amd_clock_us ? amd_clock_us() : 0;
	d->reads_left = op == ERASE ? ERASE_READS : BUSY_READS;
	enum amd_inject inject = amd_inject_next;
	d->finish_on_suspend = inject == AMD_FINISH_ON_SUSPEND;
	d->late_suspend = inject == AMD_LATE_SUSPEND;
	amd_inject_next = AMD_OK;
	if (inject == AMD_DQ5)
		d->dq5 = true, d->reads_left = -1;
	else if (inject == AMD_STUCK)
		d->reads_left = -1;
	else if (inject == AMD_ABORT && op == PROGRAM)
		d->op = ABORTED, d->reads_left = -1;
	/* A protected sector: the chip returns to read array after a few microseconds. */
	if (d->dyb[d->op_sector] && d->op != ABORTED)
		d->reads_left = 1;
}

uint16_t amd_chip_read(uint32_t addr) {
	uint32_t off;
	struct die *d = die_of(addr, &off);
	uint32_t bank = off / AMD_BANK_SIZE;

	if (d->suspended && bank == d->op_bank) {
		uint32_t elapsed = amd_clock_us ? amd_clock_us() - d->suspend_at : UINT32_MAX;
		if (elapsed < 20)
			bad("read before the program suspend latency");
		if (d->late_suspend && elapsed < 400) {
			d->toggle = !d->toggle;
			return d->toggle ? 0x40 : 0;
		}
		return word_at(d, off);
	}
	if (d->op != NONE && bank == d->op_bank) {
		if (amd_clock_us && !d->word && amd_clock_us() - d->since < AMD_STATUS_US) {
			amd_early++;
			return word_at(d, off);
		}
		d->toggle = !d->toggle;
		uint16_t status = d->toggle ? 0x40 : 0;
		if (d->op == PROGRAM)
			status |= ~d->last & 0x80;
		if (d->op == ABORTED)
			status |= (~d->last & 0x80) | 0x02;
		if (d->dq5)
			status |= 0x20;
		if (d->reads_left > 0 && --d->reads_left == 0)
			finish(d);
		return status;
	}
	if (d->erase_paused && sector_off(off) == d->erase_addr) {
		if (amd_clock_us && amd_clock_us() - d->suspend_at < 20)
			bad("read before erase suspend latency");
		d->toggle = !d->toggle;
		return d->toggle ? 4 : 0;
	}
	if (d->mode == CFI) {
		uint32_t index = (off / 2) & 0xFF;
		if (index == 0x13 && amd_inject_next == AMD_UNKNOWN_CMDSET) {
			amd_inject_next = AMD_OK;
			return 0xFE;
		}
		for (size_t i = 0; i < sizeof(CFI_TABLE) / sizeof(CFI_TABLE[0]); i++) {
			if (CFI_TABLE[i][0] == index)
				return CFI_TABLE[i][1];
		}
		return (index >= 0x58 && index < 0x67) ? 0x10 : 0;
	}
	if (d->mode == AUTOSELECT && bank == d->mode_bank) {
		switch ((off / 2) & 0xFF) {
			case 0x00:
				return 0x0001;
			case 0x01:
				return 0x227E;
			case 0x02:
				return d->dyb[sector_index(off)] || d->ppb[sector_index(off)];
			case 0x03:
				return 0xFF0A; /* indicator: DYB unprotected at power-up (DQ1) */
			case 0x0E:
				return 0x2230;
			case 0x0F:
				return 0x2200;
			default:
				return 0;
		}
	}
	return word_at(d, off);
}

static void reset(struct die *d) {
	d->mode = READ;
	d->seq = IDLE;
}

static void write_cycle(uint32_t addr, uint16_t value);

void amd_chip_write(uint32_t addr, uint16_t value) {
	bool fault = amd_fault_in && --amd_fault_in == 0;

	if (!fault || amd_fault_after)
		write_cycle(addr, value);
	if (fault)
		longjmp(amd_panic_jmp, 2);
}

static void write_cycle(uint32_t addr, uint16_t value) {
	uint32_t off;
	struct die *d = die_of(addr, &off);
	unsigned second = (amd_ebu_addrsel[6] & 1) ? 6 : 2;
	unsigned window = addr >= AMD_BASE + AMD_DIE_SIZE ? second : 4;
	uint32_t low = off & 0xFFF;

	if (amd_nlog < AMD_LOG_MAX)
		amd_log[amd_nlog] = (struct amd_cycle){addr, value};
	amd_nlog++;
	if (amd_ebu_buscon[window] & WRITE_PROTECTED) {
		bad("%04x at %08x through write-protected CS%u", value, addr, window);
		return;
	}
	if (d->op == ERASE && value == 0xB0 && off == d->op_addr) {
		if (d->finish_on_suspend) {
			finish(d);
			return;
		}
		d->erase_paused = true;
		d->erase_addr = off;
		d->erase_reads = d->reads_left;
		d->suspend_at = amd_clock_us ? amd_clock_us() : 0;
		d->op = NONE;
		return;
	}
	if (d->erase_paused && d->seq == IDLE && value == 0x30 && off == d->erase_addr) {
		if (d->op != NONE)
			bad("resumed erase over a running program");
		d->erase_paused = false;
		start(d, ERASE, off);
		d->reads_left = d->erase_reads;
		return;
	}
	if (d->suspended) {
		if (off != d->op_addr || value != 0x30)
			bad("%04x at %08x during suspend", value, addr);
		if (d->late_suspend && amd_clock_us && amd_clock_us() - d->suspend_at < 400)
			bad("resumed before the chip acknowledged suspend");
		d->suspended = false;
		return;
	}
	if (d->op == PROGRAM && value == 0xB0 && off == d->op_addr) {
		if (d->finish_on_suspend)
			finish(d);
		d->suspended = true;
		d->suspend_at = amd_clock_us ? amd_clock_us() : 0;
		return;
	}
	if (d->op == ABORTED) {
		/* Only the write-to-buffer-abort reset: AA, 55, F0. */
		if (d->seq == IDLE && value == 0xAA && low == UNLOCK1)
			d->seq = AB1;
		else if (d->seq == AB1 && value == 0x55 && low == UNLOCK2)
			d->seq = AB2;
		else if (d->seq == AB2 && value == 0xF0)
			d->op = NONE, reset(d);
		else
			amd_any_cycle ? (void)(d->seq = IDLE)
			              : bad("%04x at %08x in write-buffer abort", value, addr);
		return;
	}
	if (d->op != NONE) {
		if (value == 0xF0 && (d->dq5 || d->reads_left < 0))
			d->op = NONE, reset(d);
		else if (!amd_any_cycle)
			bad("%04x at %08x while busy", value, addr);
		return;
	}
	if (amd_any_cycle && ((d->seq == BUF_COUNT && value >= 32) ||
	                             (d->seq == BUF_LOAD && d->buf_n && off / AMD_PAGE != d->buf_page) ||
	                             (d->seq == BUF_CONFIRM && value != 0x29))) {
		d->seq = IDLE;
		d->op = ABORTED;
		d->op_bank = off / AMD_BANK_SIZE;
		d->reads_left = -1;
		return;
	}
	if (amd_any_cycle && d->seq >= DYB_PROGRAM && d->seq != DYB_DATA) {
		if (value == 0x90)
			d->seq = DYB_END;
		else if (d->seq == DYB_END && value == 0)
			reset(d);
		else if (value == 0xA0)
			d->seq = DYB_DATA;
		return;
	}
	switch (d->seq) {
		case DYB_PROGRAM:
		case DYB_DATA:
		case DYB_EXIT:
		case DYB_END: {
			static const uint16_t expect[] = {0xA0, 1, 0x90, 0};
			bool data = d->seq == DYB_DATA;
			if (off != d->dyb_target ||
			        (data ? value > 1 : value != expect[d->seq - DYB_PROGRAM]))
				bad("DYB cycle %04x at %08x", value, addr);
			else if (data)
				d->dyb[sector_index(off)] = !value;
			if (d->seq == DYB_END)
				reset(d);
			else
				d->seq++;
			return;
		}
		case PGM:
			d->seq = IDLE;
			d->buf_n = 1;
			d->buf_addr[0] = off;
			d->buf_data[0] = d->last = value;
			amd_word_programs++;
			start(d, PROGRAM, off);
			d->word = true;
			return;
		case BUF_COUNT:
			if (sector_off(off) != d->buf_sector || value >= 32) {
				bad("write-buffer count %04x at %08x", value, addr);
				d->seq = IDLE;
				return;
			}
			d->buf_left = value + 1u;
			d->buf_n = 0;
			d->seq = BUF_LOAD;
			return;
		case BUF_LOAD:
			if (d->buf_n == 0)
				d->buf_page = off / AMD_PAGE;
			if (off / AMD_PAGE != d->buf_page) {
				bad("write-buffer word at %08x outside its page", addr);
				d->seq = IDLE;
				return;
			}
			d->buf_addr[d->buf_n] = off;
			d->buf_data[d->buf_n++] = d->last = value;
			if (--d->buf_left == 0)
				d->seq = BUF_CONFIRM;
			return;
		case BUF_CONFIRM:
			d->seq = IDLE;
			if (value != 0x29 || sector_off(off) != d->buf_sector) {
				bad("write-buffer confirm %04x at %08x", value, addr);
				return;
			}
			amd_buffer_programs++;
			start(d, PROGRAM, d->buf_addr[0]);
			return;
		default:
			break;
	}
	if (value == 0xF0 || value == 0xFF) {
		reset(d);
		return;
	}
	if (value == 0x98 && (low == UNLOCK1 || low == 0xAA) && d->seq == IDLE) {
		if (amd_inject_next == AMD_NO_QUERY)
			amd_inject_next = AMD_OK;
		else
			d->mode = CFI;
		return;
	}
	switch (d->seq) {
		case IDLE:
			if (value == 0xAA && low == UNLOCK1) {
				d->seq = U1;
				return;
			}
			break;
		case U1:
			if (value == 0x55 && low == UNLOCK2) {
				d->seq = U2;
				return;
			}
			break;
		case U2:
			d->seq = IDLE;
			if (value == 0xE0 && off == sector_off(off) + UNLOCK1) {
				d->dyb_target = sector_off(off);
				d->seq = DYB_PROGRAM;
				return;
			}
			if (value == 0x90 && low == UNLOCK1) {
				d->mode = AUTOSELECT;
				d->mode_bank = off / AMD_BANK_SIZE;
				return;
			}
			if (value == 0xA0 && low == UNLOCK1) {
				d->seq = PGM;
				return;
			}
			if (value == 0x25) {
				d->buf_sector = sector_off(off);
				d->seq = BUF_COUNT;
				return;
			}
			if (value == 0x80 && low == UNLOCK1) {
				d->seq = E1;
				return;
			}
			break;
		case E1:
			if (value == 0xAA && low == UNLOCK1) {
				d->seq = E2;
				return;
			}
			break;
		case E2:
			if (value == 0x55 && low == UNLOCK2) {
				d->seq = E3;
				return;
			}
			break;
		case E3:
			d->seq = IDLE;
			if (value == 0x30) {
				amd_erases++;
				start(d, ERASE, sector_off(off));
				return;
			}
			break;
		default:
			break;
	}
	if (!amd_any_cycle)
		bad("%04x at %08x (sequence state %d)", value, addr, d->seq);
	d->seq = IDLE;
}
