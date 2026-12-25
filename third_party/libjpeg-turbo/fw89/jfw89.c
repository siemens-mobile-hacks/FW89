/* SPDX-License-Identifier: MIT */
/*
 * FW89's part of libjpeg-turbo (fw89_jpeg.h): the error manager, the memory manager's system
 * hooks in place of upstream's jmemnobs.c, and the entry points of what this build leaves out
 * (12- and 16-bit samples, lossless JPEG, colour quantisation, the float IDCT), which end the
 * decode with an error instead of linking that code. jerror.c and its message table are left out
 * too: FW89 never prints libjpeg's messages.
 */
#ifdef __NuttX__
#include <malloc.h>
#endif
#include <stdlib.h>
#include <string.h>

#define JPEG_INTERNALS
#include "fw89_jpeg.h"
#include "jdct.h"
#include "jmemsys.h"

/* --- Errors -------------------------------------------------------------------------------- */

static void error_exit(j_common_ptr cinfo) {
#ifdef __NuttX__
	fw89_jpeg_longjmp_(((struct fw89_jpeg_err *)cinfo->err)->jump, 1);
#else
	longjmp(((struct fw89_jpeg_err *)cinfo->err)->jump, 1);
#endif
}

static void emit_message(j_common_ptr cinfo, int level) {
	if (level < 0)
		cinfo->err->num_warnings++;
}

static void output_message(j_common_ptr cinfo) {
	(void)cinfo;
}

static void format_message(j_common_ptr cinfo, char *buffer) {
	snprintf(buffer, JMSG_LENGTH_MAX, "JPEG error %d", cinfo->err->msg_code);
}

static void reset_error_mgr(j_common_ptr cinfo) {
	cinfo->err->num_warnings = 0;
	cinfo->err->msg_code = 0;
}

struct jpeg_error_mgr *fw89_jpeg_err(struct fw89_jpeg_err *e, size_t cap, size_t reserve) {
	memset(e, 0, sizeof(*e));
	e->pub.error_exit = error_exit;
	e->pub.emit_message = emit_message;
	e->pub.output_message = output_message;
	e->pub.format_message = format_message;
	e->pub.reset_error_mgr = reset_error_mgr;
	e->cap = cap;
	e->reserve = reserve;
	return &e->pub;
}

void fw89_jpeg_fail(j_common_ptr cinfo, int code) {
	cinfo->err->msg_code = code;
	error_exit(cinfo);
}

/* --- Memory ---------------------------------------------------------------------------------- */

static struct fw89_jpeg_err *err_of(j_common_ptr cinfo) {
	return (struct fw89_jpeg_err *)cinfo->err;
}

static void *get(j_common_ptr cinfo, size_t n) {
	struct fw89_jpeg_err *e = err_of(cinfo);
	if (e->cap && (n > e->cap || e->used > e->cap - n)) {
		e->over = true;
		return NULL;
	}
	void *p = e->alloc ? e->alloc(n) : malloc(n);
	if (p) {
		e->used += n;
		if (e->used > e->peak)
			e->peak = e->used;
	}
	return p;
}

static void put(j_common_ptr cinfo, void *p, size_t n) {
	struct fw89_jpeg_err *e = err_of(cinfo);
	if (e->free)
		e->free(p);
	else
		free(p);
	e->used -= n;
}

void *jpeg_get_small(j_common_ptr cinfo, size_t sizeofobject) {
	return get(cinfo, sizeofobject);
}

void jpeg_free_small(j_common_ptr cinfo, void *object, size_t sizeofobject) {
	put(cinfo, object, sizeofobject);
}

void *jpeg_get_large(j_common_ptr cinfo, size_t sizeofobject) {
	return get(cinfo, sizeofobject);
}

void jpeg_free_large(j_common_ptr cinfo, void *object, size_t sizeofobject) {
	put(cinfo, object, sizeofobject);
}

/* The whole-image buffers (a progressive JPEG's coefficients) all in memory or not at all: under
   the cap, and only while the heap could take them with the reserve to spare. */
size_t jpeg_mem_available(j_common_ptr cinfo, size_t min_bytes_needed, size_t max_bytes_needed,
        size_t already_allocated) {
	struct fw89_jpeg_err *e = err_of(cinfo);
	(void)min_bytes_needed;
	(void)already_allocated;
	if (e->cap && (max_bytes_needed > e->cap || e->used > e->cap - max_bytes_needed))
		return 0;
	if (max_bytes_needed > (size_t)-1 - e->reserve)
		return 0;
#ifdef __NuttX__
	/* The reserve need not be one block (as pic_room). */
	struct mallinfo m = mallinfo();
	e->low = m.fordblks < max_bytes_needed + e->reserve || m.mxordblk < max_bytes_needed;
#else
	void *probe = malloc(max_bytes_needed + e->reserve);
	free(probe);
	e->low = !probe;
#endif
	return e->low ? 0 : max_bytes_needed;
}

void jpeg_open_backing_store(j_common_ptr cinfo, backing_store_ptr info, long total_bytes_needed) {
	(void)info;
	(void)total_bytes_needed;
	err_of(cinfo)->over = true;
	fw89_jpeg_fail(cinfo, JERR_NO_BACKING_STORE);
}

long jpeg_mem_init(j_common_ptr cinfo) {
	(void)cinfo;
	return 0;
}

void jpeg_mem_term(j_common_ptr cinfo) {
	(void)cinfo;
}

/* --- Left out -------------------------------------------------------------------------------- */

static void precision(j_decompress_ptr cinfo) {
	cinfo->err->msg_parm.i[0] = cinfo->data_precision;
	fw89_jpeg_fail((j_common_ptr)cinfo, JERR_BAD_PRECISION);
}

static void omitted(j_decompress_ptr cinfo) {
	fw89_jpeg_fail((j_common_ptr)cinfo, JERR_NOT_COMPILED);
}

#define PRECISION(name)                 \
	void name(j_decompress_ptr cinfo) { \
		precision(cinfo);               \
	}
#define PRECISION_B(name)                                         \
	void name(j_decompress_ptr cinfo, boolean need_full_buffer) { \
		(void)need_full_buffer;                                   \
		precision(cinfo);                                         \
	}
#define OMITTED(name)                   \
	void name(j_decompress_ptr cinfo) { \
		omitted(cinfo);                 \
	}

PRECISION(j12init_1pass_quantizer)
PRECISION(j12init_2pass_quantizer)
PRECISION(j12init_color_deconverter)
PRECISION_B(j12init_d_coef_controller)
PRECISION_B(j12init_d_diff_controller)
PRECISION_B(j12init_d_main_controller)
PRECISION_B(j12init_d_post_controller)
PRECISION(j12init_inverse_dct)
PRECISION(j12init_lossless_decompressor)
PRECISION(j12init_merged_upsampler)
PRECISION(j12init_upsampler)
PRECISION(j16init_color_deconverter)
PRECISION_B(j16init_d_diff_controller)
PRECISION_B(j16init_d_main_controller)
PRECISION_B(j16init_d_post_controller)
PRECISION(j16init_lossless_decompressor)
PRECISION(j16init_upsampler)
OMITTED(jinit_1pass_quantizer)
OMITTED(jinit_2pass_quantizer)
OMITTED(jinit_lhuff_decoder)
OMITTED(jinit_lossless_decompressor)

void jinit_d_diff_controller(j_decompress_ptr cinfo, boolean need_full_buffer) {
	(void)need_full_buffer;
	omitted(cinfo);
}

void jpeg_idct_float(j_decompress_ptr cinfo, jpeg_component_info *compptr, JCOEFPTR coef_block,
        JSAMPARRAY output_buf, JDIMENSION output_col) {
	(void)compptr;
	(void)coef_block;
	(void)output_buf;
	(void)output_col;
	omitted(cinfo);
}

void fw89_jpeg_plain_chroma(j_decompress_ptr cinfo) {
	cinfo->master->plain_chroma = TRUE;
}
