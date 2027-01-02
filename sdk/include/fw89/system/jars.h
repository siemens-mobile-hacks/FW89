/* SPDX-License-Identifier: MIT */
/*
 * The Java programs on the phone and the card, for FW89's own apps (doc/java.md, "The programs on
 * the phone"): Apps lists, describes and uninstalls them, Java runs them. jar_* and jars_walk()
 * (sdk/src/jar.c) are built into the image and into the j2me package; the list (sdk/src/jars.c),
 * the icons (sdk/src/jar_icon.c, jar_icons.c) and the java_* calls (sdk/src/java.c) are the
 * image's, which no package can use.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/system/java.h>

#define JARS_MAX      512 /* on the phone, and as many on the card */
#define JAR_TITLE_MAX 96

enum jar_kind { JAR_MIDLET, JAR_CLDC };

struct java_jar {
	char path[FW89_JAVA_PATH_MAX + 1];
	char name[FW89_JAVA_NAME_MAX + 1]; /* the file's, without ".jar": its options' and data's */
	char title[JAR_TITLE_MAX];         /* MIDlet-Name of the .jad or the manifest, or name */
	char main[FW89_JAVA_MAIN_MAX + 1];
	uint8_t kind;
	bool folder; /* in a folder of its own inside one of the Java folders */
	bool titled; /* jar_describe(): title is the .jad's */
	bool unread; /* its .jad is there but couldn't be read */
	uint32_t stamp; /* another one for other files at the same path */
};

/* The .jad's path of a jar: the same name beside it. */
void jar_jad(const char *path, char *jad, size_t len);
/* The jar a .jad names, beside the .jad: the file name at the end of its MIDlet-Jar-URL (a
   download's URL or a local name), else the .jad's own name with .jar. False when neither is
   there. */
bool jar_of_jad(const char *jad, char *jar, size_t len);
/* Whether a jar at path is in one of the Java folders of the volume at root, where jars_walk()
   finds it. */
bool jar_in_folder(const char *path, const char *root);
/* Whether Java can run a file of that path and name. */
bool jar_runs(const char *path);
/* Describes the jar at path by its .jad: at jad, or beside it (NULL). False unless
   jar_runs(). */
bool jar_describe(struct java_jar *j, const char *path, const char *jad);
/* Calls found(ctx, path, folder) for every .jar in the Java folders of the volume at root, or in
   root and its folders when whole; anything but 0 it returns ends the walk. That, 0, or a negative
   errno when a folder can't be read (one that isn't there is empty). */
typedef int (*jar_found)(void *ctx, const char *path, bool folder);
int jars_walk(const char *root, bool whole, jar_found found, void *ctx);
/* The bytes of s that are whole UTF-8 characters and fit max; -1 when it isn't UTF-8. */
int jar_utf8(const char *s, size_t max);

/* The stamp of the jar at path and its .jad, that of java_jar; false when the jar isn't there.
   *lately, if not NULL: one of them was written within the last seconds, so it could still change
   and keep its stamp. */
bool jar_stamp(const char *path, uint32_t *stamp, bool *lately);

/* A suite's own icon: named by the .jad or the manifest, read from the jar and decoded into at most
   box x box; a small one is grown by whole pixels. *px, w x h RGB565 and then as many bytes of
   alpha, is the caller's to free. 0 or a negative errno. It takes up to half a second: for a
   thread. */
int jar_icon(const char *path, const char *jad, unsigned box, uint16_t **px, uint16_t *w,
        uint16_t *h);

/*
 * The icons that were decoded, kept in a file of FW89_VAR_CACHE for all who show them: at most 96,
 * each for a jar with its stamp and a box. Any thread.
 */
/* The kept icon, as jar_icon() has it, within about a millisecond: 0, with *px NULL for a program
   that has no usable one; -ENOENT when it isn't kept. stamp 0: that of the file last there. */
int jar_icons_get(const char *path, uint32_t stamp, unsigned box, uint16_t **px, uint16_t *w,
        uint16_t *h);
/* jar_icon() with the .jad beside the jar, and keeps the result. The file is written later, by a
   thread, once for all that come within two seconds of each other. */
int jar_icons_read(const char *path, unsigned box, uint16_t **px, uint16_t *w, uint16_t *h);
/* For tests: waits until the file is written, false after ms. */
bool jar_icons_wait(unsigned ms);

struct jar_info {
	char name[96], vendor[96], version[24]; /* "" for none */
};
/* What the .jad says of a suite, else its manifest. 0 or a negative errno. Any thread. */
int jar_info(const char *path, const char *jad, struct jar_info *out);
/* The same, and whether Java has something to run there: 0, -EBADMSG for a damaged jar, -ENOEXEC
   for one without a MIDlet or a Main-Class in its .jad, -ENOENT, -ENOMEM. jad may be NULL. */
int jar_suite(const char *path, const char *jad, struct jar_info *out);

/*
 * The list of them. It is in a file for the phone and one for the card (FW89_VAR_CACHE), so it is
 * complete as soon as someone asks. A thread compares it with the folders: at the start, when a
 * card comes, when files changed (<path/changed.h>, jars_changed()) and when Apps opens. It reads
 * the .jad of a new or changed jar only, then the manifest of those whose .jad has no name, and
 * announces another list with FW89_EVENT_LAUNCHABLES.
 */
struct jars_part;
struct jars {
	const struct jars_part *part[2]; /* the phone's and the card's */
	unsigned n;
	uint32_t generation;
};
/* The list as it is now, in place of the one in *l, which starts as {0}. False, *l as it was, while
   the phone's or the card's was never read: then it is on its way. Any thread. */
bool jars_get(struct jars *l);
void jars_put(struct jars *l);
/* Whether jars_get() has another list than *l. */
bool jars_newer(const struct jars *l);
/* Program i, by path (the phone's first): all of it, or only its path, title or file name. */
void jars_at(const struct jars *l, unsigned i, struct java_jar *out);
const char *jars_path(const struct jars *l, unsigned i);
const char *jars_title(const struct jars *l, unsigned i, char name[FW89_JAVA_NAME_MAX + 1]);
/* Has the thread compare the list with the folders. Any thread. */
void jars_check(void);
/* The same as Apps opens: a card without programs also gets the folder for them. */
void jars_open(void);
/* The same if path is in or above a Java folder. */
void jars_changed(const char *path);
/* The jar at path was deleted: it leaves the list at once. */
void jars_gone(const char *path);
/* The card came (its storaged id) or went. */
void jars_card(bool in, uint32_t id);
/* For tests: waits until the thread is done, false after ms; the volumes and the files' folder
   instead of /data, /card and FW89_VAR_CACHE; the jars from dir and its folders instead ("" for the
   usual ones). */
bool jars_wait(unsigned ms);
void jars_roots(const char *phone, const char *card, const char *cache);
void jars_dir(const char *dir);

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
