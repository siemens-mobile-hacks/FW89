/* SPDX-License-Identifier: MIT */
/*
 * Pictures other than covers (the idle screen's wallpaper): the cover decoders of
 * services/mediad (libjpeg-turbo, lodepng; doc/mediad.md) fitting a JPEG or PNG file to a rectangle.
 * Runs on the caller's thread; the memory it takes is counted with mediad's (mediad_mem_stats).
 */
#ifndef FW89_MEDIAD_IMAGE_H
#define FW89_MEDIAD_IMAGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Limits: a PNG is decoded whole (4 bytes a pixel at most), a JPEG streams after the decoder's
   own 1/2..1/8 scaling. */
#define MDI_PNG_MAX_PIXELS  (800u * 800u)
#define MDI_JPEG_MAX_PIXELS (2048u * 2048u)
#define MDI_MAX_INPUT       (4u * 1024u * 1024u)

/*
 * Decodes the picture at path and scales it to cover w x h: centre-cropped to that aspect,
 * area-averaged down (nearest up for a smaller picture), RGB565 little endian into out (w * h
 * pixels), upright by a JPEG's Exif orientation. bg (0xRRGGBB) is under transparent pixels.
 * A baseline JPEG or a PNG within the limits goes through the cover-art decoders; the rest
 * (progressive JPEG, larger PNG, GIF, WebP, BMP, ...) through mediad/picture.h's. Returns 0 or a negative MDT_ERR_* (mediad/thumbs.h): MISSING
 * for no file, DECODE for no picture it can decode, TOO_BIG past mediad/picture.h's limits.
 */
int mdi_fit_file(const char *path, uint16_t w, uint16_t h, uint32_t bg, uint16_t *out);

#ifdef __cplusplus
}
#endif

#endif
