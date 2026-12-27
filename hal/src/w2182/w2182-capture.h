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

/* What a capture left behind. */
struct w2182_still {
	uint32_t vip, out;   /* 0x1350 and 0x139C at the end */
	uint32_t vip_errors; /* 0x828: 1 overflow, 2 flush */
	uint32_t memory;     /* 0x1B8 */
	uint32_t marks;      /* a still: a bit for each mark the frame did not cover */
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

/* How many of W2182_CHECK_WORDS at address differ between one burst and a word at a time. */
unsigned int w2182_memory_differs(const struct w2182_io *io, uint32_t address, uint32_t *work);

/*
 * A viewfinder's frame looked over for the log. Lone bytes stand out from both neighbours, which
 * agree: noise of the sensor has them anywhere, a fault on a bus or in the memory prefers some
 * places of the 16 bytes that the memory moves at once.
 */
struct w2182_view_check {
	uint32_t changed;    /* words that a second reading gave differently */
	uint32_t lone[3];    /* in Y, Cb and Cr */
	uint32_t places[16]; /* the lone bytes by their address */
};
/* work has W2182_CHECK_WORDS words. */
void w2182_view_check(const struct w2182_io *io, uint32_t *work, struct w2182_view_check *out);

/* Ends a capture: waits until the frame under way is through. -ETIMEDOUT if it never is. */
int w2182_capture_stop(const struct w2182_io *io);
/*
 * The whole path set up and started for one frame. The viewfinder: 320x240 from the sensor's
 * 640x480. A still: w x h, with marks where its lines have to go.
 */
void w2182_view_start(const struct w2182_io *io);
/* The next one after a viewfinder's frame that came whole, without the reset's waits. */
void w2182_view_again(const struct w2182_io *io);
void w2182_still_start(const struct w2182_io *io, unsigned int w, unsigned int h);
#define W2182_VIEW_BASE W2182_SDRAM_BASE
/* Waits for the viewfinder's frame and stops the capture: -ECANCELED by abort, -ETIMEDOUT. */
int w2182_view_wait(
        const struct w2182_io *io, const volatile bool *abort, struct w2182_still *out);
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
/* What a check of such data found. */
struct w2182_jpeg_check {
	uint32_t blocks, wanted; /* decoded one after the other, and those of the whole picture */
	uint32_t end;            /* the byte after the last of them, where the EOI marker belongs */
	uint32_t stuffed;        /* FF00 pairs */
	uint32_t markers;        /* others before the end, the first one's place and code */
	uint32_t marker_at;
	uint8_t marker;
};
/* Read past the counted length, in case the count was short. */
#define W2182_JPEG_MARGIN 64u
/*
 * Decodes the n bytes' Huffman codes: 0 when they give every block of w x h in 4:2:0 and no more
 * than a fill, a marker and the margin follow; -EBADMSG when they don't; -ENOMEM.
 */
int w2182_jpeg_check(const uint8_t *data, uint32_t n, unsigned int w, unsigned int h,
        struct w2182_jpeg_check *out);
