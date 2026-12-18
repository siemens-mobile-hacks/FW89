/* SPDX-License-Identifier: MIT */
/* Board detection, the part without registers (D84): matching the facts against the image's
 * descriptors, and the facts as text. Host-tested (test/host/hal/test_board_match.c). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/board.h>
#include <hal/cfi.h>

#define CHIP_SGOLD    0x1A00u
#define CHIP_SGOLD2  0x1B00u
#define SGOLD2_HWID0 400u
#define SGOLD_TYPE   0x1Fu

/* An SGOLD board is the bootcore's model and the mobile type its stock requires
 * (doc/hw/sgold-hwid.md facts 4-6): the RF, band and step-up straps don't take part. */
static bool sgold_matches(const struct hal_board_facts *f, const struct fw89_board *board) {
	if (!f->model[0] || strcmp(f->model, board->model) != 0)
		return false;
#ifdef FW89_SGOLD_ONLY
	if (board < fw89_boards || board >= fw89_boards + FW89_IMAGE_BOARDS)
		return false;
	uint8_t type = fw89_sgold_types[board - fw89_boards];
	return type == FW89_SGOLD_ANY_TYPE || (f->straps & SGOLD_TYPE) == type;
#else
	/* Only the S66 diagnostic of the shared 132x176 image (hal/src/boot/sgold.c). */
	return (f->straps & SGOLD_TYPE) == 6;
#endif
}

uint16_t hal_board_hwid(const struct hal_board_facts *f) {
#ifdef FW89_SGOLD_ONLY
	if (f->chip == CHIP_SGOLD) {
		for (size_t i = 0; i < FW89_IMAGE_BOARDS; i++)
			if (sgold_matches(f, &fw89_boards[i]))
				return fw89_boards[i].hardware_id;
		return 0;
	}
#elif defined(FW89_DIAG_132)
	if (f->chip == CHIP_SGOLD)
		return f->model[0] && strcmp(f->model, "S66") == 0 && (f->straps & SGOLD_TYPE) == 6 ? 333
		                                                                                   : 0;
#endif
	return f->chip == CHIP_SGOLD2 ? (uint16_t)(SGOLD2_HWID0 + f->straps) : 0;
}

/* The command sets FW89's NOR driver programs and erases (doc/hw/flash-chips.md fact 9). */
static bool drivable(const struct hal_boot_flash_id *found) {
	return found->cmdset == HAL_CFI_CMDSET_INTEL_EXT || found->cmdset == HAL_CFI_CMDSET_INTEL_PERF ||
	       found->cmdset == HAL_CFI_CMDSET_AMD;
}

/* A board names its dies by size: any die FW89 drives fits (D84 amendment 2026-12-16); an exact
 * ID narrows it. The timings follow the dies found (hal_board_flash_timing()). */
static bool die_matches(const struct hal_boot_flash_id *found, const struct fw89_board_die *want) {
	if (!want->size_log2)
		return found->size_log2 == 0;
	if (found->size_log2 != want->size_log2 || !drivable(found))
		return false;
	return want->any_id || (found->vendor == want->vendor && found->device == want->device);
}

static bool is_id(const struct hal_boot_flash_id *d, uint16_t vendor, uint16_t device,
                  uint8_t size_log2) {
	return d->vendor == vendor && d->device == device && d->size_log2 == size_log2;
}

static bool is_880d(const struct hal_boot_flash_id *d) {
	return d->cmdset == HAL_CFI_CMDSET_INTEL_EXT && is_id(d, 0x0089, 0x880D, 25);
}

static bool is_ws256n(const struct hal_boot_flash_id *d) {
	return d->cmdset == HAL_CFI_CMDSET_AMD && is_id(d, 0x0001, 0x227E, 25) && d->device2 == 0x2230;
}

/* Only the die combinations whose timings every SGOLD2 stock was seen to write
 * (doc/hw/flash-chips.md facts 5-8); every other one runs on the slowest asynchronous timing. */
enum hal_flash_timing hal_board_flash_timing(const struct hal_board_facts *f) {
	const struct hal_boot_flash_id *a = &f->die[0], *b = &f->die[1], *c = &f->die[2];

	if (c->size_log2)
		return HAL_FLASH_ASYNC;
	if (!b->size_log2) {
		bool st = a->cmdset == HAL_CFI_CMDSET_INTEL_PERF &&
		          (is_id(a, 0x0020, 0x8819, 26) || is_id(a, 0x0089, 0x887E, 26));
		return st ? HAL_FLASH_SINGLE_BURST : HAL_FLASH_ASYNC;
	}
	if (is_ws256n(a) && is_ws256n(b))
		return HAL_FLASH_SPANSION_PAIR;
	if (!is_880d(a))
		return HAL_FLASH_ASYNC;
	if (is_880d(b))
		return HAL_FLASH_INTEL_PAIR_BURST;
	if (b->cmdset == HAL_CFI_CMDSET_INTEL_EXT &&
	    (is_id(b, 0x0089, 0x881C, 25) || is_id(b, 0x0089, 0x8819, 25)))
		return HAL_FLASH_INTEL_PAIR;
	return HAL_FLASH_ASYNC;
}

static bool dies_match(const struct hal_board_facts *f, const struct fw89_board *board) {
	for (unsigned int s = 0; s < board->die_sets; s++) {
		bool all = true;

		for (unsigned int cs = 0; cs < FW89_BOARD_FLASH_CS && all; cs++)
			all = die_matches(&f->die[cs], &board->dies[s].cs[cs]);
		if (all)
			return true;
	}
	return false;
}

/* Every SGOLD stock carries BC65 in one of a few versions, more than one per phone
 * (tools/boardgen/boardgen.py SGOLD_BOOTCORE_VERSIONS). */
static bool bootcore_version_ok(const struct hal_board_facts *f, const struct fw89_board *board) {
#ifdef FW89_SGOLD_ONLY
	if (f->chip == CHIP_SGOLD) {
		for (size_t i = 0; i < FW89_SGOLD_BOOTCORE_VERSIONS; i++)
			if (f->bootcore_version == fw89_sgold_bootcore_versions[i])
				return true;
		return false;
	}
#endif
	return f->bootcore_version == board->bootcore_version;
}

unsigned int hal_board_check(const struct hal_board_facts *f, const struct fw89_board *board) {
	unsigned int why = 0;

	if (f->chip != board->chip || !f->probed)
		return HAL_BOARD_WRONG_CHIP | HAL_BOARD_WRONG_FLASH | HAL_BOARD_WRONG_HWID |
		       HAL_BOARD_WRONG_BOOTCORE;
	if (!dies_match(f, board))
		why |= HAL_BOARD_WRONG_FLASH;
	if (f->chip == CHIP_SGOLD ? !sgold_matches(f, board) : hal_board_hwid(f) != board->hardware_id)
		why |= HAL_BOARD_WRONG_HWID;
	if (strcmp(f->bootcore, board->bootcore) != 0 || !f->bootcore_version_found ||
	    !bootcore_version_ok(f, board))
		why |= HAL_BOARD_WRONG_BOOTCORE;
	return why;
}

const struct fw89_board *hal_board_match(const struct hal_board_facts *f,
                                         const struct fw89_board *boards, size_t n,
                                         unsigned int *matches) {
	const struct fw89_board *found = NULL;
	unsigned int count = 0;

	for (size_t i = 0; i < n; i++) {
		if (hal_board_check(f, &boards[i]) == 0) {
			found = &boards[i];
			count++;
		}
	}
	if (matches)
		*matches = count;
	return count == 1 ? found : NULL;
}

/* --- Text ------------------------------------------------------------------------------------ */

struct out {
	char *buf;
	size_t size, len;
};

static void put(struct out *o, const char *s) {
	for (; *s; s++, o->len++)
		if (o->len + 1 < o->size)
			o->buf[o->len] = *s;
}

static void put_num(struct out *o, uint32_t v, unsigned int base, unsigned int digits) {
	char tmp[11];
	unsigned int n = 0;

	do {
		tmp[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v != 0 || n < digits);
	char s[12];
	for (unsigned int i = 0; i < n; i++)
		s[i] = tmp[n - 1 - i];
	s[n] = 0;
	put(o, s);
}

static void put_die(struct out *o, const struct hal_boot_flash_id *d) {
	if (!d->size_log2) {
		put(o, "none");
		return;
	}
	put_num(o, d->vendor, 16, 4);
	put(o, ":");
	put_num(o, d->device, 16, 4);
	put(o, " ");
	if (d->size_log2 >= 20 && d->size_log2 < 32) {
		put_num(o, 1u << (d->size_log2 - 20), 10, 1);
		put(o, "M");
	} else {
		put(o, "2^");
		put_num(o, d->size_log2, 10, 1);
	}
}

size_t hal_board_facts_text(const struct hal_board_facts *f, char *buf, size_t size) {
	static const char *const cs_names[FW89_BOARD_FLASH_CS] = {" cs0 ", " cs2 ", " cs3 "};
	struct out o = {buf, size, 0};

	put(&o, "chip ");
	put_num(&o, f->chip, 16, 4);
	put(&o, " rev ");
	put_num(&o, f->chip_rev, 16, 2);
	if (f->probed) {
		put(&o, ", flash");
		for (unsigned int cs = 0; cs < FW89_BOARD_FLASH_CS; cs++) {
			put(&o, cs_names[cs]);
			put_die(&o, &f->die[cs]);
		}
		if (f->model[0]) {
			put(&o, ", model ");
			put(&o, f->model);
		}
		put(&o, ", hwid ");
		uint16_t hwid = hal_board_hwid(f);
		if (hwid)
			put_num(&o, hwid, 10, 1);
		else {
			put(&o, "straps ");
			put_num(&o, f->straps, 16, 2);
			if (f->chip == CHIP_SGOLD) {
				put(&o, " (raw ");
				put_num(&o, f->straps_raw, 16, 2);
				put(&o, ")");
			}
		}
		put(&o, ", bootcore ");
		put(&o, f->bootcore[0] ? f->bootcore : "?");
		put(&o, " ");
		if (f->bootcore_version_found)
			put_num(&o, f->bootcore_version, 16, 4);
		else
			put(&o, "?");
	}
	if (size)
		buf[o.len < size ? o.len : size - 1] = 0;
	return o.len;
}
