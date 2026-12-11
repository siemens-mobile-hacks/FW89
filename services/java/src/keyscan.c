/* SPDX-License-Identifier: MIT */
/*
 * Which phones a MIDlet suite was written for, from its classes (doc/java.md, "Key codes"):
 * the key codes its code compares with (the int constants it pushes or switches on) and the
 * vendor packages its constant pools name. fw89.midp.Keys picks the suite's key codes from
 * this. It also tells whether the suite asks a canvas for its size (D74, fw89.midp.Centre):
 * the getWidth() and getHeight() its constant pools refer to, on a class of the jar resolved
 * through the jar's superclasses. Runs on the VM's thread before the MIDlet is made; reads
 * the jar's central directory and inflates one class at a time.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lodepng.h"

#include "keyscan.h"

#ifdef LODEPNG_COMPILE_ALLOCATORS
#define lodepng_free free
#else
/* The image's (services/mediad/src/thumbs.c). */
void lodepng_free(void *ptr);
#endif

#define ENTRY_MAX (256u * 1024u) /* a class larger than this is not read */
#define DIR_MAX (512u * 1024u)

static uint16_t le16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t be16(const uint8_t *p) {
	return (uint16_t)(p[0] << 8 | p[1]);
}

static int32_t be32(const uint8_t *p) {
	return (int32_t)((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]);
}

static bool read_at(int fd, long off, void *buf, size_t len) {
	if (lseek(fd, off, SEEK_SET) != off)
		return false;
	for (size_t got = 0; got < len;) {
		ssize_t n = read(fd, (uint8_t *)buf + got, len - got);
		if (n <= 0)
			return false;
		got += (size_t)n;
	}
	return true;
}

/* Operand bytes of each opcode; the switches and wide are handled apart. */
static uint8_t oplen(uint8_t op) {
	switch (op) {
		case 0x10: case 0x12: case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: case 0x36:
		case 0x37: case 0x38: case 0x39: case 0x3a: case 0xa9: case 0xbc:
			return 1;
		case 0x11: case 0x13: case 0x14: case 0x84: case 0xb2: case 0xb3: case 0xb4: case 0xb5:
		case 0xb6: case 0xb7: case 0xb8: case 0xbb: case 0xbd: case 0xc0: case 0xc1: case 0xc6:
		case 0xc7:
			return 2;
		case 0xc5:
			return 3;
		case 0xb9: case 0xba: case 0xc8: case 0xc9:
			return 4;
		default:
			return op >= 0x99 && op <= 0xa8 ? 2 : 0;
	}
}

/* The key-code constants of the phones (Keys.java): bit i of the mask is set when the code
   uses the i-th code of a set. */
struct seen {
	unsigned siemens, nokia, motorola;
};

static void constant(struct seen *s, int32_t v) {
	if (v <= -59 && v >= -62)
		s->siemens |= 1u << (-59 - v);
	else if (v == -6 || v == -7)
		s->nokia |= 1u << (-6 - v);
	else if (v <= -20 && v >= -22)
		s->motorola |= 1u << (-20 - v);
}

static void scan_code(struct seen *s, const uint8_t *code, uint32_t len) {
	uint32_t pc = 0;
	while (pc < len) {
		uint8_t op = code[pc];
		if (op == 0x10 && pc + 1 < len) {
			constant(s, (int8_t)code[pc + 1]);
		} else if (op == 0x11 && pc + 2 < len) {
			constant(s, (int16_t)be16(code + pc + 1));
		} else if (op == 0xaa || op == 0xab) {
			uint32_t p = pc + 1 + (3 - pc % 4);
			if (p + 12 > len)
				return;
			if (op == 0xaa) {
				int32_t lo = be32(code + p + 4), hi = be32(code + p + 8);
				if (hi < lo || (int64_t)hi - lo > 65536)
					return;
				for (int32_t v = lo; v <= hi && v <= -6; v++)
					constant(s, v);
				pc = p + 12 + 4 * (uint32_t)(hi - lo + 1);
			} else {
				int32_t n = be32(code + p + 4);
				if (n < 0 || p + 8 + 8 * (uint32_t)n > len)
					return;
				for (int32_t k = 0; k < n; k++)
					constant(s, be32(code + p + 8 + 8 * (uint32_t)k));
				pc = p + 8 + 8 * (uint32_t)n;
			}
			continue;
		} else if (op == 0xc4) {
			pc += pc + 1 < len && code[pc + 1] == 0x84 ? 6 : 4;
			continue;
		}
		pc += 1u + oplen(op);
	}
}

/* Class names: each class of the jar with its superclass ("" for none) at the same index, and
   the classes whose getWidth() or getHeight() the jar calls. */
struct names {
	char **v;
	unsigned n, cap;
};

struct scan {
	struct seen keys;
	int bits;
	struct names classes, supers, sized;
	bool short_of_memory;
};

static void names_add(struct scan *s, struct names *l, const uint8_t *name, unsigned len, bool unique) {
	if (unique) {
		for (unsigned i = 0; i < l->n; i++)
			if (strlen(l->v[i]) == len && memcmp(l->v[i], name, len) == 0)
				return;
	}
	if (l->n == l->cap) {
		unsigned cap = l->cap ? l->cap * 2 : 32;
		char **v = realloc(l->v, cap * sizeof(*v));
		if (!v) {
			s->short_of_memory = true;
			return;
		}
		l->v = v;
		l->cap = cap;
	}
	char *c = malloc(len + 1);
	if (!c) {
		s->short_of_memory = true;
		return;
	}
	memcpy(c, name, len);
	c[len] = 0;
	l->v[l->n++] = c;
}

static void names_free(struct names *l) {
	for (unsigned i = 0; i < l->n; i++)
		free(l->v[i]);
	free(l->v);
}

/* The bytes of constant i if it has the tag, or NULL. at[] holds each constant's offset. */
static const uint8_t *constant_at(const uint8_t *c, const uint32_t *at, unsigned n, unsigned i,
        uint8_t tag) {
	return i > 0 && i < n && at[i] && c[at[i]] == tag ? c + at[i] : NULL;
}

static const uint8_t *utf8_at(const uint8_t *c, const uint32_t *at, unsigned n, unsigned i,
        unsigned *len) {
	const uint8_t *e = constant_at(c, at, n, i, 1);
	if (!e)
		return NULL;
	*len = be16(e + 1);
	return e + 3;
}

static const uint8_t *class_at(const uint8_t *c, const uint32_t *at, unsigned n, unsigned i,
        unsigned *len) {
	const uint8_t *e = constant_at(c, at, n, i, 7);
	return e ? utf8_at(c, at, n, be16(e + 1), len) : NULL;
}

static bool utf8_is(const uint8_t *s, unsigned len, const char *want) {
	return s && strlen(want) == len && memcmp(s, want, len) == 0;
}

/* The class's name and superclass, and the classes of the getWidth()I and getHeight()I its
   method references name. */
static void scan_names(struct scan *s, const uint8_t *c, const uint32_t *at, unsigned n,
        size_t pos) {
	unsigned len, slen;
	const uint8_t *self = class_at(c, at, n, be16(c + pos + 2), &len);
	const uint8_t *super = class_at(c, at, n, be16(c + pos + 4), &slen);
	if (self) {
		names_add(s, &s->classes, self, len, false);
		names_add(s, &s->supers, super ? super : (const uint8_t *)"", super ? slen : 0, false);
		if (s->classes.n != s->supers.n)
			s->short_of_memory = true;
	}
	for (unsigned i = 1; i < n; i++) {
		const uint8_t *ref = constant_at(c, at, n, i, 10);
		if (!ref)
			continue;
		const uint8_t *nat = constant_at(c, at, n, be16(ref + 3), 12);
		if (!nat)
			continue;
		unsigned nlen, dlen;
		const uint8_t *name = utf8_at(c, at, n, be16(nat + 1), &nlen);
		const uint8_t *desc = utf8_at(c, at, n, be16(nat + 3), &dlen);
		if (!utf8_is(desc, dlen, "()I") ||
		        !(utf8_is(name, nlen, "getWidth") || utf8_is(name, nlen, "getHeight")))
			continue;
		const uint8_t *cls = class_at(c, at, n, be16(ref + 1), &len);
		if (cls)
			names_add(s, &s->sized, cls, len, true);
	}
}

static const char *const SCREEN_CLASSES[] = {
        "javax/microedition/lcdui/Displayable", "javax/microedition/lcdui/Canvas",
        "javax/microedition/lcdui/game/GameCanvas", "com/nokia/mid/ui/FullCanvas",
        "com/siemens/mp/color_game/GameCanvas",
};

/* Whether the class is one of SCREEN_CLASSES or extends one through the jar's classes. */
static bool is_screen(const struct scan *s, const char *name) {
	for (int depth = 0; name && name[0] && depth < 32; depth++) {
		for (size_t k = 0; k < sizeof(SCREEN_CLASSES) / sizeof(SCREEN_CLASSES[0]); k++)
			if (strcmp(name, SCREEN_CLASSES[k]) == 0)
				return true;
		const char *next = NULL;
		for (unsigned i = 0; i < s->classes.n && !next; i++)
			if (strcmp(s->classes.v[i], name) == 0)
				next = s->supers.v[i];
		name = next;
	}
	return false;
}

static const struct {
	const char *prefix;
	int bit;
} VENDORS[] = {
        {"com/siemens/mp/", JAVA_KEYSCAN_SIEMENS_API}, {"com/nokia/mid/", JAVA_KEYSCAN_NOKIA_API},
        {"com/motorola/", JAVA_KEYSCAN_MOTOROLA_API}, {"com/samsung/", JAVA_KEYSCAN_SAMSUNG_API},
        {"com/sonyericsson/", JAVA_KEYSCAN_NOKIA_API}, {"com/mascotcapsule/", JAVA_KEYSCAN_NOKIA_API},
};

/* One class file: its constant pool's vendor names and its methods' code. False if it is not
   one. */
static bool scan_class(struct scan *sc, const uint8_t *c, size_t len) {
	if (len < 10 || be32(c) != (int32_t)0xcafebabe)
		return false;
	struct seen *s = &sc->keys;
	int *bits = &sc->bits;
	unsigned n = be16(c + 8);
	size_t pos = 10;
	uint32_t *at = calloc(n ? n : 1, sizeof(*at));
	if (!at) {
		sc->short_of_memory = true;
		return false;
	}
	bool ok = false;
	/* Indices of the "Code" Utf8 entries (one in practice). */
	unsigned code_index = 0;
	for (unsigned i = 1; i < n; i++) {
		if (pos >= len)
			goto out;
		at[i] = (uint32_t)pos;
		uint8_t tag = c[pos];
		if (tag == 1) {
			if (pos + 3 > len)
				goto out;
			unsigned l = be16(c + pos + 1);
			const uint8_t *str = c + pos + 3;
			if (pos + 3 + l > len)
				goto out;
			if (l == 4 && memcmp(str, "Code", 4) == 0)
				code_index = i;
			for (size_t v = 0; v < sizeof(VENDORS) / sizeof(VENDORS[0]); v++) {
				size_t pl = strlen(VENDORS[v].prefix);
				/* A class name, or a descriptor naming it ("Lcom/nokia/..."). */
				for (unsigned k = 0; k + pl <= l; k++) {
					if ((k == 0 || str[k - 1] == 'L') && memcmp(str + k, VENDORS[v].prefix, pl) == 0) {
						*bits |= VENDORS[v].bit;
						break;
					}
				}
			}
			pos += 3 + l;
		} else if (tag == 5 || tag == 6) {
			pos += 9;
			i++;
		} else if (tag == 7 || tag == 8 || tag == 16) {
			pos += 3;
		} else if (tag == 15) {
			pos += 4;
		} else if (tag == 3 || tag == 4 || (tag >= 9 && tag <= 12) || tag == 18) {
			pos += 5;
		} else {
			goto out;
		}
	}
	if (pos + 8 > len)
		goto out;
	scan_names(sc, c, at, n, pos);
	pos += 6;
	pos += 2 + 2u * be16(c + pos);
	for (int is_method = 0; is_method < 2; is_method++) {
		if (pos + 2 > len)
			goto out;
		unsigned count = be16(c + pos);
		pos += 2;
		for (unsigned m = 0; m < count; m++) {
			if (pos + 8 > len)
				goto out;
			unsigned na = be16(c + pos + 6);
			pos += 8;
			for (unsigned a = 0; a < na; a++) {
				if (pos + 6 > len)
					goto out;
				unsigned name = be16(c + pos);
				uint32_t alen = (uint32_t)be32(c + pos + 2);
				if (alen > len - pos - 6)
					goto out;
				if (is_method && name == code_index && code_index && alen >= 8) {
					uint32_t clen = (uint32_t)be32(c + pos + 10);
					if (clen <= alen - 8)
						scan_code(s, c + pos + 14, clen);
				}
				pos += 6 + alen;
			}
		}
	}
	ok = true;
out:
	free(at);
	return ok;
}

int java_keyscan(const char *path) {
	uint8_t eocd[22 + 256];
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	long size = lseek(fd, 0, SEEK_END);
	struct scan sc = {0};
	uint8_t *dir = NULL;

	/* The end of the central directory: its record is within the last 22 + comment bytes;
	   the comment is short in jars, 256 bytes are searched. */
	long tail = size < (long)sizeof(eocd) ? size : (long)sizeof(eocd);
	if (size < 22 || !read_at(fd, size - tail, eocd, (size_t)tail)) {
		close(fd);
		return -EINVAL;
	}
	long e = tail - 22;
	while (e >= 0 && le32(eocd + e) != 0x06054b50)
		e--;
	if (e < 0) {
		close(fd);
		return -EINVAL;
	}
	uint32_t dir_len = le32(eocd + e + 12), dir_off = le32(eocd + e + 16);
	unsigned entries = le16(eocd + e + 10);
	if (dir_len > DIR_MAX || (dir = malloc(dir_len)) == NULL || !read_at(fd, dir_off, dir, dir_len)) {
		free(dir);
		close(fd);
		return dir_len > DIR_MAX ? -EFBIG : -ENOMEM;
	}
	size_t p = 0;
	for (unsigned i = 0; i < entries && p + 46 <= dir_len; i++) {
		const uint8_t *h = dir + p;
		if (le32(h) != 0x02014b50)
			break;
		unsigned method = le16(h + 10), nlen = le16(h + 28), xlen = le16(h + 30), clen_c = le16(h + 32);
		uint32_t csize = le32(h + 20), usize = le32(h + 24), local = le32(h + 42);
		const char *name = (const char *)h + 46;
		p += 46u + nlen + xlen + clen_c;
		if (p > dir_len || nlen < 6 || memcmp(name + nlen - 6, ".class", 6) != 0)
			continue;
		if (usize > ENTRY_MAX || csize > ENTRY_MAX || (method != 0 && method != 8))
			continue;
		uint8_t lh[30];
		if (!read_at(fd, local, lh, sizeof(lh)) || le32(lh) != 0x04034b50)
			continue;
		uint8_t *raw = malloc(csize ? csize : 1);
		if (!raw) {
			sc.short_of_memory = true;
			break;
		}
		if (!read_at(fd, (long)local + 30 + le16(lh + 26) + le16(lh + 28), raw, csize)) {
			free(raw);
			continue;
		}
		if (method == 0) {
			scan_class(&sc, raw, csize);
		} else {
			unsigned char *out = NULL;
			size_t olen = 0;
			LodePNGDecompressSettings set;
			lodepng_decompress_settings_init(&set);
			set.max_output_size = ENTRY_MAX;
			if (lodepng_inflate(&out, &olen, raw, csize, &set) == 0)
				scan_class(&sc, out, olen);
			lodepng_free(out);
		}
		free(raw);
	}
	free(dir);
	close(fd);
	int bits = sc.bits;
	/* Three of the four Siemens arrows (a game may leave one direction out), both Nokia soft
	   keys, all three of Motorola's. */
	if (__builtin_popcount(sc.keys.siemens) >= 3)
		bits |= JAVA_KEYSCAN_SIEMENS_KEYS;
	if (sc.keys.nokia == 3)
		bits |= JAVA_KEYSCAN_NOKIA_KEYS;
	if (sc.keys.motorola == 7)
		bits |= JAVA_KEYSCAN_MOTOROLA_KEYS;
	/* A scan cut short counts as asking: the suite keeps the whole screen. */
	if (sc.short_of_memory)
		bits |= JAVA_KEYSCAN_SCREEN_SIZE;
	for (unsigned i = 0; i < sc.sized.n && !(bits & JAVA_KEYSCAN_SCREEN_SIZE); i++)
		if (is_screen(&sc, sc.sized.v[i]))
			bits |= JAVA_KEYSCAN_SCREEN_SIZE;
	names_free(&sc.classes);
	names_free(&sc.supers);
	names_free(&sc.sized);
	return bits;
}
