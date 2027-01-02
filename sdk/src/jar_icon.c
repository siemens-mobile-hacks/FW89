/* SPDX-License-Identifier: MIT */
/*
 * MIDlet suites' icons and names (fw89/system/jars.h). The icon's name is MIDlet-Icon of the .jad,
 * else of the jar's manifest, else the icon of the first MIDlet-1 entry ("name, icon, class") of
 * either. The jar is a zip: its central directory is read, then the manifest and the icon, each
 * inflated whole.
 */
#include <fw89/system/app.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fw89.h>
#include <fw89/system/jars.h>

#define DIR_MAX      (256u * 1024u) /* a larger central directory is not read */
#define MANIFEST_MAX (64u * 1024u)
#define ICON_MAX     (256u * 1024u) /* an icon file, packed or not */
#define TAIL_MAX     1024u          /* where the end record is looked for: a short comment */
#define NAME_MAX_LEN 128

/* --- The jar ------------------------------------------------------------------------------- */

static uint16_t le16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* 0, -EBADMSG where the file ends before that, or the error of the drive. */
static int read_at(int fd, off_t off, void *buf, size_t len) {
	for (size_t got = 0; got < len;) {
		ssize_t n = pread(fd, (uint8_t *)buf + got, len - got, off + (off_t)got);
		if (n <= 0)
			return n ? -errno : -EBADMSG;
		got += (size_t)n;
	}
	return 0;
}

struct jar {
	int fd;
	uint8_t *dir;
	uint32_t dir_len, entries;
};

static int jar_open(struct jar *z, const char *path) {
	struct stat st;
	uint8_t tail[TAIL_MAX];
	memset(z, 0, sizeof(*z));
	z->fd = open(path, O_RDONLY);
	if (z->fd < 0)
		return -errno;
	if (fstat(z->fd, &st) != 0 || st.st_size < 22)
		return -EINVAL;
	size_t n = st.st_size < (off_t)sizeof(tail) ? (size_t)st.st_size : sizeof(tail);
	int err = read_at(z->fd, st.st_size - (off_t)n, tail, n);
	if (err)
		return err;
	for (size_t i = n - 22 + 1; i-- > 0;) {
		const uint8_t *e = tail + i;
		if (le32(e) != 0x06054b50)
			continue;
		uint32_t len = le32(e + 12), off = le32(e + 16);
		if (len > DIR_MAX || (uint64_t)off + len > (uint64_t)st.st_size)
			return -EFBIG;
		z->dir = malloc(len ? len : 1);
		if (!z->dir)
			return -ENOMEM;
		err = read_at(z->fd, off, z->dir, len);
		if (err)
			return err;
		z->dir_len = len;
		z->entries = le16(e + 10);
		return 0;
	}
	return -EINVAL;
}

static void jar_close(struct jar *z) {
	if (z->fd >= 0)
		close(z->fd);
	free(z->dir);
}

/* Name equal to want (a leading '/' and case left out when exact fails, as phones do). */
static bool same_name(const uint8_t *name, size_t n, const char *want, bool fold) {
	size_t k = strlen(want);
	return n == k && (fold ? strncasecmp((const char *)name, want, k) == 0
	                       : memcmp(name, want, k) == 0);
}

/* The entry's contents, unpacked into a new buffer of *len bytes; NULL if missing or too large.
 */
static uint8_t *jar_read(struct jar *z, const char *want, uint32_t max, uint32_t *len, int *err) {
	while (*want == '/')
		want++;
	*err = -ENOENT;
	for (int fold = 0; fold < 2; fold++) {
		const uint8_t *p = z->dir, *end = z->dir + z->dir_len;
		for (uint32_t i = 0; i < z->entries && end - p >= 46 && le32(p) == 0x02014b50; i++) {
			uint16_t method = le16(p + 10), nlen = le16(p + 28);
			uint32_t csize = le32(p + 20), usize = le32(p + 24), off = le32(p + 42);
			size_t step = 46u + nlen + le16(p + 30) + le16(p + 32);
			if ((size_t)(end - p) < step)
				break;
			if (!same_name(p + 46, nlen, want, fold)) {
				p += step;
				continue;
			}
			uint8_t local[30];
			*err = -EFBIG;
			if (csize > max || usize > max || (method != 0 && method != 8))
				return NULL;
			*err = read_at(z->fd, off, local, sizeof(local));
			if (!*err && le32(local) != 0x04034b50)
				*err = -EBADMSG;
			if (*err)
				return NULL;
			off_t data = (off_t)off + 30 + le16(local + 26) + le16(local + 28);
			uint8_t *packed = malloc(csize ? csize : 1);
			uint8_t *out = method == 0 ? packed : malloc(usize ? usize : 1);
			*err = -ENOMEM;
			if (!packed || !out) {
				free(packed);
				if (out != packed)
					free(out);
				return NULL;
			}
			*err = read_at(z->fd, data, packed, csize);
			bool ok = !*err;
			if (ok && method == 8) {
				long n = fw89_inflate(out, usize, packed, csize);
				ok = n == (long)usize;
				*err = n < 0 ? (int)n : -EBADMSG;
			}
			if (out != packed)
				free(packed);
			if (!ok) {
				free(out);
				return NULL;
			}
			*len = method == 0 ? csize : usize;
			*err = 0;
			return out;
		}
	}
	return NULL;
}

/* --- Attributes ---------------------------------------------------------------------------- */

/* The value of key in a .jad or manifest (a line starting with a space continues the one
   before); out is empty when there is none. */
static void attribute(const char *text, size_t len, const char *key, char *out, size_t cap) {
	size_t klen = strlen(key), n = 0;
	bool in = false;
	out[0] = 0;
	for (size_t i = 0; i < len;) {
		size_t j = i;
		while (j < len && text[j] != '\n' && text[j] != '\r')
			j++;
		const char *line = text + i;
		size_t ll = j - i;
		if (ll && line[0] == ' ') {
			if (in) {
				size_t k = ll - 1 < cap - 1 - n ? ll - 1 : cap - 1 - n;
				memcpy(out + n, line + 1, k);
				n += k;
				out[n] = 0;
			}
		} else if (in) {
			return;
		} else if (ll > klen && line[klen] == ':' && strncasecmp(line, key, klen) == 0) {
			in = true;
			size_t s = klen + 1;
			while (s < ll && line[s] == ' ')
				s++;
			n = ll - s < cap - 1 ? ll - s : cap - 1;
			memcpy(out, line + s, n);
			out[n] = 0;
		}
		i = j;
		if (i < len && text[i] == '\r')
			i++;
		if (i < len && text[i] == '\n')
			i++;
	}
}

static void trim(char *s) {
	size_t n = strlen(s), i = 0;
	while (n && (s[n - 1] == ' ' || s[n - 1] == '\t'))
		s[--n] = 0;
	while (s[i] == ' ' || s[i] == '\t')
		i++;
	memmove(s, s + i, n - i + 1);
}

/* The icon of "name, icon, class". */
static void midlet_icon(const char *midlet, char *out, size_t cap) {
	const char *a = strchr(midlet, ','), *b = a ? strchr(a + 1, ',') : NULL;
	out[0] = 0;
	if (!b)
		return;
	size_t n = (size_t)(b - a - 1) < cap - 1 ? (size_t)(b - a - 1) : cap - 1;
	memcpy(out, a + 1, n);
	out[n] = 0;
	trim(out);
}

static char *read_file(const char *path, uint32_t max, size_t *len, int *err) {
	int fd = open(path, O_RDONLY);
	*err = fd < 0 ? -errno : 0;
	if (fd < 0)
		return NULL;
	char *buf = malloc(max);
	ssize_t n = buf ? read(fd, buf, max) : -1;
	if (n < 0)
		*err = buf ? -errno : -ENOMEM;
	close(fd);
	if (n < 0) {
		free(buf);
		return NULL;
	}
	*len = (size_t)n;
	return buf;
}

/* Grows a picture that fits the box at least twice over by whole pixels (pixel-art icons of
   16x16 in a 36 px square). */
static uint16_t *grow(uint16_t *px, uint16_t *w, uint16_t *h, unsigned box) {
	unsigned side = *w > *h ? *w : *h, f = box / side;
	if (f < 2)
		return px;
	uint16_t *big = malloc((size_t)*w * f * *h * f * sizeof(*big));
	if (!big)
		return px;
	unsigned bw = *w * f;
	for (unsigned y = 0; y < *h * f; y++)
		for (unsigned x = 0; x < bw; x++)
			big[y * bw + x] = px[(y / f) * *w + x / f];
	free(px);
	*w = (uint16_t)(*w * f);
	*h = (uint16_t)(*h * f);
	return big;
}

/* The icon's file, or NULL. A .jad or manifest that is there but can't be read is an error: what
   the other says would be kept as the icon. */
static uint8_t *icon_file(const char *path, const char *jad, uint32_t *len, int *err) {
	struct jar z;
	char name[NAME_MAX_LEN], mid[2 * NAME_MAX_LEN];
	size_t jad_len = 0;
	uint32_t mf_len = 0;

	int jad_err = 0;
	char *jd = jad ? read_file(jad, MANIFEST_MAX, &jad_len, &jad_err) : NULL;
	*err = jar_open(&z, path);
	char *mf = *err ? NULL : (char *)jar_read(&z, "META-INF/MANIFEST.MF", MANIFEST_MAX, &mf_len, err);
	name[0] = 0;
	if (jd)
		attribute(jd, jad_len, "MIDlet-Icon", name, sizeof(name));
	if (!name[0] && mf)
		attribute(mf, mf_len, "MIDlet-Icon", name, sizeof(name));
	if (!name[0] && jd) {
		attribute(jd, jad_len, "MIDlet-1", mid, sizeof(mid));
		midlet_icon(mid, name, sizeof(name));
	}
	if (!name[0] && mf) {
		attribute(mf, mf_len, "MIDlet-1", mid, sizeof(mid));
		midlet_icon(mid, name, sizeof(name));
	}
	free(jd);
	free(mf);
	trim(name);
	uint8_t *data = NULL;
	if (jad_err && jad_err != -ENOENT)
		*err = jad_err;
	else if (z.dir && *err != -ENOMEM && *err != -EIO) {
		*err = -ENOENT;
		if (name[0])
			data = jar_read(&z, name, ICON_MAX, len, err);
	}
	jar_close(&z);
	if (!data && !*err)
		*err = -ENOENT;
	return data;
}

static int decode(const uint8_t *data, uint32_t len, unsigned box, uint32_t bg, uint16_t **px,
        uint16_t *w, uint16_t *h) {
	struct fw89_picture_options o = {.max_width = box, .max_height = box, .background_rgb = bg};
	struct fw89_picture *p = NULL;
	*px = NULL;
	int err = fw89_picture_open_from_memory(data, len, &o, &p);
	if (err)
		return err;
	*w = (uint16_t)p->width;
	*h = (uint16_t)p->height;
	*px = malloc((size_t)p->width * p->height * sizeof(**px));
	if (*px)
		memcpy(*px, p->pixels, (size_t)p->width * p->height * sizeof(**px));
	fw89_picture_close(p);
	if (!*px)
		return -ENOMEM;
	*px = grow(*px, w, h, box);
	return 0;
}

/* fw89/picture.h has no transparency: a pixel's is how much it differs over black and white. */
int jar_icon(const char *path, const char *jad, unsigned box, uint16_t **px, uint16_t *w,
        uint16_t *h) {
	uint32_t len = 0;
	int err;
	uint16_t *white = NULL, ww, wh;
	*px = NULL;
	uint8_t *data = icon_file(path, jad, &len, &err);
	if (data)
		err = decode(data, len, box, 0, px, w, h);
	if (!err)
		err = decode(data, len, box, 0xffffff, &white, &ww, &wh);
	free(data);
	size_t n = err ? 0 : (size_t)*w * *h;
	/* grow() leaves one as it was without memory. */
	if (!err && (ww != *w || wh != *h))
		err = -ENOMEM;
	uint16_t *both = err ? NULL : realloc(*px, n * 3);
	if (!err && !both)
		err = -ENOMEM;
	if (err) {
		free(white);
		free(*px);
		*px = NULL;
		return err;
	}
	uint8_t *alpha = (uint8_t *)(both + n);
	for (size_t i = 0; i < n; i++) {
		unsigned b = both[i], g = b >> 5 & 63, clear = (white[i] >> 5 & 63) - g;
		unsigned a = clear > 63 ? 63 : 63 - clear;
		alpha[i] = (uint8_t)(a * 255 / 63);
		if (!a || a == 63)
			continue;
		unsigned r = (b >> 11) * 63 / a, bl = (b & 31) * 63 / a;
		g = g * 63 / a;
		both[i] = (uint16_t)((r > 31 ? 31 : r) << 11 | (g > 63 ? 63 : g) << 5 | (bl > 31 ? 31 : bl));
	}
	free(white);
	*px = both;
	return 0;
}

static void info_text(const char *jd, size_t jad_len, const char *mf, size_t mf_len, const char *key,
        char *out, size_t cap) {
	out[0] = 0;
	if (jd)
		attribute(jd, jad_len, key, out, cap);
	trim(out);
	if (!out[0] && mf)
		attribute(mf, mf_len, key, out, cap);
	trim(out);
	int n = jar_utf8(out, cap - 1);
	out[n < 0 ? 0 : n] = 0;
}

/* Every entry lies in the file, and all that the end record counts are listed. */
static bool jar_whole(const struct jar *z) {
	const uint8_t *p = z->dir, *end = z->dir + z->dir_len;
	struct stat st;
	uint32_t i = 0;
	if (fstat(z->fd, &st) != 0)
		return false;
	for (; i < z->entries && end - p >= 46 && le32(p) == 0x02014b50; i++) {
		size_t step = 46u + le16(p + 28) + le16(p + 30) + le16(p + 32);
		uint8_t local[4];
		if ((size_t)(end - p) < step ||
		        (uint64_t)le32(p + 42) + 30 + le32(p + 20) > (uint64_t)st.st_size ||
		        read_at(z->fd, le32(p + 42), local, sizeof(local)) || le32(local) != 0x04034b50)
			return false;
		p += step;
	}
	return i == z->entries;
}

static int read_info(const char *path, const char *jad, bool check, struct jar_info *out) {
	struct jar z;
	size_t jad_len = 0;
	uint32_t mf_len = 0;
	int err;
	char *jd = jad ? read_file(jad, MANIFEST_MAX, &jad_len, &err) : NULL;
	err = jar_open(&z, path);
	char *mf = err ? NULL : (char *)jar_read(&z, "META-INF/MANIFEST.MF", MANIFEST_MAX, &mf_len, &err);
	if (check && z.dir && (!err || err == -ENOENT)) {
		char midlet[8] = "", cldc[8] = "";
		if (mf)
			attribute(mf, mf_len, "MIDlet-1", midlet, sizeof(midlet));
		if (jd && !midlet[0])
			attribute(jd, jad_len, "MIDlet-1", midlet, sizeof(midlet));
		if (jd)
			attribute(jd, jad_len, "Main-Class", cldc, sizeof(cldc));
		err = !jar_whole(&z) ? -EBADMSG : midlet[0] || cldc[0] ? 0 : -ENOEXEC;
	} else if (err && err != -ENOMEM && err != -EIO && (z.fd >= 0 || err != -ENOENT)) {
		err = -EBADMSG;
	}
	jar_close(&z);
	info_text(jd, jad_len, mf, mf_len, "MIDlet-Name", out->name, sizeof(out->name));
	info_text(jd, jad_len, mf, mf_len, "MIDlet-Vendor", out->vendor, sizeof(out->vendor));
	info_text(jd, jad_len, mf, mf_len, "MIDlet-Version", out->version, sizeof(out->version));
	free(jd);
	free(mf);
	return err;
}

int jar_info(const char *path, const char *jad, struct jar_info *out) {
	return read_info(path, jad, false, out);
}

int jar_suite(const char *path, const char *jad, struct jar_info *out) {
	return read_info(path, jad, true, out);
}
