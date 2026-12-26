/* SPDX-License-Identifier: MIT */
/*
 * The updater (doc/updates.md): writes a firmware update after FW89 has ended. It is the only
 * program on the phone while it runs: one thread, no code or data in the flash, its own page
 * table and vectors, and two interrupts, the card's and the display's DMA.
 *
 * In order: the flash's chips and the places, the update file into SDRAM if it fits, every CRC and
 * the image's header, with the contents kept in SDRAM if they fit too; only then the first erase. Blocks that hold their data already are left
 * alone. Any error before the first write restarts the phone as it was.
 *
 * Console lines: "updater: ...".
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/board.h>
#include <hal/cfi.h>
#include <hal/dif.h>
#include <hal/light.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/usart.h>
#include <hal/wdt.h>
#include <platform/blit.h>
#include <platform/display.h>
#include <platform/sd.h>
#include <platform/updater.h>
#include <upd89/upd89.h>

#include "../../platform/display/adopt.h"
#include "../bare/bare.h"
#include "boot-internal.h"
#include "mem.h"
#include "miniz.h"
#include "plan.h"

#define MAX_CHIPS     3
#define BLOCK_MAX     0x40000u
#define WINDOW        0x8000u
#define TRIES         3
#define CARD_WAIT_S   1800u
#define NOTICE_MS     6000u
#define FAILED_MS     120000u
#define DONE_MS       4000u
#define BAR_PIXELS    (320u * 16u)
#define NUMBER_PIXELS (80u * 32u)
/* The bar: checking is its first part, writing the rest. */
#define CHECK_PERCENT 15u

/* The erase block being made and the inflater's buffers. */
static uint8_t block[BLOCK_MAX] __attribute__((aligned(32)));
static uint8_t window[WINDOW] __attribute__((aligned(32)));
static uint16_t bar[BAR_PIXELS] __attribute__((aligned(32)));
static uint16_t number[NUMBER_PIXELS] __attribute__((aligned(32)));

static const struct updater_request *req;
static struct hal_cfi_chip chips[MAX_CHIPS];
static unsigned nchips;
static bool cached, screen, writing;
static uint32_t window_at = UINT32_MAX;
/* All files' contents one after the other, checked, or NULL: they are inflated once more. */
static uint8_t *contents;

uint32_t updater_reset_busap, updater_reset_record;

#define say(...) hal_log(HAL_LOG_INFO, "updater: " __VA_ARGS__)

/* sd.c copies paged memory through the heap; there is neither here. */
void *malloc(size_t n) {
	(void)n;
	return NULL;
}

void free(void *p) {
	(void)p;
}

/* display.c then copies with the CPU. */
int blit_copy16(uint16_t *dst, int dst_stride, const uint16_t *src, int src_stride, int w, int h) {
	(void)dst;
	(void)dst_stride;
	(void)src;
	(void)src_stride;
	(void)w;
	(void)h;
	return -1;
}

/* platform/gfxstats.h, for display.c. */
uint32_t gfx_now(void) {
	return hal_stm_us();
}

void gfx_stat_add(int stage, uint32_t us, uint32_t pixels) {
	(void)stage;
	(void)us;
	(void)pixels;
}

/* --- The screen ----------------------------------------------------------------------------- */

static uint32_t tenths[UPDATER_NUMBERS];

static void show_number(enum updater_number_id id) {
	const struct updater_digits *d = &req->digits;
	const struct updater_number *n = &req->number[id];
	const uint16_t *glyphs = (const uint16_t *)((const uint8_t *)req + d->px);
	uint32_t x = n->w, left = tenths[id];

	if (!screen || !d->w || !n->w || (uint32_t)n->w * d->h > NUMBER_PIXELS)
		return;
	for (uint32_t i = 0; i < (uint32_t)n->w * d->h; i++)
		number[i] = req->number_bg;
	for (unsigned place = 0; place < 3 || left; place++) {
		unsigned glyph = place == 1 ? UPDATER_GLYPHS - 1 : left % 10;
		uint32_t w = d->advance[glyph];
		if (place != 1)
			left /= 10;
		if (w > x || w > d->w)
			break;
		x -= w;
		for (uint32_t y = 0; y < d->h; y++)
			memcpy(number + y * n->w + x, glyphs + (glyph * d->h + y) * d->w, w * 2);
	}
	display_flush(n->x, n->y, n->x + n->w - 1, n->y + d->h - 1, number);
}

static void count(uint32_t checked, uint32_t written) {
	static struct tally tally;

	tally_count(&tally, checked, written);
	const uint32_t now[UPDATER_NUMBERS] = {[UPDATER_NUMBER_CHECKED] = tally.checked,
	        [UPDATER_NUMBER_WRITTEN] = tally.written, [UPDATER_NUMBER_SAME] = tally.same};
	for (unsigned i = 0; i < UPDATER_NUMBERS; i++)
		if (now[i] != tenths[i]) {
			tenths[i] = now[i];
			show_number(i);
		}
}

static void show(enum updater_picture_id id) {
	const struct updater_picture *p = &req->picture[id];

	if (screen && p->w)
		display_flush(p->x, p->y, p->x + p->w - 1, p->y + p->h - 1,
		        (const uint16_t *)((const uint8_t *)req + p->px));
	if (id == UPDATER_PICTURE_SCREEN)
		show_number(UPDATER_NUMBER_CHECKED);
	if (id == UPDATER_PICTURE_WRITING || id == UPDATER_PICTURE_DONE) {
		show_number(UPDATER_NUMBER_WRITTEN);
		show_number(UPDATER_NUMBER_SAME);
	}
}

static void progress(uint32_t percent) {
	static uint32_t shown = UINT32_MAX;
	uint32_t w = req->bar_w, h = req->bar_h, on = w * percent / 100;

	if (!screen || !w || !h || w * h > BAR_PIXELS || on == shown)
		return;
	shown = on;
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++)
			bar[y * w + x] = x < on ? req->bar_on : req->bar_off;
	display_flush(req->bar_x, req->bar_y, req->bar_x + (int)w - 1, req->bar_y + (int)h - 1, bar);
}

/* --- The end -------------------------------------------------------------------------------- */

static _Noreturn void restart(void) {
	int ret = 0;

	/* As power_restart(): the boost must be off before the reset frees the pins on it. */
	for (unsigned i = 0; i < TRIES; i++)
		if ((ret = hal_light_boost_off()) == 0)
			break;
	if (ret < 0) {
		say("boost not confirmed off, switching off");
		hal_usart0_flush();
		hal_pmic_wdt_force_off(true);
	}
	say("restart");
	hal_usart0_flush();
	hal_scu_reset();
	for (;;)
		;
}

static _Noreturn void stop(const char *why, uint32_t at) {
	hal_log(HAL_LOG_ERR, "updater: FAIL %s at %08x, %s", why, (unsigned)at,
	        writing ? "the firmware is incomplete" : "nothing written");
	show(writing ? UPDATER_PICTURE_FAILED : UPDATER_PICTURE_REFUSED);
	hal_msleep(writing ? FAILED_MS : NOTICE_MS);
	restart();
}

/* --- The update file ------------------------------------------------------------------------ */

static bool card_ready(void) {
	struct sd_info info;

	if (sd_probe() < 0)
		return false;
	sd_get_info(&info);
	return info.cid.psn == req->card_serial;
}

/* LEN bytes at sector AT. A card taken out is waited for once the flash is being written. */
static void card_read(uint32_t at, void *buf, uint32_t len) {
	uint32_t sectors = (len + SD_BLOCK - 1) / SD_BLOCK;

	for (uint32_t waited = 0; sd_read(at, buf, sectors) < 0; waited++) {
		if (waited == 0)
			say("card: sector %u not read", (unsigned)at);
		if (waited >= (writing ? CARD_WAIT_S : TRIES))
			stop("card", at);
		if (waited == TRIES)
			show(UPDATER_PICTURE_CARD);
		while (!card_ready() && waited < (writing ? CARD_WAIT_S : TRIES)) {
			hal_msleep(1000);
			if (++waited == TRIES)
				show(UPDATER_PICTURE_CARD);
		}
		if (waited >= TRIES)
			show(UPDATER_PICTURE_WRITING);
	}
}

/* OFF starts a sector, and so does OFF + LEN unless it is the file's end; BUF has room up to the
 * end of the last sector. */
static void media_read(uint32_t off, uint8_t *buf, uint32_t len) {
	const struct updater_run *run = (const void *)((const uint8_t *)req + req->runs);
	uint32_t start = 0;

	for (uint32_t i = 0; i < req->where.nruns && len; start += run[i++].len) {
		if (off - start >= run[i].len)
			continue;
		uint32_t in = off - start, n = run[i].len - in < len ? run[i].len - in : len;
		if (req->where.source == UPDATER_SOURCE_CARD)
			card_read(run[i].at + in / SD_BLOCK, buf, n);
		else
			memcpy(buf, (const void *)(uintptr_t)(run[i].at + in), n);
		off += n;
		buf += n;
		len -= n;
	}
	if (len)
		memcpy(buf, req->where.tail + (off - start), len);
}

/* Up to WANT bytes at OFF, in place: how many, in *P. */
static uint32_t file_at(uint32_t off, uint32_t want, const uint8_t **p) {
	uint32_t left = req->file_size - off;

	if (want > left)
		want = left;
	if (cached) {
		*p = (const uint8_t *)(uintptr_t)(CACHE_START + off);
		return want < WINDOW ? want : WINDOW;
	}
	uint32_t base = off & ~(WINDOW - 1u), in = off - base;
	if (window_at != base) {
		left = req->file_size - base;
		window_at = UINT32_MAX;
		media_read(base, window, left < WINDOW ? left : WINDOW);
		window_at = base;
	}
	*p = window + in;
	return want < WINDOW - in ? want : WINDOW - in;
}

static void load(void) {
	uint32_t total = 0;
	const struct updater_run *run = (const void *)((const uint8_t *)req + req->runs);

	for (uint32_t i = 0; i < req->where.nruns; i++)
		total += run[i].len;
	if (total + req->where.tail_len < req->file_size || req->where.tail_len > UPDATER_TAIL)
		stop("runs", total);
	if (req->where.source == UPDATER_SOURCE_CARD) {
		int ret = sd_init();
		if (ret < 0)
			stop("card start", (uint32_t)-ret);
		for (unsigned i = 0; !card_ready(); i++)
			if (i == TRIES)
				stop("card missing", 0);
	}
	if (req->file_size > CACHE_BYTES)
		return;
	for (uint32_t off = 0; off < req->file_size; off += WINDOW) {
		uint32_t left = req->file_size - off;
		media_read(off, (uint8_t *)(uintptr_t)(CACHE_START + off), left < WINDOW ? left : WINDOW);
		progress((uint32_t)((uint64_t)off * (CHECK_PERCENT / 2) / req->file_size));
		hal_pmic_wdt_poll();
	}
	cached = true;
}

/* --- One file's bytes, inflated ------------------------------------------------------------- */

static struct {
	const struct updater_file *f;
	uint32_t in;            /* of f->packed */
	uint32_t left, crc;
	uint32_t at, have;      /* made, not taken yet: dict[at, at + have) */
	bool done;
	tinfl_decompressor inflator;
	uint8_t dict[TINFL_LZ_DICT_SIZE];
} st;

static void stream_open(const struct updater_file *f) {
	st.f = f;
	st.in = 0;
	st.left = f->size;
	st.crc = 0;
	st.at = st.have = 0;
	st.done = false;
	tinfl_init(&st.inflator);
}

static bool inflate_more(void) {
	const uint8_t *p = NULL;
	uint32_t n = st.in < st.f->packed ? file_at(st.f->data + st.in, st.f->packed - st.in, &p) : 0;
	size_t in = n, out;

	st.at = (st.at + st.have) & (TINFL_LZ_DICT_SIZE - 1);
	out = TINFL_LZ_DICT_SIZE - st.at;
	tinfl_status s = tinfl_decompress(&st.inflator, p, &in, st.dict, st.dict + st.at, &out,
	        st.in + n < st.f->packed ? TINFL_FLAG_HAS_MORE_INPUT : 0);
	st.in += (uint32_t)in;
	st.have = (uint32_t)out;
	st.done = s == TINFL_STATUS_DONE;
	return s >= TINFL_STATUS_DONE && (in || out || st.done);
}

/* The next LEN bytes to DST (NULL: only counted into the CRC). */
static bool stream_read(uint8_t *dst, uint32_t len) {
	if (len > st.left)
		return false;
	st.left -= len;
	while (len) {
		const uint8_t *p;
		uint32_t n;
		if (st.f->deflated) {
			while (!st.have)
				if (st.done || !inflate_more())
					return false;
			p = st.dict + st.at;
			n = st.have < len ? st.have : len;
			st.at += n;
			st.have -= n;
		} else {
			n = file_at(st.f->data + st.in, len, &p);
			st.in += n;
		}
		st.crc = upd89_crc32(st.crc, p, n);
		if (dst) {
			memcpy(dst, p, n);
			dst += n;
		}
		len -= n;
		hal_pmic_wdt_poll();
	}
	return true;
}

/* --- The checks ----------------------------------------------------------------------------- */

static bool region_kept(uint32_t addr, uint32_t size) {
	const struct fw89_board *b = fw89_board();

	for (unsigned i = 0; i < b->region_count; i++) {
		const struct fw89_board_region *r = &b->regions[i];
		if (strcmp(r->name, "fw") && strncmp(r->name, "apps", 4) &&
		        addr < r->start + r->size && r->start < addr + size)
			return true;
	}
	return b->exit_size && addr < b->exit_start + b->exit_size && b->exit_start < addr + size;
}

static const struct hal_cfi_chip *chip_at(uint32_t addr) {
	for (unsigned i = 0; i < nchips; i++)
		if (addr >= chips[i].base && addr - chips[i].base < chips[i].size)
			return &chips[i];
	return NULL;
}

static void check_places(void) {
	const uint32_t end = fw89_board()->apps_min;

	for (uint32_t at = FW89_FLASH_BASE; at < end;) {
		if (nchips == MAX_CHIPS)
			stop("chips", at);
		int err = hal_cfi_probe(at, &chips[nchips]);
		if (err)
			stop(hal_cfi_strerror(err), at);
		say("chip %08x %u KiB, %04x:%04x", (unsigned)chips[nchips].base,
		        (unsigned)(chips[nchips].size >> 10), chips[nchips].vendor, chips[nchips].device);
		at = chips[nchips].base + chips[nchips].size;
		nchips++;
	}
	for (uint32_t i = 0; i < req->nfiles; i++) {
		const struct updater_file *f = &req->file[i];
		if (!f->size || f->addr < FW89_FLASH_FW_START || f->addr >= end || f->size > end - f->addr ||
		        region_kept(f->addr, f->size) ||
		        (i && f[-1].addr + f[-1].size > f->addr))
			stop("place", f->addr);
		for (uint32_t a = f->addr, start, size; a < f->addr + f->size; a = start + size) {
			const struct hal_cfi_chip *c = chip_at(a);
			if (!c || hal_cfi_block(c, a, &start, &size) || size > BLOCK_MAX ||
			        region_kept(start, size) || start + size > end)
				stop("block", a);
		}
	}
}

static void check_files(uint32_t total) {
	const uint32_t room = (req->file_size + HAL_DCACHE_LINE - 1) & ~(HAL_DCACHE_LINE - 1u);
	uint8_t *keep = NULL;
	uint32_t done = 0;

	if (cached && total <= CACHE_BYTES - room)
		keep = (uint8_t *)(uintptr_t)(CACHE_START + room);

	for (uint32_t i = 0; i < req->nfiles; i++) {
		const struct updater_file *f = &req->file[i];
		if (f->data > req->file_size || f->packed > req->file_size - f->data)
			stop("file", i);
		stream_open(f);
		for (uint32_t at = 0, n; at < f->size; at += n) {
			n = f->size - at < WINDOW ? f->size - at : WINDOW;
			uint8_t *to = keep ? keep + done : block;
			if (!stream_read(to, n))
				stop("contents", f->addr + at);
			if (at == 0 && f->addr == FW89_FLASH_FW_START &&
			        (n < UPD89_HEADER_BYTES || memcmp(to + 0x3C, "CJKTFW89", 8)))
				stop("header", f->addr);
			done += n;
			progress(CHECK_PERCENT / 2 +
			        (uint32_t)((uint64_t)done * (CHECK_PERCENT - CHECK_PERCENT / 2) / total));
		}
		if (st.crc != f->crc)
			stop("CRC", f->addr);
	}
	contents = keep;
}

/* --- Writing -------------------------------------------------------------------------------- */

/* Where to read the flash at ADDR. What was erased or programmed since is read from the chip again
 * only after flash_changed(). */
static uint8_t *flash_at(uint32_t addr) {
	return (uint8_t *)(uintptr_t)(addr - FW89_FLASH_BASE + FLASH_CACHED);
}

static void flash_changed(uint32_t start, uint32_t size) {
	hal_dcache_invalidate(flash_at(start), size);
}

static int program(const struct hal_cfi_chip *c, uint32_t start, uint32_t size, bool erase) {
	const uint8_t *now = flash_at(start);
	int err = erase ? hal_cfi_erase(c, start) : 0;

	flash_changed(start, size);
	for (uint32_t at = 0; at < size && !err; at += c->buffer_size) {
		if (memcmp(now + at, block + at, c->buffer_size))
			err = hal_cfi_program(c, start + at, block + at, c->buffer_size);
		hal_pmic_wdt_poll();
	}
	flash_changed(start, size);
	return err ? err : memcmp(now, block, size) ? HAL_CFI_ERR_VERIFY : 0;
}

/* The block at START gets block[]; false if it held it already. */
static bool write_block(const struct hal_cfi_chip *c, uint32_t start, uint32_t size) {
	int err = 0;

	for (unsigned i = 0; i < TRIES; i++) {
		enum block_need need = block_need(flash_at(start), block, size, c->buffer_size);
		if (need == BLOCK_SAME)
			return i > 0;
		if (!writing)
			show(UPDATER_PICTURE_WRITING);
		writing = true;
		/* From here on the phone doesn't return to a stock firmware. */
		updater_reset_record = 0;
		err = hal_cfi_apps_open(start, size);
		if (!err)
			err = hal_cfi_unlock(c, start);
#if FW89_IMAGE_HAS_S75
		bool protect = false;
		if (err == HAL_CFI_ERR_LOCKED && c->cmdset == HAL_CFI_CMDSET_AMD) {
			err = hal_cfi_apps_dyb(c, start, false);
			protect = !err;
		}
#endif
		if (!err)
			err = program(c, start, size, need == BLOCK_ERASE);
		hal_cfi_lock(c, start);
#if FW89_IMAGE_HAS_S75
		if (protect && hal_cfi_apps_dyb(c, start, true))
			say("%08x left unprotected", (unsigned)start);
#endif
		hal_cfi_apps_open(0, 0);
		if (!err) {
			say("%08x %s", (unsigned)start, need == BLOCK_ERASE ? "erased, written" : "written");
			return true;
		}
		say("%08x: %s", (unsigned)start, hal_cfi_strerror(err));
	}
	stop(hal_cfi_strerror(err), start);
}

static void write_files(uint32_t total) {
	uint32_t i = 0, at = 0, done = 0, written = 0, same = 0, blocks = 0;

	if (!contents)
		stream_open(&req->file[0]);
	while (i < req->nfiles) {
		uint32_t start, size, before = done;
		const struct hal_cfi_chip *c = chip_at(req->file[i].addr + at);
		hal_cfi_block(c, req->file[i].addr + at, &start, &size);
		/* What no file covers keeps its contents. */
		if (req->file[i].addr + at > start || req->file[i].size - at < size)
			memcpy(block, flash_at(start), size);
		while (i < req->nfiles && req->file[i].addr + at < start + size) {
			const struct updater_file *f = &req->file[i];
			uint32_t to = f->addr + at - start, n = size - to;
			if (n > f->size - at)
				n = f->size - at;
			if (contents)
				memcpy(block + to, contents + done, n);
			else if (!stream_read(block + to, n))
				stop("contents", start);
			at += n;
			done += n;
			if (at < f->size)
				break;
			if (!contents && st.crc != f->crc)
				stop("CRC", f->addr);
			at = 0;
			if (++i < req->nfiles && !contents)
				stream_open(&req->file[i]);
		}
		if (write_block(c, start, size))
			written += done - before;
		else
			same++;
		hal_pmic_wdt_poll();
		blocks++;
		count(done, written);
		progress(CHECK_PERCENT + (uint32_t)((uint64_t)done * (100 - CHECK_PERCENT) / total));
	}
	say("%u blocks, %u of them already right", (unsigned)blocks, (unsigned)same);
	say("%u bytes written, %u already there", (unsigned)written, (unsigned)(done - written));
}

/* --- Start ---------------------------------------------------------------------------------- */

/* The first C code, the MMU off and .bss not cleared: only the stack may be used. */
_Noreturn void updater_main(const struct updater_request *from, uint32_t size) {
	extern uint32_t _sbss[], _ebss[];

	memmove((void *)(uintptr_t)REQUEST_START, from, size);
	for (uint32_t *p = _sbss; p < _ebss; p++)
		*p = 0;
	req = (const struct updater_request *)(uintptr_t)REQUEST_START;
	hal_stm_init();
	hal_pmic_wdt_take_over();
	mmu_start();
	hal_usart0_puts("\n");

	const uint32_t head = offsetof(struct updater_request, crc) + sizeof(req->crc);
	const struct fw89_board *board = NULL;
	for (unsigned i = 0; i < FW89_IMAGE_BOARDS; i++)
		if (fw89_boards[i].phone == req->phone)
			board = &fw89_boards[i];
	/* Without its request the updater knows neither the phone nor the way back: the watchdog ends
	 * it. */
	if (!board || req->magic != UPDATER_MAGIC || req->size != size || !req->nfiles ||
	        req->nfiles > UPDATER_FILES ||
	        upd89_crc32(0, (const uint8_t *)req + head, size - head) != req->crc)
		hal_panic("updater: bad request");
	fw89_board_set(board);
	updater_reset_busap = req->reset_busap;
	updater_reset_record = req->reset_record;
	bare_os_init();

	int ret = display_adopt((int)req->panel_strap);
	screen = ret == 0;
	say("%s, %u files, %u bytes on the %s, display %d", board->name, (unsigned)req->nfiles,
	        (unsigned)req->file_size,
	        req->where.source == UPDATER_SOURCE_CARD ? "card" : "phone", ret);
	show(UPDATER_PICTURE_SCREEN);
	show(UPDATER_PICTURE_READING);
	progress(0);

	uint32_t total = 0, began = hal_stm_us(), loaded, checked;
	for (uint32_t i = 0; i < req->nfiles; i++)
		total += req->file[i].size;
	if (!total)
		stop("size", 0);
	check_places();
	load();
	loaded = hal_stm_us();
	check_files(total);
	checked = hal_stm_us();
	say("checked%s, writing", contents ? ", kept in memory" : cached ? " in memory" : "");
	show(UPDATER_PICTURE_WRITING);
	write_files(total);
	say("%u ms to read the file, %u to check it, %u to compare and write",
	        (unsigned)((loaded - began) / 1000), (unsigned)((checked - loaded) / 1000),
	        (unsigned)((hal_stm_us() - checked) / 1000));
	progress(100);
	show(UPDATER_PICTURE_DONE);
	say("done");
	hal_msleep(DONE_MS);
	restart();
}
