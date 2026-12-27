/* SPDX-License-Identifier: MIT */
/*
 * Which phones a MIDlet suite was written for, from its classes (doc/java.md, "Key codes"):
 * the key codes its code compares with (the int constants it pushes or switches on) and the
 * vendor packages its constant pools name. fw89.midp.Keys picks the suite's key codes from
 * this. It also tells whether the suite asks a canvas for its size (D74, fw89.midp.Centre):
 * the getWidth() and getHeight() its constant pools refer to, on a class of the jar resolved
 * through the jar's superclasses. And it finds the vendors' classes the suite needs its own copies
 * of (java_suite_class, for the VM's class path). Runs on the VM's thread before the MIDlet is
 * made; reads the jar's central directory and inflates one class at a time.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "inflate.h"
#include "keyscan.h"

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

/* Fixed instruction lengths minus one. Switches and wide are handled below. */
static const uint8_t operands[256] = {
        [0x10] = 1, [0x11] = 2, [0x12] = 1, [0x13] = 2, [0x14] = 2,
        [0x15] = 1, [0x16] = 1, [0x17] = 1, [0x18] = 1, [0x19] = 1,
        [0x36] = 1, [0x37] = 1, [0x38] = 1, [0x39] = 1, [0x3a] = 1, [0x84] = 2,
        [0x99] = 2, [0x9a] = 2, [0x9b] = 2, [0x9c] = 2, [0x9d] = 2, [0x9e] = 2,
        [0x9f] = 2, [0xa0] = 2, [0xa1] = 2, [0xa2] = 2, [0xa3] = 2, [0xa4] = 2,
        [0xa5] = 2, [0xa6] = 2, [0xa7] = 2, [0xa8] = 2, [0xa9] = 1,
        [0xb2] = 2, [0xb3] = 2, [0xb4] = 2, [0xb5] = 2, [0xb6] = 2, [0xb7] = 2,
        [0xb8] = 2, [0xb9] = 4, [0xba] = 4, [0xbb] = 2, [0xbc] = 1, [0xbd] = 2,
        [0xc0] = 2, [0xc1] = 2, [0xc5] = 3, [0xc6] = 2, [0xc7] = 2,
        [0xc8] = 4, [0xc9] = 4,
};

/* The key-code constants of the phones (Keys.java): bit i of the mask is set when the code
   uses the i-th code of a set. */
struct seen {
	unsigned siemens, nokia, motorola;
	unsigned handler;  /* bit i: the canvas's key methods use the constant -i */
	unsigned compared; /* bit i: they compare the key with it */
};

static void constant(struct seen *s, int32_t v, bool handler) {
	if (handler && v < 0 && v >= -22)
		s->handler |= 1u << -v;
	if (v <= -59 && v >= -62)
		s->siemens |= 1u << (-59 - v);
	else if (v == -6 || v == -7)
		s->nokia |= 1u << (-6 - v);
	else if (v <= -20 && v >= -22)
		s->motorola |= 1u << (-20 - v);
}

/* Whether the constant pushed by code[from..to) is compared with the method's first argument:
   iload_1 before it, if_icmpeq or if_icmpne after it. */
static bool with_key(const uint8_t *code, uint32_t len, uint32_t from, uint32_t to) {
	return from > 0 && code[from - 1] == 0x1b && to < len && (code[to] == 0x9f || code[to] == 0xa0);
}

static void scan_code(struct seen *s, const uint8_t *code, uint32_t len, bool handler) {
	uint32_t pc = 0;
	while (pc < len) {
		uint8_t op = code[pc];
		if (op == 0x02) {
			constant(s, -1, handler);
			if (handler && with_key(code, len, pc, pc + 1))
				s->compared |= 1u << 1;
		} else if (op == 0x10 && pc + 1 < len) {
			int8_t v = (int8_t)code[pc + 1];
			constant(s, v, handler);
			if (handler && v < 0 && v >= -22 && with_key(code, len, pc, pc + 2))
				s->compared |= 1u << -v;
		} else if (op == 0x11 && pc + 2 < len) {
			constant(s, (int16_t)be16(code + pc + 1), handler);
		} else if (op == 0xaa || op == 0xab) {
			uint32_t p = pc + 1 + (3 - pc % 4);
			if (p + 12 > len)
				return;
			if (op == 0xaa) {
				int32_t lo = be32(code + p + 4), hi = be32(code + p + 8);
				if (hi < lo || (int64_t)hi - lo > 65536)
					return;
				for (int32_t v = lo; v <= hi && v < 0; v++)
					constant(s, v, handler);
				pc = p + 12 + 4 * (uint32_t)(hi - lo + 1);
			} else {
				int32_t n = be32(code + p + 4);
				if (n < 0 || n > 65536 || (uint64_t)p + 8 + 8ull * (uint32_t)n > len)
					return;
				for (int32_t k = 0; k < n; k++)
					constant(s, be32(code + p + 8 + 8 * (uint32_t)k), handler);
				pc = p + 8 + 8 * (uint32_t)n;
			}
			continue;
		} else if (op == 0xc4) {
			pc += pc + 1 < len && code[pc + 1] == 0x84 ? 6 : 4;
			continue;
		}
		pc += 1u + operands[op];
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
	bool incomplete; /* memory was short, or a class could not be read */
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
			s->incomplete = true;
			return;
		}
		l->v = v;
		l->cap = cap;
	}
	char *c = malloc(len + 1);
	if (!c) {
		s->incomplete = true;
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
	*len = 0;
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
        size_t pos, bool size_method) {
	unsigned len, slen;
	const uint8_t *self = class_at(c, at, n, be16(c + pos + 2), &len);
	const uint8_t *super = class_at(c, at, n, be16(c + pos + 4), &slen);
	if (self) {
		names_add(s, &s->classes, self, len, false);
		names_add(s, &s->supers, super ? super : (const uint8_t *)"", super ? slen : 0, false);
		if (s->classes.n != s->supers.n)
			s->incomplete = true;
	}
	if (!size_method)
		return;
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

static bool is_key_method(const uint8_t *c, const uint32_t *at, unsigned n, unsigned name,
        unsigned desc) {
	unsigned nlen, dlen;
	const uint8_t *s = utf8_at(c, at, n, name, &nlen);
	const uint8_t *d = utf8_at(c, at, n, desc, &dlen);
	return utf8_is(d, dlen, "(I)V") &&
	       (utf8_is(s, nlen, "keyPressed") || utf8_is(s, nlen, "keyReleased") ||
	               utf8_is(s, nlen, "keyRepeated"));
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

/* A vendor package starts a class name or follows L in a descriptor. Search
   each string once, including descriptors that mention several vendors. */
static int vendor_bits(const uint8_t *str, unsigned len) {
	int bits = 0;
	for (unsigned k = 0; k + 4 <= len; k++) {
		if (str[k] != 'c' || (k && str[k - 1] != 'L') || memcmp(str + k, "com/", 4))
			continue;
		for (size_t v = 0; v < sizeof(VENDORS) / sizeof(VENDORS[0]); v++) {
			size_t pl = strlen(VENDORS[v].prefix);
			if (pl <= len - k && memcmp(str + k, VENDORS[v].prefix, pl) == 0) {
				bits |= VENDORS[v].bit;
				break;
			}
		}
	}
	return bits;
}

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
		sc->incomplete = true;
		return false;
	}
	bool ok = false;
	/* Indices of the "Code" Utf8 entries (one in practice). */
	unsigned code_index = 0;
	bool size_method = false;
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
			if ((l == 8 && memcmp(str, "getWidth", 8) == 0) ||
			        (l == 9 && memcmp(str, "getHeight", 9) == 0))
				size_method = true;
			*bits |= vendor_bits(str, l);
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
	scan_names(sc, c, at, n, pos, size_method);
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
			bool handler = is_method &&
			        is_key_method(c, at, n, be16(c + pos + 2), be16(c + pos + 4));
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
						scan_code(s, c + pos + 14, clen, handler);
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

/* The central directory of the open jar, to free: its length and entries. NULL with *err set. */
static uint8_t *read_directory(int fd, uint32_t *len, unsigned *entries, int *err) {
	uint8_t eocd[22 + 256];
	long size = lseek(fd, 0, SEEK_END);

	/* The end of the central directory: its record is within the last 22 + comment bytes;
	   the comment is short in jars, 256 bytes are searched. */
	long tail = size < (long)sizeof(eocd) ? size : (long)sizeof(eocd);
	*err = -EINVAL;
	if (size < 22 || !read_at(fd, size - tail, eocd, (size_t)tail))
		return NULL;
	long e = tail - 22;
	while (e >= 0 && le32(eocd + e) != 0x06054b50)
		e--;
	if (e < 0)
		return NULL;
	*len = le32(eocd + e + 12);
	*entries = le16(eocd + e + 10);
	*err = *len > DIR_MAX ? -EFBIG : -ENOMEM;
	uint8_t *dir = *len > DIR_MAX ? NULL : malloc(*len);
	if (dir && !read_at(fd, le32(eocd + e + 16), dir, *len)) {
		free(dir);
		dir = NULL;
	}
	return dir;
}

/* The suite's own classes with names of a vendor's that the game needs instead of FW89's. */
static struct names own;

bool java_suite_class(const char *name, size_t len) {
	for (unsigned i = 0; i < own.n; i++)
		if (strlen(own.v[i]) == len && memcmp(own.v[i], name, len) == 0)
			return true;
	return false;
}

/* Whether the directory has the class. */
static bool has_class(const uint8_t *dir, uint32_t dir_len, unsigned entries, const char *name) {
	size_t p = 0, len = strlen(name);
	for (unsigned i = 0; i < entries && p + 46 <= dir_len && le32(dir + p) == 0x02014b50; i++) {
		unsigned nlen = le16(dir + p + 28);
		size_t next = p + 46u + nlen + le16(dir + p + 30) + le16(dir + p + 32);
		if (next > dir_len)
			break;
		if (nlen == len + 6 && memcmp(dir + p + 46, name, len) == 0 &&
		        memcmp(dir + p + 46 + len, ".class", 6) == 0)
			return true;
		p = next;
	}
	return false;
}

/* A vendor's class in the jar whose superclass is a class only the jar has was written with the
   game, by who adapted it to another phone: the game calls what it inherits. An empty copy of the
   vendor's API extends nothing of the kind. */
static void find_own(struct scan *s, const char *platform_jar) {
	uint8_t *dir = NULL;
	uint32_t len = 0;
	unsigned entries = 0;
	for (unsigned i = 0; i < s->classes.n && i < s->supers.n; i++) {
		bool vendor = false, in_jar = false;
		for (size_t v = 0; v < sizeof(VENDORS) / sizeof(VENDORS[0]); v++)
			vendor |= strncmp(s->classes.v[i], VENDORS[v].prefix, strlen(VENDORS[v].prefix)) == 0;
		for (unsigned k = 0; vendor && k < s->classes.n; k++)
			in_jar |= strcmp(s->classes.v[k], s->supers.v[i]) == 0;
		if (!in_jar)
			continue;
		if (!dir) {
			int err, fd = platform_jar ? open(platform_jar, O_RDONLY) : -1;
			dir = fd < 0 ? NULL : read_directory(fd, &len, &entries, &err);
			if (fd >= 0)
				close(fd);
			if (!dir)
				return;
		}
		if (!has_class(dir, len, entries, s->supers.v[i]))
			names_add(s, &own, (const uint8_t *)s->classes.v[i], (unsigned)strlen(s->classes.v[i]),
			        true);
	}
	free(dir);
}

void java_suite_classes_clear(void) {
	names_free(&own);
	own = (struct names){0};
}

int java_keyscan(const char *path, const char *platform_jar) {
	java_suite_classes_clear();
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	struct scan sc = {0};
	uint32_t dir_len;
	unsigned entries;
	int err;
	uint8_t *dir = read_directory(fd, &dir_len, &entries, &err);
	if (!dir) {
		close(fd);
		return err;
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
		if (usize > ENTRY_MAX || csize > ENTRY_MAX || (method != 0 && method != 8)) {
			sc.incomplete = true;
			continue;
		}
		uint8_t lh[30];
		if (!read_at(fd, local, lh, sizeof(lh)) || le32(lh) != 0x04034b50) {
			sc.incomplete = true;
			continue;
		}
		uint8_t *raw = malloc(csize ? csize : 1);
		if (!raw) {
			sc.incomplete = true;
			break;
		}
		if (!read_at(fd, (long)local + 30 + le16(lh + 26) + le16(lh + 28), raw, csize)) {
			sc.incomplete = true;
			free(raw);
			continue;
		}
		if (method == 0) {
			scan_class(&sc, raw, csize);
		} else {
			uint8_t *out = java_inflate(raw, csize, usize, JAVA_DEFLATE);
			if (out)
				scan_class(&sc, out, usize);
			else
				sc.incomplete = true;
			free(out);
		}
		free(raw);
	}
	free(dir);
	close(fd);
	int bits = sc.bits;
	/* Three of the four Siemens arrows (a game may leave one direction out), both Nokia soft
	   keys, all three of Motorola's. Or the canvas's key methods compare the key with -1 and -4
	   and have no other low code: the Siemens soft keys. For Nokia those are two of the four arrows, and -6 and -7
	   elsewhere in such a game are something else. */
	const unsigned soft = 1u << 1 | 1u << 4;
	const unsigned others = 1u << 2 | 1u << 3 | 1u << 5 | 1u << 6 | 1u << 7 | 7u << 20;
	if (__builtin_popcount(sc.keys.siemens) >= 3 ||
	        ((sc.keys.compared & soft) == soft && !(sc.keys.handler & others)))
		bits |= JAVA_KEYSCAN_SIEMENS_KEYS;
	if (sc.keys.nokia == 3)
		bits |= JAVA_KEYSCAN_NOKIA_KEYS;
	if (sc.keys.motorola == 7)
		bits |= JAVA_KEYSCAN_MOTOROLA_KEYS;
	/* A scan cut short counts as asking: the suite keeps the whole screen. */
	if (sc.incomplete)
		bits |= JAVA_KEYSCAN_SCREEN_SIZE;
	for (unsigned i = 0; i < sc.sized.n && !(bits & JAVA_KEYSCAN_SCREEN_SIZE); i++)
		if (is_screen(&sc, sc.sized.v[i]))
			bits |= JAVA_KEYSCAN_SCREEN_SIZE;
	find_own(&sc, platform_jar);
	names_free(&sc.classes);
	names_free(&sc.supers);
	names_free(&sc.sized);
	return bits;
}
