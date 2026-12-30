/* SPDX-License-Identifier: MIT */
#ifndef FW89_JAVA_JPEG_H
#define FW89_JAVA_JPEG_H

#include <stddef.h>
#include <stdint.h>

/* JPEG for Image.createImage (libjpeg-turbo: baseline, progressive, arithmetic; not CMYK). With
   out NULL, only the size: *w and *h. Otherwise out holds w * h ARGB pixels (opaque), row by row.
   If set, sample records free memory while the decoder holds its buffers.
   0, or -1 when the data is not a JPEG it can decode or the size differs from w and h. */
int java_jpeg_decode(const uint8_t *data, size_t len, uint32_t *out, int *w, int *h,
        void (*sample)(void));

#endif
