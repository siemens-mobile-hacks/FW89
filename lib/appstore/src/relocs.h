/* SPDX-License-Identifier: MIT */
/*
 * A record's relocations (record.h, D131 "the record's relocations"): the places a move or a
 * relink must write again, as streams of sites. The addend stays in the relocated word.
 *
 * Positions run over the module's regions as if laid end to end: the code region (veneers
 * included) from 0, the hot region from up4(code_size), the data region from that plus
 * up4(hot_size).
 *
 *   block   := stream*                       (keys strictly increasing)
 *   stream  := ULEB key, ULEB count, ULEB len, len bytes of items holding count sites
 *   key     := 2 k + 1                       sites using import k (any region)
 *            | 2 (8 src + 2 tgt + pcrel)     sites in region src (0 code, 1 hot, 2 data) aimed
 *                                            at region tgt (3: an absolute address), PC-relative
 *                                            (REL32, PC24, CALL, JUMP24, THM_CALL) or not
 *   item    := ULEB (q << 2 | t)             a site 4 q bytes after the previous one (the first
 *                                            after 0); t: 0 ABS32, 1 CALL, 2 JUMP24
 *            | ULEB (q << 2 | 3), byte e [, ULEB bitmap]
 *                                            e & 3: added to the position; (e >> 2) & 7: the
 *                                            type (RT_*); e & 0x20: the .elf had a BLX there;
 *                                            e & 0x80: bitmap follows, bit i: another site of
 *                                            the same type 4 (i + 1) bytes after this one (at most
 *                                            32 bits). The last site is the next item's previous.
 *
 * Not kept: PC-relative ones inside a region (they hold when a region moves), absolute words
 * aimed at an absolute address (they never change), R_ARM_NONE and R_ARM_V4BX.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { RT_ABS32, RT_CALL, RT_JUMP24, RT_TARGET1, RT_REL32, RT_PC24, RT_THM_CALL, RT_COUNT };

#define RTGT_ABSOLUTE 3u
#define RKEY_IMPORT(k)             (2u * (uint32_t)(k) + 1u)
#define RKEY_OWN(src, tgt, pcrel)  (2u * (8u * (uint32_t)(src) + 2u * (uint32_t)(tgt) + (pcrel)))
#define RKEY_IS_IMPORT(key)        ((key) & 1u)
#define RKEY_K(key)                ((key) >> 1)
#define RKEY_SRC(key)              ((key) >> 4)
#define RKEY_TGT(key)              (((key) >> 2) & 3u)
#define RKEY_PCREL(key)            (((key) >> 1) & 1u)
#define RKEY_OWN_MAX               RKEY_OWN(2, 3, 1)

struct rsite {
	uint32_t key, pos;
	uint8_t type, blx;
};

/* The type of an R_ARM_* number, or -1 for one not kept (NONE, V4BX) or unknown. */
int rt_of_elf(unsigned r_arm);
unsigned rt_elf(unsigned type);
bool rt_pcrel(unsigned type);

/* Sorts SITES (key, then position) and encodes them: the bytes, written to OUT unless NULL. */
size_t relocs_encode(struct rsite *sites, size_t n, uint8_t *out);

struct rstream {
	uint32_t key, count, len;
	const uint8_t *items;
};

/* The stream at *P (before END), *P moved past it: 1, 0 at END, -EIO when damaged. */
int relocs_stream(const uint8_t **p, const uint8_t *end, struct rstream *st);

struct rcursor {
	const uint8_t *p, *end;
	const uint8_t *item;    /* where the current item starts */
	uint32_t item_prev;     /* the position before it */
	uint32_t pos;           /* the current site's */
	uint32_t bits, base;    /* bitmap sites still to come, after BASE */
	uint8_t type, blx;
};

void rcursor_init(struct rcursor *c, const struct rstream *st);
/* Restarts at an item boundary saved from c->item (as an offset in the stream) and c->item_prev. */
void rcursor_resume(struct rcursor *c, const struct rstream *st, uint32_t item_off, uint32_t prev);
/* The next site in c->pos, c->type, c->blx: 1, 0 after the last, -EIO when damaged. */
int rcursor_next(struct rcursor *c);

/* Where each region's positions start and end, for a module of these sizes (DATA_INIT: the data
 * image's stored length, which holds every relocated data word). */
void relocs_layout(uint32_t code_size, uint32_t hot_size, uint32_t data_init, uint32_t start[3],
        uint32_t end[3]);
/* The region holding [POS, POS + 4), or -1. */
int relocs_region(const uint32_t start[3], const uint32_t end[3], uint32_t pos);

/* Checks a whole block: keys in order, every stream's count and length, every site inside the
 * region its key names, the types its key allows, import indices below NIMPORTS. Counts the sites
 * each region's .rel section gets (NREL) and the PC-relative own sites (NCROSS). 0 or -EIO. */
int relocs_check(const uint8_t *block, uint32_t len, const uint32_t start[3], const uint32_t end[3],
        uint32_t nimports, uint32_t nrel[3], uint32_t *ncross);

/* --- Relocated words ---------------------------------------------------------------------- */

/* Moves a relocated word of TYPE by D: its target moved by D, or, PC-relative, its target by D
 * relative to its place. 0 or -ERANGE (a branch out of reach). */
int rword_shift(unsigned type, uint8_t *where, int32_t d);

/* The addend of an import's relocated word at run address P, linked to S (its Thumb bit set for
 * Thumb code) with its veneer at V: the one elfload_apply gives this word back with. 0 or -EIO. */
int rword_addend(unsigned type, const uint8_t *where, uint32_t P, uint32_t S, uint32_t V,
        int32_t *addend);

/* Where a PC-relative word at P leads, as a symbol for the addend rword_canonical gives: the
 * target's run address (Thumb bit set for Thumb code) and whether it is Thumb. */
uint32_t rword_target(unsigned type, const uint8_t *where, uint32_t P, bool *thumb);
int32_t rword_canonical(unsigned type);

/* The word a .elf has at a relocation of TYPE with ADDEND (WORD: the linked one, for the
 * instruction's other bits; BLX: the .elf had a BLX there). */
uint32_t rword_original(unsigned type, bool blx, uint32_t word, int32_t addend);
