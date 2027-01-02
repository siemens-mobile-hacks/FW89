/* SPDX-License-Identifier: MIT */
/*
 * Firmware updates (fw89/system/update.h, doc/updates.md): the update file's checks, and the
 * request for the updater, with its screen (update_page.c).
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
#include "update_page.h"

/* Runs the file may have: first counted, then this many more, as the last sync can add some. */
#define SPARE_RUNS  64u
#define HEAD_PACKED 4096u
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

/* Whether apps made for the phone's firmware may ask for more than U's has. */
static bool older(const struct upd89 *u) {
	unsigned major = 0, minor = 0;
	struct updater_phone phone;
	if (updater_phone(&phone) < 0 ||
	        !upd89_firmware(u, &(struct upd89_phone){.fw_start = phone.fw_start}))
		return false;
	sscanf(u->sdk, "%u.%u", &major, &minor);
	return major * 65536u + minor < fw89_sdk_version();
}

static void describe(const struct upd89 *u, struct fw89_update_info *out) {
	static char note[512];
	snprintf(out->name, sizeof(out->name), "%s", u->name);
	snprintf(out->version, sizeof(out->version), "%s", u->version);
	snprintf(out->description, sizeof(out->description), "%s", u->description);
	out->size = u->total;
	out->older = older(u);
	snprintf(note, sizeof(note), "%s%s%s", out->older ? ui_tr("update.older") : "",
	        out->older ? "\n" : "", ui_tr(NOTE));
	out->note = note;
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

/* --- Installing ------------------------------------------------------------------------------ */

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
	req = ui_update_request(u, DONE, size, where->nruns + SPARE_RUNS, &up.capacity, ram);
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
