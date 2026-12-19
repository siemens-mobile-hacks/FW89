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
 *
 * MAGIC records keep their relocations as streams (relocs.h); MAGIC_V2 records, written before,
 * as a sorted list of struct srel. A V2 record mounts and runs, is stale, and its relink (or a
 * move) writes it again as a MAGIC one.
 */
#define MAGIC      "FW89APP3"
#define MAGIC_V2   "FW89APP2"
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
	uint32_t relocs_off, relocs_len;   /* the streams' bytes (MAGIC_V2: the number of srel) */
	uint32_t imports_off, imports_len;
	uint32_t exports_off, nexports;
	uint32_t providers_off, nproviders;
	uint32_t res_off, res_count;
	uint32_t buried;                   /* a tombstone: the kind of module it hides */
	uint32_t sorted;                   /* MAGIC_V2: RELOCS_SORTED when its srel are sorted */
	uint32_t nrel[ELFLOAD_REGIONS];    /* the sites in each region (the .elf's relocations) */
	uint32_t ncross;                   /* the PC-relative ones aimed outside their region */
	uint32_t reserved[8];
	uint32_t header_crc; /* over everything above */
};
_Static_assert(sizeof(struct hdr) <= META_OFF - HDR_OFF, "header fits before the body");
_Static_assert(sizeof(struct hdr) == 49 * 4 + 8, "the header keeps its size");

/* A MAGIC_V2 record's relocation: import >= 0 or a target region (ELFLOAD_ABSOLUTE: target
 * itself). TYPE has SREL_BLX set for a branch the .elf had as BLX. */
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

#define RELOCS_SORTED 0x534F5254u
