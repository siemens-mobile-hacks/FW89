/* SPDX-License-Identifier: MIT */
/*
 * Installing Java programs from their .jar files (doc/java-games.md, "Installing a game"), on the
 * thread of a fop. POSIX only: test/host/apps/test_jarinst.c; install.c has the questions.
 *
 * A program goes into a folder of its own in a volume's Java folder, or takes the place of the same
 * program (one MIDlet-Name and vendor) wherever that is installed. Its file name stays then: its
 * saved data and settings belong to it. The new files are brought whole as "<name>.new" first, which
 * nothing lists; the old ones step aside as "<name> (2)" while the new ones get their names, and are
 * deleted last. So a failure or a power cut leaves the old program or both.
 */
#pragma once

#include <stdatomic.h>

#include <fw89/system/fop.h>
#include <fw89/system/jars.h>

enum {
	JARINST_DAMAGED = -EBADMSG,
	JARINST_NO_MIDLET = -ENOEXEC,
	JARINST_TWICE = -EALREADY,  /* an entry before it is the same program */
	JARINST_STUCK = -ETIMEDOUT, /* the old one runs and doesn't stop */
};

struct jarinst_item {
	char *jar, *jad; /* jad: NULL for none */
	char *name, *vendor, *version;
	uint64_t jar_bytes, jad_bytes;
	char *old, *old_version; /* the same program as it is installed, or NULL */
	char *at;                /* where it is now, once it is installed */
	int err;
	bool same; /* a .jad whose .jar is an entry too: nothing to do for it */
};

struct jarinst {
	struct fop_list *list; /* the .jar and .jad files chosen */
	struct jarinst_item *items; /* one for each */
	const char *roots[2]; /* the volumes with programs, NULL for none */
	const char *root;     /* where new ones go */
	unsigned good, replaces; /* programs that can be installed, and those of them that are */
	unsigned programs;       /* all but the "same" */
	unsigned installed;
	char old_left[FW89_JAVA_NAME_MAX + 1]; /* a replaced one that couldn't be deleted */
	atomic_int refs;
	/* The paths at work, off the thread's stack. */
	char dir[FW89_JAVA_PATH_MAX + 8], jar[FW89_JAVA_PATH_MAX + 8], jad[FW89_JAVA_PATH_MAX + 8];
	char new_jar[FW89_JAVA_PATH_MAX + 8], new_jad[FW89_JAVA_PATH_MAX + 8];
	char old_jar[FW89_JAVA_PATH_MAX + 8], old_jad[FW89_JAVA_PATH_MAX + 8];
};

/* It holds list. NULL without memory. */
struct jarinst *jarinst_new(struct fop_list *list);
struct jarinst *jarinst_hold(struct jarinst *j);
void jarinst_put(void *j); /* NULL is fine; also a fop's release */

/* Two jobs for fop_start_work, ctx a struct jarinst. jarinst_look says what the entries are and
   which programs are installed; an entry's own fault is in its err. jarinst_run installs the good
   ones; one that fails doesn't stop the others unless they would fail too. */
int jarinst_look(fop *op, void *ctx);
int jarinst_run(fop *op, void *ctx);

/* The bytes that go to the volume at root, in blocks of bsize. */
uint64_t jarinst_need(const struct jarinst *j, const char *root, uint64_t bsize);
