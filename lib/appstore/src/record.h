/* SPDX-License-Identifier: MIT */
/* The apps store's record layout (appstore.c), shared with the package re-emitter (emit.c). */
#pragma once

#include <stdint.h>

#include "appstore/appstore.h"

/*
 * A record's first 1 KiB is its control region: only its state words, each in the 'A' half
 * (bytes 0-15) of a 32-byte segment of its own, programmed once each, later. The header and body
 * follow from the next 1 KiB, programmed once, in one call per 4 KiB page from a page's (and so a
 * 1 KiB program region's) first byte. That keeps the EL71's program regions
 * (doc/hw/nor-flash.md fact 16): the control region stays in control mode, every other region
 * gets one buffered program from its first byte (hal_cfi_program splits at the 1 KiB buffer).
 */
#define MAGIC      "FW89APP2"
#define COMMIT_OFF 0u
#define DEAD_OFF   32u
#define HDR_OFF    1024u
#define META_OFF   (HDR_OFF + 256u) /* the body: names, tables, then code from the next page */
#define ERASED     0xFFFFFFFFu
#define NAME_FIELD (APPSTORE_NAME_MAX + 1)
#define PROVIDERS  16

enum { PAGE_FREE, PAGE_USED, PAGE_LIVE, PAGE_RESERVED };

/* The record header, at its start. Every field is a little-endian word. */
struct hdr {
	char magic[8];
	uint32_t seq, size, used, body_crc;
	uint32_t kind, core_id;
	uint32_t data_va, data_size, hot_va, hot_size;
	uint32_t entry_region, entry_off, stack;
	uint32_t code_off, code_size, hot_off, data_off, data_init;
	uint32_t veneers, nimports;
	uint32_t strings_off, strings_len; /* name, version, bundle, then the manifest */
	uint32_t manifest_off, manifest_len;
	uint32_t relocs_off, nrelocs;
	uint32_t imports_off, imports_len;
	uint32_t exports_off, nexports;
	uint32_t providers_off, nproviders;
	uint32_t res_off, res_count;
	uint32_t reserved[14];
	uint32_t header_crc; /* over everything above */
};
_Static_assert(sizeof(struct hdr) <= META_OFF - HDR_OFF, "header fits before the body");

/* A relocation as stored: import >= 0 or a target region (ELFLOAD_ABSOLUTE: target itself).
 * TYPE has SREL_BLX set for a branch the .elf had as BLX. */
#define SREL_BLX 0x80u
struct srel {
	uint8_t region, type, target_region, thumb;
	int32_t import;
	uint32_t offset, target;
	int32_t addend;
};

struct sexport {
	uint32_t name_off; /* in the record */
	uint32_t region, off;
};

struct sprovider {
	char name[NAME_FIELD];
	uint32_t seq;
};

struct sres {
	uint32_t name_off, off, len;
};

/* reserved[1]: the relocations are sorted by region and offset (every record written since the
 * re-emitter, D111): emit.c finds a range's by bisection. Older records are relinked first. */
#define RELOCS_SORTED 0x534F5254u
