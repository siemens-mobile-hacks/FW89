/* SPDX-License-Identifier: MIT */
/*
 * Firmware updates (fw89/system/update.h, doc/updates.md): the update file's checks, and the
 * request for the updater, which has no fonts or languages: its screen is drawn here, once for
 * every message it can show, and goes along as pictures.
 *
 * Console lines (trace on): "ui: update ...".
 */
#include <fw89/system/app.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fw89.h>
#include <fw89/system/download.h>
#include <fw89/system/store.h>
#include <fw89/system/update.h>
#include <platform/board.h>
#include <platform/updater.h>
#include <powerd/powerd.h>

#include "ui/core.h"
#include "ui/ui.h"

#if defined(FW89_SGOLD_SHELL) || defined(FW89_HOST) || (defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT))
/* A RAM boot of an SGOLD has no updater: its firmware comes with the cable install, which keeps the
 * stock's bytes for the way back (doc/updates.md). */
#ifdef FW89_SGOLD_FULL
#define WHY "update.needs_install"
#else
#define WHY "update.unsupported"
#endif
int fw89_update_read(const char *path, struct fw89_update_info *out, const char **why) {
	(void)path;
	(void)out;
	*why = ui_tr(WHY);
	return -ENOTSUP;
}

int fw89_update_install(const char *path, const char **why) {
	return fw89_update_read(path, NULL, why);
}

int fw89_update_ready(const char **why) {
	return fw89_update_read(NULL, NULL, why);
}

int fw89_update_read_ram(
        const struct fw89_download_buffer *ram, struct fw89_update_info *out, const char **why) {
	(void)ram;
	return fw89_update_read(NULL, out, why);
}

int fw89_update_install_ram(const struct fw89_download_buffer *ram, const char **why) {
	return fw89_update_read_ram(ram, NULL, why);
}

int ui_update_install_ram(struct ui_upload *upload, const char **why) {
	(void)upload;
	return fw89_update_read(NULL, NULL, why);
}
#else

#include "miniz.h"
#include "upd89/upd89.h"

/* Runs the file may have: first counted, then this many more, as the last sync can add some. */
#define SPARE_RUNS  64u
#define HEAD_PACKED 4096u
#define BAR_H       (UI_SPACE_M)
#define ERR_UNKNOWN_FLASH 1 /* beside enum upd89_error */

/* No SGOLD phone's restart is proven yet (doc/hw/sgold-s66-power.md "Restart"): one that fails
 * leaves the phone switched off. */
#ifdef FW89_SGOLD_FULL
#define NOTE (powerd_reads_battery() ? "update.restarts" : "update.restarts_battery")
#define DONE "update.done_or_off"
#else
#ifdef FW89_RAMBOOT
#define NOTE "update.replaces"
#else
#define NOTE "update.restarts"
#endif
#define DONE "update.done"
#endif

/* Its size, then raw deflate (os/updater/build.sh). */
extern const uint8_t updater_program[], updater_program_end[];

/* --- The update file ------------------------------------------------------------------------ */

static int read_fd(void *ctx, uint32_t off, void *buf, uint32_t len) {
	return pread(*(int *)ctx, buf, len, (off_t)off) == (ssize_t)len ? 0 : -1;
}

static const char *reason(int err) {
	switch (err) {
		case UPD89_ERR_READ:
			return ui_tr("update.cant_read");
		case UPD89_ERR_DAMAGED:
			return ui_tr("update.damaged");
		case UPD89_ERR_PHONE:
			return ui_tr("update.other_phone");
		case UPD89_ERR_MEMORY:
			return ui_tr("update.no_memory");
		case ERR_UNKNOWN_FLASH:
			return ui_tr("update.unsupported");
		default:
			return ui_tr("update.bad_file");
	}
}

/* The first bytes of F's contents. */
static int read_head(const struct upd89_source *src, const struct upd89_file *f, uint8_t head[UPD89_HEADER_BYTES]) {
	if (f->size < UPD89_HEADER_BYTES)
		return UPD89_ERR_IMAGE;
	if (!f->deflated)
		return src->read(src->ctx, f->data, head, UPD89_HEADER_BYTES) ? UPD89_ERR_READ : 0;
	struct {
		tinfl_decompressor d;
		uint8_t in[HEAD_PACKED];
	} *z = malloc(sizeof(*z));
	size_t in = f->packed < HEAD_PACKED ? f->packed : HEAD_PACKED, out = UPD89_HEADER_BYTES;
	int ret = 0;
	if (!z)
		return UPD89_ERR_MEMORY;
	if (src->read(src->ctx, f->data, z->in, (uint32_t)in)) {
		ret = UPD89_ERR_READ;
	} else {
		tinfl_init(&z->d);
		tinfl_decompress(&z->d, z->in, &in, head, head, &out,
		        TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF | TINFL_FLAG_HAS_MORE_INPUT);
		if (out != UPD89_HEADER_BYTES)
			ret = UPD89_ERR_DAMAGED;
	}
	free(z);
	return ret;
}

static int read_ram(void *ctx, uint32_t off, void *buf, uint32_t len) {
	const struct ui_upload *upload = ctx;
	if (off > upload->size || len > upload->size - off)
		return -1;
	memcpy(buf, upload->data + off, len);
	return 0;
}

static int check(const struct upd89_source *src, struct upd89 *u, const struct ui_upload *bin) {
	struct updater_phone phone;
	uint8_t head[UPD89_HEADER_BYTES];
	int ret;
	if (updater_phone(&phone) < 0)
		return ERR_UNKNOWN_FLASH;
	const struct upd89_phone p = {.image = phone.image,
	        /* Phones that differ in their flash layouts go by the layout, not by their names. */
	        .board = phone.layout[0] ? phone.image : platform_board_name(),
	        .layout = phone.layout[0] ? phone.layout : NULL,
	        .fw_start = phone.fw_start,
	        .fw_size = phone.fw_size,
	        .gap_start = phone.gap_start,
	        .gap_end = phone.gap_end,
	        .end = phone.end,
	        .kept = (const uint32_t(*)[2])phone.kept,
	        .nkept = phone.nkept};
	if (bin) {
		/* A raw firmware update has exactly one destination, selected by
		 * the phone. Never take flash addresses from the PC or filename. */
		memset(u, 0, sizeof(*u));
		strcpy(u->name, "FW89");
		strcpy(u->version, "ADB");
		strcpy(u->layouts, phone.layout);
		u->total = bin->unpacked;
#ifdef FW89_SGOLD_FULL
		/* Include the installed Start in the compatibility checks only.
		 * It must already be a Start, not a pre-Start firmware. */
		u->file[u->nfiles++] = (struct upd89_file){.addr = p.fw_start, .size = p.gap_start - p.fw_start};
#endif
		u->file[u->nfiles++] = (struct upd89_file){.addr = p.gap_end ? p.gap_end : p.fw_start,
		        .size = bin->unpacked, .packed = bin->size, .crc = bin->crc, .deflated = true};
	} else if ((ret = upd89_open(u, src)))
		return ret;
	ret = upd89_check(u, &p);
	const struct upd89_file *fw = upd89_firmware(u, &p);
	if (ret || !fw)
		return ret;
#ifdef FW89_SGOLD_FULL
	if (bin) {
		updater_start_header(head);
		if (memcmp(head + 0xe0, "STRT", 4))
			return UPD89_ERR_IMAGE;
	} else
#endif
	if ((ret = read_head(src, fw, head)))
		return ret;
	ret = upd89_check_header(head, upd89_firmware_size(u, &p), &p);
#ifdef FW89_SGOLD_FULL
	uint8_t body[UPD89_HEADER_BYTES];
	const struct upd89_file *rest = upd89_body(u, &p);
	if (!ret)
		ret = read_head(src, rest, body);
	if (!ret)
		ret = upd89_check_body(head, body, rest->size, &p);
	if (!ret && bin) {
		u->file[0] = *rest;
		u->nfiles = 1;
	}
#else
	uint32_t image_size;
	memcpy(&image_size, head + 0x5c, sizeof(image_size));
	if (bin && image_size != bin->unpacked)
		return UPD89_ERR_IMAGE;
#endif
	return ret;
}

static int check_fd(int fd, struct upd89 *u, uint32_t *size) {
	struct stat sb;
	if (fstat(fd, &sb) < 0)
		return UPD89_ERR_READ;
	if (!S_ISREG(sb.st_mode) || sb.st_size <= 0 || (uint64_t)sb.st_size > UINT32_MAX)
		return UPD89_ERR_FORMAT;
	*size = (uint32_t)sb.st_size;
	return check(&(struct upd89_source){.read = read_fd, .inflate = fw89_inflate, .ctx = &fd, .size = *size}, u, NULL);
}

/* The file open for reading, and what it holds in *U (to be freed), or -1. */
static int open_update(const char *path, struct upd89 **u, uint32_t *size, const char **why) {
	int fd = open(path, O_RDONLY | O_CLOEXEC), ret = fd < 0 ? UPD89_ERR_READ : UPD89_ERR_MEMORY;
	*u = fd < 0 ? NULL : malloc(sizeof(**u));
	if (*u)
		ret = check_fd(fd, *u, size);
	if (ui_test.trace)
		printf("ui: update %s %d\n", path, ret);
	if (!ret)
		return fd;
	*why = reason(ret);
	free(*u);
	*u = NULL;
	if (fd >= 0)
		close(fd);
	return -1;
}

static void describe(const struct upd89 *u, struct fw89_update_info *out) {
	snprintf(out->name, sizeof(out->name), "%s", u->name);
	snprintf(out->version, sizeof(out->version), "%s", u->version);
	snprintf(out->description, sizeof(out->description), "%s", u->description);
	out->size = u->total;
	out->note = ui_tr(NOTE);
}

int fw89_update_read(const char *path, struct fw89_update_info *out, const char **why) {
	struct upd89 *u;
	uint32_t size;
	int fd = open_update(path, &u, &size, why);
	if (fd < 0)
		return -EINVAL;
	describe(u, out);
	free(u);
	close(fd);
	return 0;
}

static int check_ram(struct ui_upload *upload, struct upd89 *u, const char **why) {
	int ret = check(
	        &(struct upd89_source){
	                .read = read_ram, .inflate = fw89_inflate, .ctx = upload, .size = upload->size},
	        u, upload->unpacked ? upload : NULL);
	if (ret)
		*why = reason(ret);
	return ret;
}

static int store_upload(
        const struct fw89_download_buffer *ram, struct ui_upload *upload, const char **why) {
	if (!ram->data || !ram->size || ram->size > UPDATER_RAM_LIMIT || ((uintptr_t)ram->data & 31u) ||
	        ram->capacity < updater_ram_span(ram->size) + UPDATER_RAM_RESERVE) {
		*why = ui_tr("update.no_memory");
		return -ENOMEM;
	}
	*upload = (struct ui_upload){.data = ram->data, .size = ram->size};
	return 0;
}

int fw89_update_read_ram(
        const struct fw89_download_buffer *ram, struct fw89_update_info *out, const char **why) {
	struct ui_upload upload;
	int ret = store_upload(ram, &upload, why);
	if (ret)
		return ret;
	struct upd89 *u = malloc(sizeof(*u));
	if (!u) {
		*why = ui_tr("update.no_memory");
		return -ENOMEM;
	}
	ret = check_ram(&upload, u, why);
	if (!ret)
		describe(u, out);
	free(u);
	return ret;
}

/* --- The updater's screen ------------------------------------------------------------------- */

struct page {
	lv_obj_t *screen, *status, *text, *bar;
	lv_obj_t *counts;                 /* the rows under the text while writing */
	lv_obj_t *digits;                 /* the updater's 0 to 9 and point, on a screen of their own */
	lv_obj_t *glyph[UPDATER_GLYPHS];
	int32_t digit_w, digit_h;
	lv_obj_t *after[UPDATER_NUMBERS]; /* what a number stands before */
};

static void build_digits(struct page *p) {
	p->digits = ui_box(ui_box(NULL)); /* a screen always has the display's size */
	ui_set_bg(p->digits, UI_C_BG, LV_OPA_COVER);
	p->digit_w = 0;
	p->digit_h = ui_line(UI_T_CAPTION);
	for (int i = 0; i < UPDATER_GLYPHS; i++) {
		char c[2] = {(char)('0' + i), 0};
		p->glyph[i] = ui_label(p->digits, UI_T_CAPTION, UI_C_TEXT, i < 10 ? c : ui_tr("ui.decimal"));
		lv_obj_set_pos(p->glyph[i], 0, i * p->digit_h);
	}
	lv_obj_update_layout(p->digits);
	for (int i = 0; i < UPDATER_GLYPHS; i++)
		p->digit_w = LV_MAX(p->digit_w, lv_obj_get_width(p->glyph[i]));
	lv_obj_set_size(p->digits, p->digit_w, UPDATER_GLYPHS * p->digit_h);
}

/* Room for the number BYTES in MB. */
static int32_t number_width(const struct page *p, uint32_t bytes) {
	return (bytes >= 100u << 20 ? 4 : bytes >= 10u << 20 ? 3 : 2) * p->digit_w +
	       lv_obj_get_width(p->glyph[UPDATER_GLYPHS - 1]);
}

static void build_counts(struct page *p) {
	static const char *const labels[] = {
	        [UPDATER_NUMBER_WRITTEN] = "update.written", [UPDATER_NUMBER_SAME] = "update.same"};
	p->counts = ui_box(p->status);
	lv_obj_set_size(p->counts, UI_SCREEN_W - 4 * UI_PAD, 2 * p->digit_h);
	lv_obj_align(p->counts, LV_ALIGN_BOTTOM_MID, 0, 0);
	for (int i = UPDATER_NUMBER_WRITTEN; i <= UPDATER_NUMBER_SAME; i++) {
		int32_t y = (i - UPDATER_NUMBER_WRITTEN) * p->digit_h;
		char unit[16];
		lv_obj_align(ui_label(p->counts, UI_T_CAPTION, UI_C_TEXT2, ui_tr(labels[i])),
		        LV_ALIGN_TOP_LEFT, 0, y);
		snprintf(unit, sizeof(unit), " %s", ui_tr("ui.size_units.2"));
		p->after[i] = ui_label(p->counts, UI_T_CAPTION, UI_C_TEXT2, unit);
		lv_obj_align(p->after[i], LV_ALIGN_TOP_RIGHT, 0, y);
	}
}

static lv_obj_t *paragraph(lv_obj_t *o, enum ui_type t, enum ui_color c, const char *text) {
	lv_obj_t *l = ui_label(o, t, c, text);
	lv_obj_set_width(l, UI_SCREEN_W - 2 * UI_PAD);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	return l;
}

static void build_page(struct page *p, const struct upd89 *u) {
	char name[100];
	build_digits(p);
	p->screen = ui_box(NULL);
	lv_obj_set_size(p->screen, UI_SCREEN_W, UI_SCREEN_H);
	ui_set_bg(p->screen, UI_C_BG, LV_OPA_COVER);
	lv_obj_t *title = paragraph(p->screen, UI_T_TITLE, UI_C_TEXT, ui_tr("update.updating"));
	ui_label_wrap(title, 2);
	lv_obj_align(title, LV_ALIGN_TOP_MID, 0, UI_SPACE_L);
	snprintf(name, sizeof(name), "%s %s", u->name, u->version);
	lv_obj_t *what = paragraph(p->screen, UI_T_CAPTION, UI_C_TEXT2, name);
	lv_obj_align_to(what, title, LV_ALIGN_OUT_BOTTOM_MID, 0, UI_SPACE_XS);
	lv_obj_t *warning = paragraph(p->screen, UI_T_CAPTION, UI_C_TEXT2,
	        ui_tr(fw89_device_has_card_slot() ? "update.keep_on" : "update.keep_on_phone"));
	ui_label_wrap(warning, 3);
	lv_obj_align(warning, LV_ALIGN_BOTTOM_MID, 0, -UI_SPACE_M);
	/* In MB even when it is small, as the numbers are. */
	uint32_t tenths = (uint32_t)((u->total * 10ull + (1u << 19)) >> 20);
	snprintf(name, sizeof(name), " / %u%s%u %s", (unsigned)(tenths / 10), ui_tr("ui.decimal"),
	        (unsigned)(tenths % 10), ui_tr("ui.size_units.2"));
	lv_obj_t *size = ui_label(p->screen, UI_T_CAPTION, UI_C_TEXT2, name);
	p->after[UPDATER_NUMBER_CHECKED] = size;
	lv_obj_align_to(size, warning, LV_ALIGN_OUT_TOP_MID, number_width(p, u->total) / 2, -UI_SPACE_S);
	p->bar = ui_box(p->screen);
	lv_obj_set_size(p->bar, UI_SCREEN_W - 4 * UI_PAD, BAR_H);
	lv_obj_update_layout(p->screen);
	lv_obj_align(p->bar, LV_ALIGN_TOP_MID, 0, lv_obj_get_y(size) - UI_SPACE_XS - BAR_H);
	lv_obj_update_layout(p->screen);
	int32_t top = lv_obj_get_y2(what) + UI_SPACE_S, end = lv_obj_get_y(p->bar) - UI_SPACE_S;
	p->status = ui_box(p->screen);
	lv_obj_set_pos(p->status, 0, top);
	lv_obj_set_size(p->status, UI_SCREEN_W, end - top);
	ui_set_bg(p->status, UI_C_BG, LV_OPA_COVER);
	p->text = paragraph(p->status, UI_T_BODY, UI_C_TEXT, "");
	ui_label_wrap(p->text, (end - top) / ui_line(UI_T_BODY));
	build_counts(p);
}

/* The status part as picture ID has it. */
static void set_status(struct page *p, enum updater_picture_id id, const char *text) {
	bool counts = id == UPDATER_PICTURE_WRITING || id == UPDATER_PICTURE_DONE;
	lv_label_set_text(p->text, text);
	lv_obj_set_hidden(p->counts, !counts);
	lv_obj_align(p->text, LV_ALIGN_CENTER, 0, counts ? -p->digit_h : 0);
	lv_obj_update_layout(p->screen);
}

static void place_numbers(const struct page *p, uint32_t total, struct updater_request *r) {
	for (int i = 0; i < UPDATER_NUMBERS; i++) {
		lv_area_t a;
		int32_t w = number_width(p, total);
		lv_obj_get_coords(p->after[i], &a);
		r->number[i] =
		        (struct updater_number){.x = (uint16_t)(a.x1 - w), .y = (uint16_t)a.y1, .w = (uint16_t)w};
	}
	r->number_bg = lv_color_to_u16(ui_color(UI_C_BG));
	r->digits.w = (uint16_t)p->digit_w;
	r->digits.h = (uint16_t)p->digit_h;
	for (int i = 0; i < UPDATER_GLYPHS; i++)
		r->digits.advance[i] = (uint8_t)lv_obj_get_width(p->glyph[i]);
}

static bool draw(lv_obj_t *o, uint8_t *px, uint32_t w, uint32_t h) {
	lv_draw_buf_t db;
	return lv_draw_buf_init(&db, w, h, LV_COLOR_FORMAT_RGB565, w * 2, px, w * h * 2) ==
	               LV_RESULT_OK &&
	       lv_snapshot_take_to_draw_buf(o, LV_COLOR_FORMAT_RGB565, &db) == LV_RESULT_OK;
}

static const char *const messages[UPDATER_PICTURES] = {
        [UPDATER_PICTURE_SCREEN] = "update.reading",
        [UPDATER_PICTURE_READING] = "update.reading",
        [UPDATER_PICTURE_WRITING] = "update.writing",
        [UPDATER_PICTURE_CARD] = "update.card",
        [UPDATER_PICTURE_DONE] = DONE,
        [UPDATER_PICTURE_REFUSED] = "update.refused",
        [UPDATER_PICTURE_FAILED] = "update.failed",
};

/* The request with its pictures, and room for RUNS runs at its end; NULL without the memory. */
static struct updater_request *build_request(const struct upd89 *u, uint32_t file_size,
        uint32_t runs, size_t *capacity, void *ram) {
	struct page page;
	build_page(&page, u);
	const uint32_t w = UI_SCREEN_W, strip = (uint32_t)lv_obj_get_height(page.status);
	const uint32_t row = (w * 2 + 3) & ~3u;
	size_t at = (sizeof(struct updater_request) + LV_DRAW_BUF_ALIGN - 1) & ~(LV_DRAW_BUF_ALIGN - 1u);
	const size_t screen = (row * UI_SCREEN_H + LV_DRAW_BUF_ALIGN - 1) & ~(LV_DRAW_BUF_ALIGN - 1u);
	const size_t part = (row * strip + LV_DRAW_BUF_ALIGN - 1) & ~(LV_DRAW_BUF_ALIGN - 1u);
	const uint32_t digits_h = (uint32_t)(UPDATER_GLYPHS * page.digit_h);
	const size_t digits = ((uint32_t)page.digit_w * 2 * digits_h + 3) & ~(size_t)3;
	*capacity = at + screen + (UPDATER_PICTURES - 1) * part + digits +
	            runs * sizeof(struct updater_run);
	struct updater_request *r = *capacity > (ram ? UPDATER_RAM_RESERVE : UPDATER_REQUEST_MAX)
	                                    ? NULL
	                                    : ram ? ram : aligned_alloc(32, (*capacity + 31) & ~(size_t)31);
	bool ok = r != NULL;
	if (ok)
		memset(r, 0, sizeof(*r));
	for (int i = 0; ok && i < UPDATER_PICTURES; i++) {
		bool whole = i == UPDATER_PICTURE_SCREEN;
		set_status(&page, (enum updater_picture_id)i, ui_tr(messages[i]));
		r->picture[i] = (struct updater_picture){.y = whole ? 0 : (uint16_t)lv_obj_get_y(page.status),
		        .w = (uint16_t)w,
		        .h = whole ? UI_SCREEN_H : (uint16_t)strip,
		        .px = (uint32_t)at};
		ok = draw(whole ? page.screen : page.status, (uint8_t *)r + at, w, r->picture[i].h);
		at += whole ? screen : part;
	}
	if (ok) {
		place_numbers(&page, u->total, r);
		r->digits.px = (uint32_t)at;
		ok = draw(page.digits, (uint8_t *)r + at, (uint32_t)page.digit_w, digits_h);
		at += digits;
	}
	if (ok) {
		r->runs = (uint32_t)at;
		r->bar_x = (uint16_t)lv_obj_get_x(page.bar);
		r->bar_y = (uint16_t)lv_obj_get_y(page.bar);
		r->bar_w = (uint16_t)lv_obj_get_width(page.bar);
		r->bar_h = (uint16_t)lv_obj_get_height(page.bar);
		r->bar_on = lv_color_to_u16(ui_color(UI_C_PROGRESS_FILL));
		r->bar_off = lv_color_to_u16(ui_color(UI_C_PROGRESS_TRACK));
		r->file_size = file_size;
		r->nfiles = u->nfiles;
		for (unsigned i = 0; i < u->nfiles; i++)
			r->file[i] = (struct updater_file){.addr = u->file[i].addr,
			        .size = u->file[i].size,
			        .data = u->file[i].data,
			        .packed = u->file[i].packed,
			        .crc = u->file[i].crc,
			        .deflated = u->file[i].deflated};
	}
	lv_obj_delete(page.screen);
	lv_obj_delete(lv_obj_get_parent(page.digits));
	if (!ok) {
		if (!ram)
			free(r);
		r = NULL;
	}
	return r;
}

static int install(const char *path, struct ui_upload *upload, const char **why) {
	static_assert(UPD89_FILES <= UPDATER_FILES, "the request holds every file");
	struct updater_where *where = malloc(sizeof(*where));
	struct updater_request *req = NULL;
	struct powerd_update up = {.fd = -1};
	struct upd89 *u = NULL;
	void *program = NULL;
	uint32_t size;
	int ret = -ENOMEM;
	*why = ui_tr("update.no_memory");
	if (!where)
		return ret;
	if (ui_call_live()) {
		free(where);
		*why = ui_tr("update.call");
		return -EBUSY;
	}
	if (fw89_store_running()) { /* it writes the application area */
		free(where);
		*why = ui_tr("update.busy");
		return -EBUSY;
	}
	void *ram = NULL;
	if (upload) {
		u = malloc(sizeof(*u));
		if (!u)
			goto out;
		size = upload->size;
		ram = upload->data + updater_ram_span(size);
		ret = check_ram(upload, u, why);
		if (ret)
			goto out;
		where->nruns = 0;
	} else {
		up.fd = open_update(path, &u, &size, why);
		if (up.fd < 0) {
			ret = -EINVAL;
			goto out;
		}
		ret = updater_locate(up.fd, NULL, 0, where);
		if (ret != -E2BIG) {
			*why = ui_tr(fw89_device_has_card_slot() ? "update.wrong_place" : "update.wrong_place_phone");
			ret = ret < 0 ? ret : -EINVAL;
			goto out;
		}
	}
	ret = -ENOMEM;
	uint32_t program_size;
	memcpy(&program_size, updater_program, sizeof(program_size));
	up.program_size = program_size;
	program = aligned_alloc(32, (up.program_size + 31) & ~(size_t)31);
	req = build_request(u, size, where->nruns + SPARE_RUNS, &up.capacity, ram);
	if (!program || !req)
		goto out;
	const uint8_t *packed = updater_program + sizeof(program_size);
	if (fw89_inflate(program, program_size, packed, (size_t)(updater_program_end - packed)) !=
	        (long)program_size) {
		ret = -EIO;
		*why = ui_tr("update.cant_start");
		goto out;
	}
	if (ram)
		req->where.source = UPDATER_SOURCE_RAM;
	up.program = program;
	up.request = req;
	powerd_update_set(&up);
	ret = ui_power_update();
	/* powerd is slow to answer, but has the request. */
	if (ret == -ETIMEDOUT)
		ret = 0;
	static_assert(POWERD_UPDATE_PERCENT == 30, "update.battery names the level");
	*why = ui_tr(ret == -EAGAIN ? "update.battery" : "update.cant_start");
out:
	free(u);
	free(where);
	if (ret < 0) {
		powerd_update_set(&(struct powerd_update){0});
		if (!ram)
			free(req);
		free(program);
		if (up.fd >= 0)
			close(up.fd);
	}
	return ret;
}

int fw89_update_ready(const char **why) {
#ifdef FW89_SGOLD_FULL
	if (!powerd_reads_battery())
		return 0;
#endif
	if (ui_status.battery >= POWERD_UPDATE_PERCENT)
		return 0;
	*why = ui_tr("update.battery");
	return -EAGAIN;
}

int fw89_update_install(const char *path, const char **why) {
	return install(path, NULL, why);
}

int fw89_update_install_ram(const struct fw89_download_buffer *ram, const char **why) {
	struct ui_upload upload;
	int ret = store_upload(ram, &upload, why);
	return ret ? ret : install(NULL, &upload, why);
}

int ui_update_install_ram(struct ui_upload *upload, const char **why) {
	return install(NULL, upload, why);
}
#endif
