/* SPDX-License-Identifier: MIT */
/* fw89_inflate (fw89/app.h) on lodepng's inflate, which the image already has for PNG cover art. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "lodepng.h"

#include <fw89/app.h>

#ifdef LODEPNG_COMPILE_ALLOCATORS
#define lodepng_free free
#else
/* The image's (services/mediad/src/thumbs.c). */
void lodepng_free(void *ptr);
#endif

long fw89_inflate(void *out, size_t out_len, const void *in, size_t in_len) {
	LodePNGDecompressSettings settings;
	unsigned char *buf = NULL;
	size_t len = 0;

	lodepng_decompress_settings_init(&settings);
	settings.max_output_size = out_len;
	unsigned err = lodepng_inflate(&buf, &len, in, in_len, &settings);
	if (!err && len > out_len)
		err = 1;
	if (!err)
		memcpy(out, buf, len);
	lodepng_free(buf);
	/* 83: lodepng's "memory allocation failed" */
	return err == 83 ? -ENOMEM : err ? -EINVAL : (long)len;
}
