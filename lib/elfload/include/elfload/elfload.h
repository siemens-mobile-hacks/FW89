/* SPDX-License-Identifier: MIT */
/*
 * lib/elfload: the phone's linker for FW89 modules (D111, sdk/guide.md). A module is a
 * relocatable ARM ELF (ET_REL) made by tools/sdk/fw89pkg.py; this places its sections into three
 * regions, resolves its imports by name through the caller and applies its relocations. POSIX
 * only, no I/O: the caller has the whole file in memory, allocates the regions and makes the code
 * read-only and the caches coherent afterwards.
 *
 *   ELFLOAD_CODE  .text and .rodata (everything allocated and not writable) and one 8-byte
 *                 veneer per import, "ldr pc, [pc, #-4]; .word address": every branch to an
 *                 import goes through its veneer, so the import may be anywhere and of either
 *                 instruction set, and relinking after a firmware update rewrites only veneer
 *                 words and the module's data pointers to imports (the patches below).
 *   ELFLOAD_HOT   .fw89.hot: code the caller may put in faster memory (D83)
 *   ELFLOAD_DATA  .data and .bss
 *
 * Supported relocations: R_ARM_NONE, ABS32, TARGET1, REL32, PC24, CALL, JUMP24, THM_CALL and
 * V4BX; BL and BLX are switched for the target's instruction set. Anything else is refused.
 * Addresses are 32-bit run addresses; the bytes go to the caller's buffers, which may be at
 * other addresses (host tests, a staging buffer for flash).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

enum { ELFLOAD_CODE, ELFLOAD_HOT, ELFLOAD_DATA, ELFLOAD_REGIONS };

#define ELFLOAD_MAX_SECTIONS 48
#define ELFLOAD_VENEER_SIZE  8

/* An import's provider and the structures (bit i: abi[i] of struct elfload_link) it passes. */
struct elfload_symbol {
	uint32_t addr;
	uint64_t structs;
};

/* Resolves NAME from PROVIDER ("core" or a library); 0 or a negative errno (-ENOENT if it isn't
 * exported). */
typedef int (*elfload_resolve_fn)(
        void *ctx, const char *name, const char *provider, struct elfload_symbol *out);

/* A word of the linked module that holds an import's address: ELFLOAD_PATCH_ABS (the import plus
 * ADDEND; an import's veneer word is one of these with addend 0) or ELFLOAD_PATCH_REL (the import
 * plus ADDEND minus the word's own run address). Relinking is these writes again. */
enum { ELFLOAD_PATCH_ABS, ELFLOAD_PATCH_REL };
typedef void (*elfload_patch_fn)(void *ctx, unsigned import, unsigned region, uint32_t offset,
        unsigned kind, int32_t addend);

/* A versioned SDK structure the firmware knows: the version it was built with and the oldest it
 * still accepts. */
struct elfload_abi {
	const char *name;
	uint16_t version, min;
};

struct elfload_link {
	uint32_t base[ELFLOAD_REGIONS]; /* run addresses */
	void *dst[ELFLOAD_REGIONS];     /* where the bytes go, size[] of struct elfload each */
	elfload_resolve_fn resolve;
	elfload_patch_fn patch; /* NULL if not wanted */
	void *ctx;
	const struct elfload_abi *abi;
	unsigned abi_count;
};

struct elfload {
	const uint8_t *elf;
	size_t len;
	const void *shdr;
	unsigned shnum;
	const void *sym;
	unsigned nsym;
	const char *strtab;
	size_t strtab_len;
	/* The module's records (pointers into the file): manifest "key=value\0" records, imports
	 * "name\0provider\0" pairs, exports "name\0" names. */
	const char *manifest, *imports, *exports;
	size_t manifest_len, imports_len, exports_len;
	unsigned nimports;
	uint32_t size[ELFLOAD_REGIONS], align[ELFLOAD_REGIONS];
	uint32_t veneers; /* offset of the first veneer in ELFLOAD_CODE */
	uint8_t region[ELFLOAD_MAX_SECTIONS];
	uint32_t offset[ELFLOAD_MAX_SECTIONS];
	char error[112];
};

/* Checks the file and lays out its regions (size[], align[]). 0 or -ENOEXEC (error[] says why);
 * the file must stay in place while the struct is used. */
int elfload_parse(struct elfload *m, const void *elf, size_t len);

/* The value of manifest record KEY (the INDEXth of that key, from 0), NUL-terminated in the file;
 * NULL if there is none. */
const char *elfload_manifest(const struct elfload *m, const char *key, unsigned index);

/* The INDEXth import's name and provider; -1 past the last. */
int elfload_import(const struct elfload *m, unsigned index, const char **name,
        const char **provider);

/* Copies the sections, writes the veneers and applies the relocations. 0, -ENOENT for an import
 * nobody provides, -EPROTO for a structure version the firmware doesn't accept, -ENOEXEC for a
 * relocation it can't apply, -ENOMEM if out of memory; error[] says which. */
int elfload_link(struct elfload *m, const struct elfload_link *link);

/* The run address of a global symbol the module defines (its Thumb bit set for Thumb code), 0 if
 * there is none. BASE as given to elfload_link. */
uint32_t elfload_lookup(
        const struct elfload *m, const uint32_t base[ELFLOAD_REGIONS], const char *name);

/* Checks the module's "requires=provider>=version" records: VERSION_OF gives a provider's version
 * ("core" too), NULL if there is no such provider. 0, -ENOENT for a missing provider, -EPROTO for
 * one older than required; error[] says which. */
int elfload_requires(struct elfload *m, const char *(*version_of)(void *ctx, const char *provider),
        void *ctx);

/* Compares two "N[.N[.N]]" versions as numbers: <0, 0, >0. */
int elfload_version_cmp(const char *a, const char *b);
