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
#include <unistd.h>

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
	uint8_t b[300 * 1024];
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
static void class_method(struct buf *c, const char *method, const char *desc, const uint8_t *code,
        size_t code_len, const char *vendor) {
	const char *utf[] = {"T", "java/lang/Object", "Code", method, desc, vendor ? vendor : "x"};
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

static void class_file(struct buf *c, const uint8_t *code, size_t code_len, const char *vendor) {
	class_method(c, "m", "()V", code, code_len, vendor);
}

/*
 * A class "self" extending "super" whose constant pool refers to the method name with the
 * descriptor desc of the class "on" (a Methodref, as invokevirtual names it).
 */
static void ref_class(struct buf *c, const char *self, const char *super, const char *on,
        const char *name, const char *desc) {
	const char *utf[] = {self, super, on, name, desc};
	u32(c, 0xcafebabe);
	u16(c, 3);
	u16(c, 45);
	u16(c, 11); /* 1..5 Utf8, 6..8 the classes, 9 the NameAndType, 10 the Methodref */
	for (int i = 0; i < 5; i++) {
		u8(c, 1);
		u16(c, (unsigned)strlen(utf[i]));
		bytes(c, utf[i], strlen(utf[i]));
	}
	for (unsigned i = 1; i <= 3; i++) {
		u8(c, 7);
		u16(c, i);
	}
	u8(c, 12);
	u16(c, 4);
	u16(c, 5);
	u8(c, 10);
	u16(c, 8);
	u16(c, 9);
	u16(c, 0x21);
	u16(c, 6);
	u16(c, 7);
	u16(c, 0); /* interfaces */
	u16(c, 0); /* fields */
	u16(c, 0); /* methods */
	u16(c, 0); /* class attributes */
}

/* A jar of the classes cls[0..count) (at most 4) as names[k].class, or C0.class, C1.class...
   without names, deflated or stored; its path. */
static const char *jar_named(const char *name, const struct buf *const *cls,
        const char *const *names, unsigned count, bool deflate) {
	static char path[256];
	snprintf(path, sizeof(path), "%s/keyscan-%s.jar", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", name);
	static struct buf z;
	z.n = 0;
	size_t local[4], size[4];
	char entry[4][64];
	for (unsigned k = 0; k < count; k++) {
		unsigned char *data = (unsigned char *)cls[k]->b;
		size[k] = cls[k]->n;
		unsigned char *packed = NULL;
		if (deflate) {
			LodePNGCompressSettings set;
			lodepng_compress_settings_init(&set);
			size[k] = 0; /* lodepng_deflate appends to out[0..size) */
			if (lodepng_deflate(&packed, &size[k], cls[k]->b, cls[k]->n, &set) != 0)
				abort();
			data = packed;
		}
		if (names)
			snprintf(entry[k], sizeof(entry[k]), "%s.class", names[k]);
		else
			snprintf(entry[k], sizeof(entry[k]), "C%u.class", k);
		unsigned nlen = (unsigned)strlen(entry[k]);
		local[k] = z.n;
		le32(&z, 0x04034b50);
		le16(&z, 20);
		le16(&z, 0);
		le16(&z, deflate ? 8 : 0);
		le32(&z, 0);
		le32(&z, 0); /* crc: keyscan does not check it */
		le32(&z, (uint32_t)size[k]);
		le32(&z, (uint32_t)cls[k]->n);
		le16(&z, nlen);
		le16(&z, 0);
		bytes(&z, entry[k], nlen);
		bytes(&z, data, size[k]);
		free(packed);
	}
	size_t dir = z.n;
	for (unsigned k = 0; k < count; k++) {
		unsigned nlen = (unsigned)strlen(entry[k]);
		le32(&z, 0x02014b50);
		le16(&z, 20);
		le16(&z, 20);
		le16(&z, 0);
		le16(&z, deflate ? 8 : 0);
		le32(&z, 0);
		le32(&z, 0);
		le32(&z, (uint32_t)size[k]);
		le32(&z, (uint32_t)cls[k]->n);
		le16(&z, nlen);
		le16(&z, 0);
		le16(&z, 0);
		le16(&z, 0);
		le16(&z, 0);
		le32(&z, 0);
		le32(&z, (uint32_t)local[k]);
		bytes(&z, entry[k], nlen);
	}
	size_t dir_len = z.n - dir;
	le32(&z, 0x06054b50);
	le16(&z, 0);
	le16(&z, 0);
	le16(&z, count);
	le16(&z, count);
	le32(&z, (uint32_t)dir_len);
	le32(&z, (uint32_t)dir);
	le16(&z, 0);
	FILE *f = fopen(path, "wb");
	if (!f || fwrite(z.b, 1, z.n, f) != z.n || fclose(f) != 0)
		abort();
	return path;
}

static const char *jar_of(
        const char *name, const struct buf *const *cls, unsigned count, bool deflate) {
	return jar_named(name, cls, NULL, count, deflate);
}

static const char *jar(const char *name, const struct buf *cls, bool deflate) {
	return jar_of(name, &cls, 1, deflate);
}

/* The scan of a jar of one ref_class "T". */
static int scan_ref(const char *name, const char *super, const char *on, const char *method,
        const char *desc) {
	struct buf c = {.n = 0};
	ref_class(&c, "T", super, on, method, desc);
	const char *p = jar(name, &c, true);
	int bits = java_keyscan(p, NULL);
	remove(p);
	return bits;
}

/* The scan of a jar of g/Mid extending base and g/Game extending g/Mid, whose reference is
   g/Game.method()I; g/Game comes first in the jar. */
static int scan_sub(const char *name, const char *base, const char *method) {
	static struct buf a, b;
	a.n = b.n = 0;
	ref_class(&a, "g/Mid", base, "java/lang/Object", "hashCode", "()I");
	ref_class(&b, "g/Game", "g/Mid", "g/Game", method, "()I");
	const struct buf *both[] = {&b, &a};
	const char *p = jar_of(name, both, 2, false);
	int bits = java_keyscan(p, NULL);
	remove(p);
	return bits;
}

/* Whether a jar whose class CLASS extends BASE, and has BASE too if in_jar, needs its own CLASS
   when FW89 has CLASS and, if in_fw89, BASE. */
static bool own_class(const char *class, const char *base, bool in_jar, bool in_fw89) {
	static struct buf c, b, fw[2];
	c.n = b.n = fw[0].n = fw[1].n = 0;
	ref_class(&c, class, base, "java/lang/Object", "hashCode", "()I");
	ref_class(&b, base, "java/lang/Object", "java/lang/Object", "hashCode", "()I");
	ref_class(&fw[0], class, "java/lang/Object", "java/lang/Object", "hashCode", "()I");
	ref_class(&fw[1], base, "java/lang/Object", "java/lang/Object", "hashCode", "()I");
	const char *const names[] = {class, base};
	char suite[256], platform[256];
	const struct buf *in_suite[] = {&c, &b}, *in_platform[] = {&fw[0], &fw[1]};
	snprintf(suite, sizeof(suite), "%s", jar_named("own", in_suite, names, in_jar ? 2 : 1, true));
	snprintf(platform, sizeof(platform), "%s",
	        jar_named("ownfw", in_platform, names, in_fw89 ? 2 : 1, false));
	java_keyscan(suite, platform);
	bool own = java_suite_class(class, strlen(class));
	/* None of a class the scan has found nothing about, nor after the run. */
	if (java_suite_class("com/nokia/mid/ui/FullCanva", 26) || java_suite_class(base, strlen(base)))
		failed++;
	java_suite_classes_clear();
	if (java_suite_class(class, strlen(class)))
		failed++;
	remove(suite);
	remove(platform);
	return own;
}

static int scan(const char *name, const uint8_t *code, size_t len, const char *vendor, bool deflate) {
	struct buf c = {.n = 0};
	class_file(&c, code, len, vendor);
	const char *p = jar(name, &c, deflate);
	int bits = java_keyscan(p, NULL);
	remove(p);
	return bits;
}

/* The scan of a jar of a class whose method(desc) has the code, and one with -6 and -7 in another. */
static int scan_handler(const char *method, const char *desc, const uint8_t *code, size_t len) {
	static const uint8_t data[] = {0x10, 0xfa, 0x57, 0x10, 0xf9, 0x57, 0xb1};
	struct buf a = {.n = 0}, b = {.n = 0};
	class_method(&a, method, desc, code, len, NULL);
	class_file(&b, data, sizeof(data), NULL);
	const struct buf *both[] = {&a, &b};
	const char *p = jar_of("kh", both, 2, true);
	int bits = java_keyscan(p, NULL);
	remove(p);
	return bits;
}

/* The scan of a jar whose one class has the byte at the offset damaged. */
static int scan_broken(const char *name, long at) {
	static const uint8_t ret[] = {0xb1};
	struct buf c = {.n = 0};
	class_file(&c, ret, sizeof(ret), NULL);
	const char *p = jar(name, &c, true);
	FILE *f = fopen(p, "r+b");
	if (!f || fseek(f, at, SEEK_SET) != 0 || fputc(0xff, f) == EOF || fclose(f) != 0)
		abort();
	int bits = java_keyscan(p, NULL);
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
	/* iload_1, iconst_m1, if_icmpne; iload_1, bipush -4, if_icmpeq: the Siemens soft keys when a
	   key method compares the key with them and has no other code. */
	static const uint8_t soft[] = {0x1b, 0x02, 0xa0, 0, 3, 0x1b, 0x10, 0xfc, 0x9f, 0, 3, 0xb1};
	const int both = JAVA_KEYSCAN_SIEMENS_KEYS | JAVA_KEYSCAN_NOKIA_KEYS;
	check("siemens soft keys in keyPressed", scan_handler("keyPressed", "(I)V", soft, sizeof(soft)),
	      both);
	check("... in keyReleased", scan_handler("keyReleased", "(I)V", soft, sizeof(soft)), both);
	check("... in another method", scan_handler("m", "(I)V", soft, sizeof(soft)),
	      JAVA_KEYSCAN_NOKIA_KEYS);
	check("... in another keyPressed", scan_handler("keyPressed", "(II)V", soft, sizeof(soft)),
	      JAVA_KEYSCAN_NOKIA_KEYS);
	static const uint8_t other[] = {0x02, 0x57, 0x10, 0xfc, 0x57, 0xb1};
	check("... not compared with the key", scan_handler("keyPressed", "(I)V", other, sizeof(other)),
	      JAVA_KEYSCAN_NOKIA_KEYS);
	static const uint8_t arrows[] = {0x1b, 0x02, 0x9f, 0, 3, 0x1b, 0x10, 0xfc, 0x9f, 0, 3,
	                                 0x1b, 0x10, 0xfe, 0x9f, 0, 3, 0xb1};
	check("nokia arrows in keyPressed", scan_handler("keyPressed", "(I)V", arrows, sizeof(arrows)),
	      JAVA_KEYSCAN_NOKIA_KEYS);
	/* iload_1; tableswitch -4..-1: the arrows again. */
	static const uint8_t table[] = {0x1b, 0xaa, 0, 0, 0, 0, 0, 0x1f, 0xff, 0xff, 0xff, 0xfc,
	                                0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0x1f, 0, 0, 0, 0x1f, 0, 0, 0,
	                                0x1f, 0, 0, 0, 0x1f, 0xb1};
	check("... in a table", scan_handler("keyPressed", "(I)V", table, sizeof(table)),
	      JAVA_KEYSCAN_NOKIA_KEYS);
	/* lookupswitch with 0x20000000 pairs: 8 * npairs wraps to 0 in 32 bits. */
	static const uint8_t huge[] = {0xab, 0, 0, 0, 0, 0, 0, 0x1c, 0x20, 0, 0, 0, 0xb1, 0, 0, 0};
	check("lookupswitch pair count past the code", scan("lh", huge, sizeof(huge), NULL, true), 0);
	static const uint8_t ret[] = {0xb1};
	check("a vendor name inside another word", scan("in", ret, sizeof(ret), "xcom/siemens/mp/Q",
	      true), 0);
	check("sony ericsson counts as nokia", scan("se", ret, sizeof(ret),
	      "com/sonyericsson/media/X", true), JAVA_KEYSCAN_NOKIA_API);
	check("multiple vendors in one descriptor", scan("mv", ret, sizeof(ret),
	      "([Lcom/samsung/X;Lcom/motorola/Y;)Lcom/siemens/mp/Z;", true),
	      JAVA_KEYSCAN_SAMSUNG_API | JAVA_KEYSCAN_MOTOROLA_API | JAVA_KEYSCAN_SIEMENS_API);
	check("partial vendor prefix", scan("pv", ret, sizeof(ret), "Lcom/nokia/mid", false), 0);
	/* D74: whether the suite asks a canvas for its size. */
	const char *canvas = "javax/microedition/lcdui/Canvas", *object = "java/lang/Object";
	check("Canvas.getWidth asks for the size", scan_ref("cw", object, canvas, "getWidth", "()I"),
	      JAVA_KEYSCAN_SCREEN_SIZE);
	check("Displayable.getHeight asks", scan_ref("dh", object,
	      "javax/microedition/lcdui/Displayable", "getHeight", "()I"), JAVA_KEYSCAN_SCREEN_SIZE);
	check("GameCanvas.getHeight on itself asks", scan_ref("gc",
	      "javax/microedition/lcdui/game/GameCanvas", "T", "getHeight", "()I"),
	      JAVA_KEYSCAN_SCREEN_SIZE);
	check("FullCanvas subclass asks", scan_ref("fc", "com/nokia/mid/ui/FullCanvas", "T",
	      "getWidth", "()I"), JAVA_KEYSCAN_SCREEN_SIZE | JAVA_KEYSCAN_NOKIA_API);
	check("Siemens GameCanvas subclass asks", scan_ref("sg", "com/siemens/mp/color_game/GameCanvas",
	      "T", "getHeight", "()I"), JAVA_KEYSCAN_SCREEN_SIZE | JAVA_KEYSCAN_SIEMENS_API);
	check("Image.getWidth does not", scan_ref("iw", object, "javax/microedition/lcdui/Image",
	      "getWidth", "()I"), 0);
	check("a Sprite subclass's getWidth does not", scan_ref("sp",
	      "javax/microedition/lcdui/game/Sprite", "T", "getWidth", "()I"), 0);
	check("another descriptor does not", scan_ref("ds", object, canvas, "getWidth", "(I)I"), 0);
	check("another name does not", scan_ref("nm", object, canvas, "getClipWidth", "()I"), 0);
	check("a canvas through the jar's own superclass asks", scan_sub("sub", canvas, "getHeight"),
	      JAVA_KEYSCAN_SCREEN_SIZE);
	check("an object through the jar's own superclass does not", scan_sub("subo", object,
	      "getWidth"), 0);
	/* Which copies of a vendor's classes the game needs instead of FW89's. */
	const char *full = "com/nokia/mid/ui/FullCanvas";
	check("a vendor's class on a class only the jar has", own_class(full, "g/Fit", true, false),
	        true);
	check("... which is of the vendor's by name",
	        own_class(full, "com/nokia/mid/ui/Fit", true, false), true);
	check("a vendor's class on one FW89 has too",
	        own_class(full, "com/nokia/mid/ui/Base", true, true), false);
	check("an empty copy", own_class("com/nokia/mid/sound/Sound", object, false, false), false);
	check("a platform's class", own_class("javax/microedition/lcdui/Canvas", "g/Fit", true, false),
	        false);
	/* What a class that can't be read refers to isn't known: the whole screen. */
	check("a class with a bad local header", scan_broken("bl", 0), JAVA_KEYSCAN_SCREEN_SIZE);
	check("a class that does not inflate", scan_broken("bi", 30 + 8), JAVA_KEYSCAN_SCREEN_SIZE);
	static struct buf big;
	class_file(&big, ret, sizeof(ret), NULL);
	big.n = 256 * 1024 + 1;
	const char *p = jar("big", &big, true);
	check("a class too large to read", java_keyscan(p, NULL), JAVA_KEYSCAN_SCREEN_SIZE);
	remove(p);
	check("missing jar", java_keyscan("/nonexistent/x.jar", NULL), -ENOENT);
	char bad[64];
	snprintf(bad, sizeof(bad), "/tmp/keyscan-bad-%ld.jar", (long)getpid());
	FILE *f = fopen(bad, "wb");
	fputs("not a zip at all, but long enough to look for an end record", f);
	fclose(f);
	check("not a jar", java_keyscan(bad, NULL), -EINVAL);
	remove(bad);
	printf("test_keyscan: %s\n", failed ? "FAILED" : "all passed");
	return failed != 0;
}
