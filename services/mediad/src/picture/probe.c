/* SPDX-License-Identifier: MIT */
/* What a picture file is: its format, size and kind, from its signature and headers. */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pic.h"

static bool ext_is(const char *name, const char *ext) {
	const char *dot = name ? strrchr(name, '.') : NULL;
	return dot && !strcasecmp(dot + 1, ext);
}

/* --- JPEG: the frame header (SOFn) gives the size and the kind, APP1's Exif the orientation and
   the thumbnail --- */

struct tiff {
	const uint8_t *d;
	uint32_t n;
	bool le;
};

static uint32_t t16(const struct tiff *t, uint32_t at) {
	return t->le ? pic_le16(t->d + at) : pic_be16(t->d + at);
}

static uint32_t t32(const struct tiff *t, uint32_t at) {
	return t->le ? pic_le32(t->d + at) : pic_be32(t->d + at);
}

/* The value of a short or long entry of the IFD at ifd, or -1. */
static int64_t ifd_value(const struct tiff *t, uint32_t ifd, uint16_t tag) {
	if (ifd > t->n || t->n - ifd < 2)
		return -1;
	uint32_t count = t16(t, ifd);
	for (uint32_t i = 0; i < count; i++) {
		uint32_t e = ifd + 2 + i * 12;
		if (e > t->n || t->n - e < 12)
			return -1;
		if (t16(t, e) == tag)
			return t16(t, e + 2) == 3 ? (int64_t)t16(t, e + 8) : (int64_t)t32(t, e + 8);
	}
	return -1;
}

/* d: APP1's n bytes, at off in the file. */
static void exif(
        const uint8_t *d, uint32_t n, uint64_t off, struct pic_info *info, struct pic_extra *ex) {
	if (n < 16 || memcmp(d, "Exif\0\0", 6))
		return;
	struct tiff t = {d + 6, n - 6, d[6] == 'I'};
	if ((t.le && memcmp(t.d, "II*\0", 4)) || (!t.le && memcmp(t.d, "MM\0*", 4)))
		return;
	uint32_t ifd0 = t32(&t, 4);
	int64_t v = ifd_value(&t, ifd0, 0x0112);
	if (v >= 0) {
		static const uint8_t turns[9] = {0, 0, 0, 2, 0, 0, 1, 0, 3};
		info->turns = v < 9 ? turns[v] : 0;
	}
	if (ifd0 > t.n || t.n - ifd0 < 6 || t16(&t, ifd0) > (t.n - ifd0 - 6) / 12)
		return;
	uint32_t ifd1 = t32(&t, ifd0 + 2 + t16(&t, ifd0) * 12u);
	if (!ifd1)
		return;
	int64_t at = ifd_value(&t, ifd1, 0x0201), len = ifd_value(&t, ifd1, 0x0202);
	if (at > 0 && len > 2 && at + len <= t.n && t.d[at] == 0xFF && t.d[at + 1] == 0xD8) {
		ex->thumb_off = (uint32_t)(off + 6 + (uint64_t)at);
		ex->thumb_len = (uint32_t)len;
	}
}

static int probe_jpeg(struct pic_src *s, struct pic_info *info, struct pic_extra *ex) {
	uint8_t seg[6];
	bool exif_seen = false;
	info->format = PIC_JPEG;
	psrc_seek(s, 2);
	for (;;) {
		int c = psrc_byte(s);
		if (c != 0xFF)
			return -EBADMSG;
		while ((c = psrc_byte(s)) == 0xFF)
			;
		if (c < 0 || c == 0xD9 || c == 0xDA)
			return -EBADMSG;
		if (c == 0xD8 || c == 0x01 || (c >= 0xD0 && c <= 0xD7))
			continue;
		uint8_t lb[2];
		if (psrc_read(s, lb, 2) != 2 || pic_be16(lb) < 2)
			return -EBADMSG;
		uint32_t len = pic_be16(lb) - 2u;
		if (c >= 0xC0 && c <= 0xCF && c != 0xC4 && c != 0xC8 && c != 0xCC) {
			if (len < 6 || psrc_read(s, seg, 6) != 6)
				return -EBADMSG;
			info->h = pic_be16(seg + 1);
			info->w = pic_be16(seg + 3);
			/* libjpeg-turbo as FW89 builds it: 8-bit sequential or progressive, Huffman or
			   arithmetic; no lossless (SOF3, 11) or hierarchical (SOF5-7, 13-15). */
			if (c == 0xC2 || c == 0xCA)
				info->flags |= PIC_F_PROGRESSIVE;
			else if (c != 0xC0 && c != 0xC1 && c != 0xC9)
				info->flags |= PIC_F_UNSUPPORTED;
			if (seg[0] != 8 || (seg[5] != 1 && seg[5] != 3 && seg[5] != 4))
				info->flags |= PIC_F_UNSUPPORTED;
			return info->w && info->h ? 0 : -EBADMSG;
		}
		if (c == 0xE1 && len >= 14 && !exif_seen) {
			/* Exif: the first APP1 that is, read whole (64 KiB at most). */
			uint64_t off = psrc_tell(s);
			uint8_t *d = malloc(len);
			if (d && psrc_read(s, d, len) == len) {
				exif_seen = !memcmp(d, "Exif\0\0", 6);
				exif(d, len, off, info, ex);
				len = 0;
			} else if (!psrc_seek(s, off)) {
				free(d);
				return -EBADMSG;
			}
			free(d);
		}
		if (!psrc_skip(s, len))
			return -EBADMSG;
	}
}

/* --- PNG: IHDR, and a tRNS before the image data ------------------------------------------------
 */

static int probe_png(struct pic_src *s, struct pic_info *info) {
	uint8_t h[33];
	info->format = PIC_PNG;
	if (psrc_read(s, h, 33) != 33 || pic_be32(h + 8) != 13 || memcmp(h + 12, "IHDR", 4))
		return -EBADMSG;
	info->w = pic_be32(h + 16);
	info->h = pic_be32(h + 20);
	if (h[25] == 4 || h[25] == 6)
		info->flags |= PIC_F_ALPHA;
	if (h[28])
		info->flags |= PIC_F_INTERLACED;
	for (int i = 0; i < 64; i++) {
		uint8_t c[8];
		if (psrc_read(s, c, 8) != 8 || !memcmp(c + 4, "IDAT", 4))
			break;
		if (!memcmp(c + 4, "tRNS", 4))
			info->flags |= PIC_F_ALPHA;
		if (!psrc_skip(s, (uint64_t)pic_be32(c) + 4))
			break;
	}
	return info->w && info->h ? 0 : -EBADMSG;
}

/* --- GIF: the screen's size; the frames counted through the blocks, to the file's end -------- */

static bool skip_blocks(struct pic_src *s) {
	int n;
	while ((n = psrc_byte(s)) > 0)
		if (!psrc_skip(s, (uint64_t)n))
			return false;
	return n == 0;
}

static int probe_gif(struct pic_src *s, struct pic_info *info) {
	const bool still = s->o && (s->o->flags & PIC_OPEN_STILL);
	uint8_t h[13];
	info->format = PIC_GIF;
	if (psrc_read(s, h, 13) != 13)
		return -EBADMSG;
	info->w = pic_le16(h + 6);
	info->h = pic_le16(h + 8);
	if (h[10] & 0x80)
		psrc_skip(s, 3u * (2u << (h[10] & 7)));
	unsigned frames = 0;
	s->looking = true;
	for (;;) {
		int c = psrc_byte(s);
		if (c == 0x21) {
			int label = psrc_byte(s);
			if (label == 0xF9) {
				uint8_t gce[5];
				if (psrc_read(s, gce, 5) != 5)
					break;
				if (gce[1] & 1)
					info->flags |= PIC_F_ALPHA;
				if (gce[0] != 4 && !psrc_skip(s, gce[0] > 4 ? gce[0] - 4u : 0))
					break;
			}
			if (label < 0 || !skip_blocks(s))
				break;
		} else if (c == 0x2C) {
			uint8_t d[9];
			if (psrc_read(s, d, 9) != 9)
				break;
			if (!frames && (d[8] & 0x40))
				info->flags |= PIC_F_INTERLACED;
			if (still) {
				frames = 1;
				break;
			}
			if (d[8] & 0x80)
				psrc_skip(s, 3u * (2u << (d[8] & 7)));
			if (psrc_byte(s) < 0 || !skip_blocks(s))
				break;
			if (frames < 0xFFFF)
				frames++;
		} else {
			break;
		}
	}
	s->looking = false;
	info->frames = (uint16_t)(frames ? frames : 1);
	if (frames > 1)
		info->flags |= PIC_F_ANIMATED;
	return frames && info->w && info->h ? 0 : -EBADMSG;
}

/* --- WebP: the first chunk, and an extended file's chunks for animation and lossless --------- */

static int probe_webp(struct pic_src *s, struct pic_info *info) {
	uint8_t c[8], d[10];
	info->format = PIC_WEBP;
	psrc_seek(s, 12);
	if (psrc_read(s, c, 8) != 8)
		return -EBADMSG;
	uint32_t len = pic_le32(c + 4);
	if (!memcmp(c, "VP8 ", 4)) {
		if (len < 10 || psrc_read(s, d, 10) != 10 || memcmp(d + 3, "\x9d\x01\x2a", 3))
			return -EBADMSG;
		info->w = pic_le16(d + 6) & 0x3FFFu;
		info->h = pic_le16(d + 8) & 0x3FFFu;
	} else if (!memcmp(c, "VP8L", 4)) {
		if (len < 5 || psrc_read(s, d, 5) != 5 || d[0] != 0x2F)
			return -EBADMSG;
		uint32_t b = pic_le32(d + 1);
		info->w = (b & 0x3FFFu) + 1;
		info->h = (b >> 14 & 0x3FFFu) + 1;
		info->flags |= PIC_F_LOSSLESS | (b >> 28 & 1 ? PIC_F_ALPHA : 0);
	} else if (!memcmp(c, "VP8X", 4)) {
		if (len < 10 || psrc_read(s, d, 10) != 10)
			return -EBADMSG;
		info->w = (d[4] | d[5] << 8 | (uint32_t)d[6] << 16) + 1;
		info->h = (d[7] | d[8] << 8 | (uint32_t)d[9] << 16) + 1;
		if (d[0] & 0x10)
			info->flags |= PIC_F_ALPHA;
		if (d[0] & 0x02)
			info->flags |= PIC_F_ANIMATED | PIC_F_UNSUPPORTED;
		uint64_t at = 12 + 8 + (((uint64_t)len + 1) & ~(uint64_t)1);
		for (int i = 0; i < 16 && psrc_seek(s, at) && psrc_read(s, c, 8) == 8; i++) {
			if (!memcmp(c, "VP8L", 4))
				info->flags |= PIC_F_LOSSLESS;
			if (!memcmp(c, "ANIM", 4) || !memcmp(c, "ANMF", 4))
				info->flags |= PIC_F_ANIMATED | PIC_F_UNSUPPORTED;
			at += 8 + (((uint64_t)pic_le32(c + 4) + 1) & ~(uint64_t)1);
		}
	} else {
		return -EBADMSG;
	}
	return info->w && info->h ? 0 : -EBADMSG;
}

/* --- BMP ------------------------------------------------------------------------------------- */

static int probe_bmp(struct pic_src *s, struct pic_info *info) {
	uint8_t h[54];
	info->format = PIC_BMP;
	size_t n = psrc_read(s, h, sizeof(h));
	if (n < 26)
		return -EBADMSG;
	uint32_t hs = pic_le32(h + 14);
	if (hs == 12) {
		info->w = pic_le16(h + 18);
		info->h = pic_le16(h + 20);
		return info->w && info->h ? 0 : -EBADMSG;
	}
	if (hs < 40 || n < 54)
		return -EBADMSG;
	int32_t w = (int32_t)pic_le32(h + 18), hh = (int32_t)pic_le32(h + 22);
	if (w <= 0 || hh == 0 || hh == INT32_MIN)
		return -EBADMSG;
	info->w = (uint32_t)w;
	info->h = (uint32_t)(hh < 0 ? -hh : hh);
	uint16_t bpp = pic_le16(h + 28);
	uint32_t comp = pic_le32(h + 30);
	if (bpp == 32)
		info->flags |= PIC_F_ALPHA;
	if (comp != 0 && comp != 3 && comp != 6)
		info->flags |= PIC_F_UNSUPPORTED;
	return 0;
}

/* --- WBMP (type 0): no signature, so the size must match exactly ------------------------------ */

static bool uintvar(struct pic_src *s, uint32_t *v) {
	*v = 0;
	for (int i = 0; i < 4; i++) {
		int c = psrc_byte(s);
		if (c < 0)
			return false;
		*v = *v << 7 | (uint32_t)(c & 0x7F);
		if (!(c & 0x80))
			return true;
	}
	return false;
}

static int probe_wbmp(struct pic_src *s, struct pic_info *info) {
	psrc_seek(s, 2);
	if (!uintvar(s, &info->w) || !uintvar(s, &info->h) || !info->w || !info->h ||
	        info->w > PIC_MAX_SIDE || info->h > PIC_MAX_SIDE)
		return -EINVAL;
	if (psrc_tell(s) + (uint64_t)(info->w + 7) / 8 * info->h != s->size)
		return -EINVAL;
	info->format = PIC_WBMP;
	return 0;
}

/* --- TGA: no signature either; the header must hold together, and the name or the TGA 2.0
       footer must say so ------------------------------------------------------------------------
 */

static int probe_tga(struct pic_src *s, const char *name, struct pic_info *info) {
	uint8_t h[18], foot[18];
	if (psrc_read(s, h, 18) != 18)
		return -EINVAL;
	uint8_t type = h[2] & ~8u, bpp = h[16];
	bool cmap = h[1] == 1;
	if (h[1] > 1 || type < 1 || type > 3 || (type == 1) != cmap)
		return -EINVAL;
	if (cmap && h[7] != 15 && h[7] != 16 && h[7] != 24 && h[7] != 32)
		return -EINVAL;
	if (type == 1       ? bpp != 8 && bpp != 16
	        : type == 3 ? bpp != 8 && bpp != 16
	                    : bpp != 15 && bpp != 16 && bpp != 24 && bpp != 32)
		return -EINVAL;
	bool named = ext_is(name, "tga") || ext_is(name, "tpic");
	if (!named && (s->size < 44 || !psrc_seek(s, s->size - 18) || psrc_read(s, foot, 18) != 18 ||
	                      memcmp(foot, "TRUEVISION-XFILE.", 18)))
		return -EINVAL;
	info->format = PIC_TGA;
	info->w = pic_le16(h + 12);
	info->h = pic_le16(h + 14);
	if (bpp == 32 || (h[17] & 15))
		info->flags |= PIC_F_ALPHA;
	return info->w && info->h ? 0 : -EBADMSG;
}

/* --- PNM: P5 and P6 (binary grey and RGB); P1-P4 are found but not decoded ----------------------
 */

static bool pnm_number(struct pic_src *s, uint32_t *v) {
	int c = psrc_byte(s);
	for (;;) {
		while (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f')
			c = psrc_byte(s);
		if (c != '#')
			break;
		while (c >= 0 && c != '\n' && c != '\r')
			c = psrc_byte(s);
	}
	if (c < '0' || c > '9')
		return false;
	*v = 0;
	while (c >= '0' && c <= '9') {
		if (*v > 100000000)
			return false;
		*v = *v * 10 + (uint32_t)(c - '0');
		c = psrc_byte(s);
	}
	return true;
}

static int probe_pnm(struct pic_src *s, struct pic_info *info, char kind) {
	uint32_t maxval = 1;
	psrc_seek(s, 2);
	if (!pnm_number(s, &info->w) || !pnm_number(s, &info->h) ||
	        (kind != '1' && kind != '4' && !pnm_number(s, &maxval)) || !maxval || maxval > 65535)
		return -EINVAL;
	info->format = PIC_PNM;
	if (kind != '5' && kind != '6')
		info->flags |= PIC_F_UNSUPPORTED;
	return info->w && info->h ? 0 : -EBADMSG;
}

/* --- ICO and CUR: the largest entry, then a PNG's IHDR or a DIB's header ---------------------- */

static int probe_ico(struct pic_src *s, struct pic_info *info, struct pic_extra *ex) {
	uint8_t h[6], e[16], best[16] = {0};
	uint32_t best_px = 0;
	if (psrc_read(s, h, 6) != 6)
		return -EBADMSG;
	unsigned n = pic_le16(h + 4);
	if (!n)
		return -EINVAL;
	for (unsigned i = 0; i < n && i < 256; i++) {
		if (psrc_read(s, e, 16) != 16)
			return -EBADMSG;
		uint32_t w = e[0] ? e[0] : 256, hh = e[1] ? e[1] : 256, px = w * hh;
		uint32_t size = pic_le32(e + 8), off = pic_le32(e + 12);
		if (!size || off < 6 || off > s->size || size > s->size - off)
			continue;
		if (px > best_px || (px == best_px && pic_le16(e + 6) > pic_le16(best + 6))) {
			best_px = px;
			memcpy(best, e, 16);
		}
	}
	if (!best_px)
		return -EBADMSG;
	info->format = PIC_ICO;
	ex->ico_size = pic_le32(best + 8);
	ex->ico_off = pic_le32(best + 12);
	uint8_t d[40];
	if (ex->ico_size < 40 || !psrc_seek(s, ex->ico_off) || psrc_read(s, d, 40) != 40)
		return -EBADMSG;
	if (!memcmp(d, "\x89PNG\r\n\x1a\n", 8)) {
		ex->ico_png = true;
		info->w = pic_be32(d + 16);
		info->h = pic_be32(d + 20);
		info->flags |= PIC_F_ALPHA | (d[28] ? PIC_F_INTERLACED : 0);
	} else {
		int32_t w = (int32_t)pic_le32(d + 4), hh = (int32_t)pic_le32(d + 8);
		if (pic_le32(d) < 40 || w <= 0 || hh <= 0 || hh % 2)
			return -EBADMSG;
		info->w = (uint32_t)w;
		info->h = (uint32_t)hh / 2;
		ex->ico_bpp = pic_le16(d + 14);
		if (ex->ico_bpp == 32)
			info->flags |= PIC_F_ALPHA;
		if (pic_le32(d + 16) != 0)
			info->flags |= PIC_F_UNSUPPORTED;
	}
	return info->w && info->h ? 0 : -EBADMSG;
}

int pic_probe_src(
        struct pic_src *s, const char *name, struct pic_info *info, struct pic_extra *ex) {
	uint8_t m[16] = {0};
	memset(info, 0, sizeof(*info));
	memset(ex, 0, sizeof(*ex));
	info->frames = 1;
	size_t n = psrc_read(s, m, sizeof(m));
	psrc_seek(s, 0);
	int ret = -EINVAL;
	if (n >= 3 && m[0] == 0xFF && m[1] == 0xD8 && m[2] == 0xFF)
		ret = probe_jpeg(s, info, ex);
	else if (n >= 8 && !memcmp(m, "\x89PNG\r\n\x1a\n", 8))
		ret = probe_png(s, info);
	else if (n >= 6 && (!memcmp(m, "GIF87a", 6) || !memcmp(m, "GIF89a", 6)))
		ret = probe_gif(s, info);
	else if (n >= 12 && !memcmp(m, "RIFF", 4) && !memcmp(m + 8, "WEBP", 4))
		ret = probe_webp(s, info);
	else if (n >= 2 && m[0] == 'B' && m[1] == 'M') {
		ret = probe_bmp(s, info);
		if (!ret && ext_is(name, "bmx")) {
			if (info->h % 4)
				return -EBADMSG;
			if (info->h > PIC_MAX_SIDE)
				return -EFBIG;
			info->format = PIC_BMX;
			info->frames = 4;
			info->h /= 4;
			info->flags |= PIC_F_ANIMATED;
		}
	} else if (n >= 3 && m[0] == 'P' && m[1] >= '1' && m[1] <= '6' &&
	           (m[2] == ' ' || m[2] == '\n' || m[2] == '\r' || m[2] == '\t' || m[2] == '#'))
		ret = probe_pnm(s, info, (char)m[1]);
	else if (n >= 6 && m[0] == 0 && m[1] == 0 && (m[2] == 1 || m[2] == 2) && m[3] == 0)
		ret = probe_ico(s, info, ex);
	if (ret == -EINVAL && n >= 2 && m[0] == 0 && m[1] == 0) {
		psrc_seek(s, 0);
		ret = probe_wbmp(s, info);
	}
	if (ret == -EINVAL) {
		psrc_seek(s, 0);
		ret = probe_tga(s, name, info);
	}
	if (ret != 0 && ret != -EBADMSG)
		memset(info, 0, sizeof(*info));
	return psrc_error(s, ret);
}

static int probe(const char *path, struct pic_info *info, const struct pic_opts *o) {
	struct pic_src *s = malloc(sizeof(*s));
	struct pic_extra ex;
	struct stat st;
	if (!s)
		return -ENOMEM;
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		int err = errno == ENOENT ? -ENOENT : -EIO;
		free(s);
		return err;
	}
	int ret = -EIO;
	if (fstat(fd, &st) == 0) {
		psrc_init(s, fd, 0, (uint64_t)st.st_size, o);
		ret = pic_probe_src(s, path, info, &ex);
	}
	close(fd);
	psrc_free(s);
	free(s);
	return ret;
}

int pic_probe(const char *path, struct pic_info *info) {
	return probe(path, info, NULL);
}

int pic_probe_still(const char *path, struct pic_info *info) {
	return probe(path, info, &(struct pic_opts){.flags = PIC_OPEN_STILL});
}
