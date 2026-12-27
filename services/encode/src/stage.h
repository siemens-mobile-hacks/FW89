/* SPDX-License-Identifier: MIT */
/*
 * A picture's way out. The ARM926 takes a line into its cache on a read only, and a byte stored to
 * memory that isn't there costs as much as a whole line (doc/hardware-profiling.md). So bytes are
 * stored in a small stage that the cache holds, and move from there to the piece in bulk.
 */
#pragma once

#include <string.h>
#include <encode/encode.h>

#define STAGE 512u

struct stage {
	enc_write_fn write;
	void *ctx;
	int error;
	unsigned used;  /* in stage */
	unsigned piled; /* in piece */
	/* Room for a STAGE and what is stored between two calls of stage_drain. */
	_Alignas(ENC_ALIGN) uint8_t stage[STAGE + 1280];
	_Alignas(ENC_ALIGN) uint8_t piece[ENC_PIECE];
};

_Static_assert(ENC_PIECE % STAGE == 0 && STAGE % ENC_SECTOR == 0, "pieces are whole stages");

/* n bytes at p into the cache, for the stores to come. */
static inline void fetch(const void *p, size_t n) {
	const volatile uint8_t *at = p;
	for (size_t i = 0; i < n; i += 32)
		(void)at[i];
	(void)at[n - 1];
}

static inline void stage_send(struct stage *s) {
	if (s->piled && !s->error)
		s->error = s->write(s->ctx, s->piece, s->piled);
	s->piled = 0;
}

/* Whole pieces only, so that every write starts on a sector of the file. */
static inline void stage_drain(struct stage *s) {
	const uint8_t *from = s->stage;
	if (s->used < STAGE)
		return;
	for (; s->used >= STAGE; s->used -= STAGE, from += STAGE) {
		memcpy(s->piece + s->piled, from, STAGE);
		s->piled += STAGE;
		if (s->piled == ENC_PIECE)
			stage_send(s);
	}
	memcpy(s->stage, from, s->used);
}

/* The last piece. Returns the first error of write. */
static inline int stage_end(struct stage *s) {
	stage_drain(s);
	memcpy(s->piece + s->piled, s->stage, s->used);
	s->piled += s->used;
	s->used = 0;
	stage_send(s);
	return s->error;
}
