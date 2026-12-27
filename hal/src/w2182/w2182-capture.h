/* SPDX-License-Identifier: MIT */
/*
 * The W2182's SDRAM and its camera path, in the stock's order (doc/hw/s75-camera.md). On
 * struct w2182_io, so that the host test (test/host/hal/test_w2182_capture.c) runs them on a
 * model of the chip.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "w2182-internal.h"

#define W2182_SDRAM_BASE 0x800000u
#define W2182_SRAM_BASE  0x100000u
/* A still's place: the room before it is what a JPEG of it starts in. */
#define W2182_STILL_BASE 0x81f000u
#define W2182_JPEG_BASE  W2182_SDRAM_BASE

/* 0x1350 (line banks) and 0x139C (output) status. */
#define W2182_BANK_DONE(n)   (2u << (n))
#define W2182_LAST_BANK(v)   (((v) >> 5) & 3u)
#define W2182_STATUS_IDLE    0x100u
#define W2182_BANK_ANY       0x200u
#define W2182_FRAME_COUNT(v) (((v) >> 11) & 31u)

/* Wrong words of W2182_CHECK_WORDS after a write and a read back, and the bits that differed. */
#define W2182_CHECK_WORDS 1024u
struct w2182_memory_check {
	unsigned int single; /* SDRAM, a word at a time */
	unsigned int burst;  /* SDRAM, in one burst as frames are read */
	unsigned int sram;   /* the chip's own SRAM, in one burst: the host bus alone */
	uint32_t rose, fell; /* SDRAM bits read 1 for 0, and 0 for 1 */
	uint32_t first;      /* offset of the first wrong SDRAM word */
	bool ready;          /* the chip reported each read's first word ready */
};

/* What a still left behind. */
struct w2182_still {
	uint32_t vip, out;   /* 0x1350 and 0x139C at the end */
	uint32_t vip_errors; /* 0x828: 1 overflow, 2 flush */
	uint32_t memory;     /* 0x1B8 */
	uint32_t marks;      /* a bit for each mark the frame did not cover */
	uint32_t us;         /* from the start to the end */
};

/* A finished JPEG. */
struct w2182_jpeg {
	uint32_t bytes;
	uint32_t in, out; /* 0x13E8 and 0x139C at the end */
	uint32_t us;
};

uint32_t w2182_read(const struct w2182_io *io, uint32_t reg);
void w2182_delay(const struct w2182_io *io, uint32_t us);
/* The SDRAM, once the system clock runs; -EIO if the chip does not report it ready. */
int w2182_memory_start(const struct w2182_io *io);
/* Into the state w2182_memory_start wakes it from; its contents are lost. */
void w2182_memory_stop(const struct w2182_io *io);
/* Prefetching reads for w2182_memory_read, on and off. */
void w2182_burst(const struct w2182_io *io, bool on);
void w2182_memory_read(const struct w2182_io *io, uint32_t address, uint32_t *out, unsigned int n);
/* Writes the test pattern (unless written before) and reads it back; work has
 * W2182_CHECK_WORDS words. */
void w2182_memory_check(
        const struct w2182_io *io, bool write, uint32_t *work, struct w2182_memory_check *out);

/* Ends a capture: waits until the frame under way is through. -ETIMEDOUT if it never is. */
int w2182_capture_stop(const struct w2182_io *io);
/*
 * The whole path set up and started. The viewfinder: 320x240 from the sensor's 640x480, frame after
 * frame into two banks. A still: one frame of w x h, with marks where its lines have to go.
 */
void w2182_view_start(const struct w2182_io *io);
void w2182_still_start(const struct w2182_io *io, unsigned int w, unsigned int h);
#define W2182_VIEW_BANK(n) (W2182_SDRAM_BASE + (n) * 320u * 240u * 3u / 2u)
/* Waits for the next whole viewfinder frame: -ECANCELED by abort, -ETIMEDOUT. The bank is safe to
 * read until the chip has finished the other one. */
int w2182_view_wait(const struct w2182_io *io, const volatile bool *abort, unsigned int *bank);
/* True when the chip has begun to write over bank since w2182_view_wait returned it. */
bool w2182_view_overwritten(const struct w2182_io *io, unsigned int bank);
/* Ends the viewfinder after a w2182_view_wait and gives the last whole frame, which then stays. */
int w2182_view_hold(const struct w2182_io *io, unsigned int *bank);
/*
 * Waits for the still. 0 only when the chip reported the frame and every mark is covered;
 * -ETIMEDOUT, -EIO, or -ECANCELED by abort.
 */
int w2182_still_wait(const struct w2182_io *io, unsigned int w, unsigned int h,
        const volatile bool *abort, struct w2182_still *out);
/*
 * The chip's encoder on the still of w x h that w2182_still_wait accepted, which the data
 * overwrite: they go to W2182_JPEG_BASE and end with the EOI marker. reciprocals are 256 / the
 * divisors in zigzag order, for luma and chroma. All three components use the standard's Huffman
 * tables for luma. -ETIMEDOUT, -EIO, or -ECANCELED by abort.
 */
int w2182_jpeg_encode(const struct w2182_io *io, unsigned int w, unsigned int h,
        const uint8_t reciprocals[128], const volatile bool *abort, struct w2182_jpeg *out);
/* Whether n bytes can be such data: EOI at the end and no other marker. */
bool w2182_jpeg_plausible(const uint8_t *data, uint32_t n);
