/* SPDX-License-Identifier: MIT */
/*
 * The Java programs on the phone and the card, for FW89's own apps (doc/java.md, "The programs on
 * the phone"): Apps lists, describes and uninstalls them, Java runs them. jars.c (apps/j2me) is
 * built into both; the java_* calls at the end are the image's (sdk/src/java.c),
 * which no package can use.
 */
#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/java.h>

#define JARS_MAX 128
#define JAR_TITLE_MAX 96

enum jar_kind { JAR_MIDLET, JAR_CLDC };

struct java_jar {
	char path[FW89_JAVA_PATH_MAX + 1];
	char name[FW89_JAVA_NAME_MAX + 1]; /* the file's, without ".jar": its options' and data's */
	char title[JAR_TITLE_MAX];         /* MIDlet-Name of the .jad, or name */
	char main[FW89_JAVA_MAIN_MAX + 1];
	uint8_t kind;
	bool folder; /* in a folder of its own inside one of the Java folders */
};

/* The .jad's path of a jar: the same name beside it. */
void jar_jad(const char *path, char *jad, size_t len);
/* Describes the jar at path by its .jad: at jad, or beside it (NULL). False when Java can't run a
   file of that name or path. */
bool jar_describe(struct java_jar *j, const char *path, const char *jad);
/*
 * The jars of the Java folders, or of dir and its folders when it isn't "", unsorted: how many, in
 * *out (free it), at most JARS_MAX, or a negative errno. card: the card is in; its Java folder is
 * made when it has none. Reads every .jad: for a thread. Stops early, with -ECANCELED, once *stop.
 */
int jars_scan(const char *dir, bool card, const atomic_bool *stop, struct java_jar **out);
/* The bytes of s that are whole UTF-8 characters and fit max; -1 when it isn't UTF-8. */
int jar_utf8(const char *s, size_t max);

/* Path i of what FW89 keeps for the jar at path: its record stores' folders and its options,
   which may not exist. 0, or -ENOENT past the last. */
int java_data_path(const char *path, unsigned i, char *out, size_t len);
/* The path of the jar that runs now; false when none does. */
bool java_running(char *path, size_t len);
/* Closes the Java app if it runs, which asks its program to stop. On the UI thread. */
void java_close(void);
/* Waits until the jar at path no longer runs, stopping it: for a thread. 0, or -ETIMEDOUT when it
   goes on. */
int java_end(const char *path);
