/* SPDX-License-Identifier: MIT */
/*
 * FW89's glue for libjpeg-turbo (PROVENANCE): an error manager that returns through longjmp and
 * never prints, and the memory manager's hooks (jmemsys.h), which take the heap through the
 * error manager's allocator, count it and hold a decode to a cap.
 *
 *   struct fw89_jpeg_err e;
 *   struct jpeg_decompress_struct ci;
 *   ci.err = fw89_jpeg_err(&e, cap, reserve);
 *   if (fw89_jpeg_setjmp(&e)) { jpeg_destroy_decompress(&ci); ...e.pub.msg_code... }
 *   jpeg_create_decompress(&ci);
 *
 * fw89_jpeg_setjmp is setjmp, and on the phone jfw89jmp.S's (FW89's NuttX has no setjmp.h, and
 * GCC's __builtin_longjmp doesn't interwork between libjpeg's ARM code and Thumb callers). A
 * local changed between it and the error is not to be trusted after it (volatile, or kept in a
 * struct on the heap).
 *
 * Warnings (corrupt data that the decoder gets past, a file that ends early) only count in
 * e.pub.num_warnings.
 */
#ifndef FW89_JPEG_H
#define FW89_JPEG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#ifndef __NuttX__
#include <setjmp.h>
#endif

#include "jpeglib.h"
#include "jerror.h"

struct fw89_jpeg_err {
	struct jpeg_error_mgr pub; /* first: libjpeg's cinfo->err */
#ifdef __NuttX__
	unsigned long jump[10]; /* r4-r11, sp, lr */
#else
	jmp_buf jump;
#endif
	size_t used, peak; /* the decode's heap in bytes, now and at its peak */
	size_t cap;        /* at most this much in all; 0: no cap */
	size_t reserve;    /* the coefficient buffer must leave this much of the heap free */
	bool over;         /* the decode needed more than the cap or the free heap: too large */
	bool low;          /* with over: the free heap alone was the reason, for now */
	/* The allocator (NULL: malloc and free). */
	void *(*alloc)(size_t n);
	void (*free)(void *p);
};

struct jpeg_error_mgr *fw89_jpeg_err(struct fw89_jpeg_err *e, size_t cap, size_t reserve);

/* 0, then 1 when the decode has ended with an error (e->pub.msg_code). */
#ifdef __NuttX__
int fw89_jpeg_setjmp_(unsigned long *jump) __attribute__((returns_twice));
_Noreturn void fw89_jpeg_longjmp_(unsigned long *jump, int value);
#define fw89_jpeg_setjmp(e) fw89_jpeg_setjmp_((e)->jump)
#else
#define fw89_jpeg_setjmp(e) setjmp((e)->jump)
#endif

/* After jpeg_read_header, for a decode at a reduced scale: subsampled chroma is decoded at the
   output's scale and doubled, as at full size, instead of at twice that scale. Faster, with the
   colours at half the copy's resolution. */
void fw89_jpeg_plain_chroma(j_decompress_ptr cinfo);

/* Ends the decode from a callback (a source manager's): longjmps with msg_code code. */
void fw89_jpeg_fail(j_common_ptr cinfo, int code);

#endif
