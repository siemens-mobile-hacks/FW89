/* SPDX-License-Identifier: MIT */
/* Stream an RGB565 screen to PNG. Each deflate output buffer becomes one IDAT. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <mediad/picture.h>
#include <miniz.h>

static void be32(uint8_t *p, uint32_t value) {
	for (int i = 3; i >= 0; i--, value >>= 8)
		p[i] = (uint8_t)value;
}

static bool write_all(int fd, const uint8_t *p, size_t n) {
	while (n) {
		ssize_t k = write(fd, p, n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return false;
		n -= (size_t)k;
		p += k;
	}
	return true;
}

static bool chunk(int fd, const char type[4], const uint8_t *data, unsigned n) {
	uint8_t head[8], tail[4];
	be32(head, n);
	memcpy(head + 4, type, 4);
	mz_ulong crc = mz_crc32(MZ_CRC32_INIT, head + 4, 4);
	if (n)
		crc = mz_crc32(crc, data, n);
	be32(tail, (uint32_t)crc);
	return write_all(fd, head, sizeof(head)) && write_all(fd, data, n) &&
	       write_all(fd, tail, sizeof(tail));
}

static mz_bool idat(const void *data, int len, void *ctx) {
	return chunk(*(int *)ctx, "IDAT", data, (unsigned)len);
}

int pic_write_png(int fd, const uint16_t *pixels, unsigned w, unsigned h) {
	if (!pixels || !w || !h || w > PIC_MAX_SIDE || h > PIC_MAX_SIDE)
		return -EINVAL;
	const uint8_t signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
	uint8_t header[13] = {[8] = 8, [9] = 2}; /* 8 bits per channel, RGB */
	be32(header, w);
	be32(header + 4, h);
	tdefl_compressor *z = malloc(sizeof(*z));
	uint8_t *row = malloc(1 + w * 3);
	int rc = -ENOMEM;
	if (!z || !row)
		goto done;
	rc = -EIO;
	if (!write_all(fd, signature, sizeof(signature)) ||
	        !chunk(fd, "IHDR", header, sizeof(header)) ||
	        tdefl_init(z, idat, &fd, TDEFL_WRITE_ZLIB_HEADER | TDEFL_GREEDY_PARSING_FLAG | 4) !=
	                TDEFL_STATUS_OKAY)
		goto done;
	row[0] = 0; /* no filter */
	for (unsigned y = 0; y < h; y++) {
		uint8_t *out = row + 1;
		for (unsigned x = 0; x < w; x++) {
			uint16_t px = *pixels++;
			unsigned r = px >> 11, g = (px >> 5) & 63, b = px & 31;
			*out++ = (r << 3) | (r >> 2);
			*out++ = (g << 2) | (g >> 4);
			*out++ = (b << 3) | (b >> 2);
		}
		if (tdefl_compress_buffer(z, row, 1 + w * 3, TDEFL_NO_FLUSH) != TDEFL_STATUS_OKAY)
			goto done;
	}
	if (tdefl_compress_buffer(z, NULL, 0, TDEFL_FINISH) == TDEFL_STATUS_DONE &&
	        chunk(fd, "IEND", NULL, 0))
		rc = 0;
done:
	free(row);
	free(z);
	return rc;
}
