/* SPDX-License-Identifier: MIT */
/*
 * services/java/src/keyscan.c on the host: jars made here, of hand-made class files whose code
 * pushes or switches on key codes and whose constant pools name vendor classes.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lodepng.h"

#include "keyscan.h"

static int failed;

static void check(const char *what, int got, int want) {
	if (got != want) {
		printf("FAIL %s: 0x%x, want 0x%x\n", what, (unsigned)got, (unsigned)want);
		failed++;
	} else {
		printf("ok %s\n", what);
	}
}

struct buf {
	uint8_t b[4096];
	size_t n;
};

static void u8(struct buf *b, unsigned v) {
	b->b[b->n++] = (uint8_t)v;
}

static void u16(struct buf *b, unsigned v) {
	u8(b, v >> 8);
	u8(b, v);
}

static void u32(struct buf *b, uint32_t v) {
	u16(b, v >> 16);
	u16(b, v & 0xffff);
}

static void le16(struct buf *b, unsigned v) {
	u8(b, v);
	u8(b, v >> 8);
}

static void le32(struct buf *b, uint32_t v) {
	le16(b, v & 0xffff);
	le16(b, v >> 16);
}

static void bytes(struct buf *b, const void *p, size_t n) {
	memcpy(b->b + b->n, p, n);
	b->n += n;
}

/* A class "T" with one method whose code is given and a Utf8 entry naming vendor (or none). */
static void class_file(struct buf *c, const uint8_t *code, size_t code_len, const char *vendor) {
	const char *utf[] = {"T", "java/lang/Object", "Code", "m", "()V", vendor ? vendor : "x"};
	u32(c, 0xcafebabe);
	u16(c, 3);
	u16(c, 45);
	u16(c, 9); /* 1..6 Utf8, 7 and 8 the classes */
	for (int i = 0; i < 6; i++) {
		u8(c, 1);
		u16(c, (unsigned)strlen(utf[i]));
		bytes(c, utf[i], strlen(utf[i]));
	}
	u8(c, 7);
	u16(c, 1);
	u8(c, 7);
	u16(c, 2);
	u16(c, 0x21);
	u16(c, 7);
	u16(c, 8);
	u16(c, 0); /* interfaces */
	u16(c, 0); /* fields */
	u16(c, 1);
	u16(c, 0x09);
	u16(c, 4);
	u16(c, 5);
	u16(c, 1);
	u16(c, 3);
	u32(c, (uint32_t)(12 + code_len));
	u16(c, 4);
	u16(c, 1);
	u32(c, (uint32_t)code_len);
	bytes(c, code, code_len);
	u16(c, 0);
	u16(c, 0);
	u16(c, 0); /* class attributes */
}

/* A jar of one entry, T.class, deflated or stored; its path. */
static const char *jar(const char *name, const struct buf *cls, bool deflate) {
	static char path[256];
	snprintf(path, sizeof(path), "%s/keyscan-%s.jar", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", name);
	unsigned char *data = (unsigned char *)cls->b;
	size_t size = cls->n;
	unsigned char *packed = NULL;
	if (deflate) {
		LodePNGCompressSettings set;
		lodepng_compress_settings_init(&set);
		size = 0; /* lodepng_deflate appends to out[0..size) */
		if (lodepng_deflate(&packed, &size, cls->b, cls->n, &set) != 0)
			abort();
		data = packed;
	}
	static struct buf z;
	z.n = 0;
	const char *entry = "T.class";
	unsigned nlen = (unsigned)strlen(entry);
	le32(&z, 0x04034b50);
	le16(&z, 20);
	le16(&z, 0);
	le16(&z, deflate ? 8 : 0);
	le32(&z, 0);
	le32(&z, 0); /* crc: keyscan does not check it */
	le32(&z, (uint32_t)size);
	le32(&z, (uint32_t)cls->n);
	le16(&z, nlen);
	le16(&z, 0);
	bytes(&z, entry, nlen);
	bytes(&z, data, size);
	size_t dir = z.n;
	le32(&z, 0x02014b50);
	le16(&z, 20);
	le16(&z, 20);
	le16(&z, 0);
	le16(&z, deflate ? 8 : 0);
	le32(&z, 0);
	le32(&z, 0);
	le32(&z, (uint32_t)size);
	le32(&z, (uint32_t)cls->n);
	le16(&z, nlen);
	le16(&z, 0);
	le16(&z, 0);
	le16(&z, 0);
	le16(&z, 0);
	le32(&z, 0);
	le32(&z, 0); /* the local header's offset */
	bytes(&z, entry, nlen);
	size_t dir_len = z.n - dir;
	le32(&z, 0x06054b50);
	le16(&z, 0);
	le16(&z, 0);
	le16(&z, 1);
	le16(&z, 1);
	le32(&z, (uint32_t)dir_len);
	le32(&z, (uint32_t)dir);
	le16(&z, 0);
	free(packed);
	FILE *f = fopen(path, "wb");
	if (!f || fwrite(z.b, 1, z.n, f) != z.n || fclose(f) != 0)
		abort();
	return path;
}

static int scan(const char *name, const uint8_t *code, size_t len, const char *vendor, bool deflate) {
	struct buf c = {.n = 0};
	class_file(&c, code, len, vendor);
	const char *p = jar(name, &c, deflate);
	int bits = java_keyscan(p);
	remove(p);
	return bits;
}

int main(void) {
	/* bipush -59, -60, -61; sipush -62 is not needed: three arrows make the set. */
	static const uint8_t three[] = {0x10, 0xc5, 0x57, 0x10, 0xc4, 0x57, 0x10, 0xc3, 0x57, 0xb1};
	check("siemens arrows, deflated", scan("s3", three, sizeof(three), NULL, true),
	      JAVA_KEYSCAN_SIEMENS_KEYS);
	check("siemens arrows, stored", scan("s3s", three, sizeof(three), NULL, false),
	      JAVA_KEYSCAN_SIEMENS_KEYS);
	static const uint8_t two[] = {0x10, 0xc5, 0x57, 0x11, 0xff, 0xc4, 0x57, 0xb1};
	check("two arrows are not a set", scan("s2", two, sizeof(two), "com/siemens/mp/game/Light", true),
	      JAVA_KEYSCAN_SIEMENS_API);
	/* iconst_0; lookupswitch (pc 1, padded to 4) on -7 and -6; the Nokia API in a descriptor. */
	static const uint8_t nokia[] = {0x03, 0xab, 0, 0, 0, 0, 0, 0x1c, 0, 0, 0, 2, 0xff, 0xff, 0xff,
	                                0xf9, 0, 0, 0, 0x1c, 0xff, 0xff, 0xff, 0xfa, 0, 0, 0, 0x1c, 0xb1};
	check("nokia soft keys and api", scan("nk", nokia, sizeof(nokia),
	      "(Lcom/nokia/mid/ui/DirectGraphics;)V", true), JAVA_KEYSCAN_NOKIA_KEYS | JAVA_KEYSCAN_NOKIA_API);
	/* iconst_0; tableswitch -22..-20. */
	static const uint8_t moto[] = {0x03, 0xaa, 0, 0, 0, 0, 0, 0x1c, 0xff, 0xff, 0xff, 0xea, 0xff,
	                               0xff, 0xff, 0xec, 0, 0, 0, 0x1c, 0, 0, 0, 0x1c, 0, 0, 0, 0x1c, 0xb1};
	check("motorola keys, samsung api", scan("mt", moto, sizeof(moto), "com/samsung/util/AudioClip",
	      false), JAVA_KEYSCAN_MOTOROLA_KEYS | JAVA_KEYSCAN_SAMSUNG_API);
	static const uint8_t ret[] = {0xb1};
	check("a vendor name inside another word", scan("in", ret, sizeof(ret), "xcom/siemens/mp/Q",
	      true), 0);
	check("sony ericsson counts as nokia", scan("se", ret, sizeof(ret),
	      "com/sonyericsson/media/X", true), JAVA_KEYSCAN_NOKIA_API);
	check("missing jar", java_keyscan("/nonexistent/x.jar"), -ENOENT);
	const char *bad = "/tmp/keyscan-bad.jar";
	FILE *f = fopen(bad, "wb");
	fputs("not a zip at all, but long enough to look for an end record", f);
	fclose(f);
	check("not a jar", java_keyscan(bad), -EINVAL);
	remove(bad);
	printf("test_keyscan: %s\n", failed ? "FAILED" : "all passed");
	return failed != 0;
}
