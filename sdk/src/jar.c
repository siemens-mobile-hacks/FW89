/* SPDX-License-Identifier: MIT */
/* A Java program's files and where they are (fw89/system/jars.h). In the image and in the j2me
   package. */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <fw89/fs.h>
#include <fw89/system/jars.h>

void jar_jad(const char *path, char *jad, size_t len) {
	snprintf(jad, len, "%s", path);
	size_t n = strlen(jad);
	if (n)
		jad[n - 1] = jad[n - 1] == 'R' ? 'D' : 'd';
}

int jar_utf8(const char *s, size_t max) {
	size_t n = 0;
	while (s[n]) {
		unsigned char c = (unsigned char)s[n];
		size_t k = c < 0x80                ? 1
		           : c >= 0xC2 && c < 0xE0 ? 2
		           : (c & 0xF0) == 0xE0    ? 3
		           : c >= 0xF0 && c < 0xF5 ? 4
		                                   : 0;
		if (!k)
			return -1;
		if (n + k > max)
			break;
		for (size_t i = 1; i < k; i++) {
			if (!s[n + i])
				return (int)n;
			if (((unsigned char)s[n + i] & 0xC0) != 0x80)
				return -1;
		}
		n += k;
	}
	return (int)n;
}

/* The kind, the main class and the title from the .jad (none: a MIDlet suite). */
static void read_jad(struct java_jar *j, const char *jad) {
	char line[128];
	errno = 0;
	FILE *f = fopen(jad, "r");
	/* Main-Class makes a CLDC program of the jar, wherever it stands in the file; the
	   class of MIDlet-1 is shown for a MIDlet suite. */
	char main_class[FW89_JAVA_MAIN_MAX + 2] = "", midlet_class[FW89_JAVA_MAIN_MAX + 2] = "";
	/* Bound the scan even for a descriptor with no newlines or with embedded NULs. */
	for (unsigned i = 0; f && i < 256 && fgets(line, sizeof(line), f); i++) {
		char *value = strchr(line, ':');
		if (!value)
			continue;
		*value++ = 0;
		while (*value == ' ')
			value++;
		value[strcspn(value, "\r\n")] = 0;
		if (strcmp(line, "Main-Class") == 0) {
			snprintf(main_class, sizeof(main_class), "%s", value);
		} else if (strcmp(line, "MIDlet-Name") == 0) {
			int n = jar_utf8(value, sizeof(j->title) - 1);
			if (n > 0)
				snprintf(j->title, sizeof(j->title), "%.*s", n, value);
			if (n > 0 && value[n])
				strcpy(j->title + jar_utf8(j->title, sizeof(j->title) - 4), "…");
		} else if (strcmp(line, "MIDlet-1") == 0 && !midlet_class[0]) {
			char *cls = strrchr(value, ',');
			if (cls)
				snprintf(midlet_class, sizeof(midlet_class), "%s", cls + 1 + strspn(cls + 1, " "));
		}
	}
	j->unread = f ? ferror(f) != 0 : errno != ENOENT;
	if (f)
		fclose(f);
	bool cldc = main_class[0] && strlen(main_class) <= FW89_JAVA_MAIN_MAX;
	const char *cls = cldc ? main_class : midlet_class;
	j->kind = cldc ? JAR_CLDC : JAR_MIDLET;
	if (strlen(cls) <= FW89_JAVA_MAIN_MAX)
		strcpy(j->main, cls);
}

bool jar_runs(const char *path) {
	const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	size_t n = strlen(base);
	return path[0] == '/' && strlen(path) <= FW89_JAVA_PATH_MAX && n >= 5 &&
	       n <= FW89_JAVA_NAME_MAX && strcasecmp(base + n - 4, ".jar") == 0;
}

bool jar_describe(struct java_jar *j, const char *path, const char *jad) {
	char beside[FW89_JAVA_PATH_MAX + 1];
	memset(j, 0, sizeof(*j));
	if (!jar_runs(path))
		return false;
	const char *base = strrchr(path, '/') + 1;
	size_t n = strlen(base);
	strcpy(j->path, path);
	memcpy(j->name, base, n - 4);
	if (!jad) {
		jar_jad(path, beside, sizeof(beside));
		jad = beside;
	}
	read_jad(j, jad);
	if (!j->title[0])
		strcpy(j->title, j->name);
	return true;
}

/* Where suites are found besides the folder Java (doc/java-games.md): the stock firmware's folders,
   the SGOLD2 phones' Games and Applications and the SGOLD phones' Java/jam ones. Names match
   ignoring case (the card's FAT matches long names exactly). A suite is a folder of its own there
   ("Java/Chess/Chess.jar" and its .jad), or a jar right in it. */
static const struct {
	const char *in, *name;
} folders[] = {
        {"", FW89_JAVA_FOLDER},
        {"", "Games"},
        {"", "Applications"},
#ifdef FW89_SGOLD_FULL
        {"/" FW89_JAVA_FOLDER "/jam", "Applications"},
        {"/" FW89_JAVA_FOLDER "/jam", "Games"},
#endif
};

struct walk {
	jar_found found;
	void *ctx;
};

/* The next name in d, NULL at the end or for an error in *err. */
static struct dirent *next(DIR *d, int *err) {
	errno = 0;
	struct dirent *e = readdir(d);
	if (!e && errno && errno != ENOENT)
		*err = -errno;
	return e;
}

/* NULL, with 0 in *err when there is no such folder. */
static DIR *open_folder(const char *path, int *err) {
	DIR *d = opendir(path);
	*err = d || errno == ENOENT || errno == ENOTDIR ? 0 : -errno;
	return d;
}

static int walk_dir(const struct walk *w, const char *dir, bool folder) {
	int err;
	DIR *d = open_folder(dir, &err);
	struct dirent *e;
	while (d && !err && (e = next(d, &err)) != NULL) {
		char path[FW89_JAVA_PATH_MAX + 1];
		size_t n = strlen(e->d_name);
		if (e->d_name[0] == '.' ||
		        (size_t)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= sizeof(path))
			continue;
		if (n >= 4 && strcasecmp(e->d_name + n - 4, ".jar") == 0)
			err = w->found(w->ctx, path, folder);
		else if (!folder && e->d_type != DT_REG)
			err = walk_dir(w, path, true);
	}
	if (d)
		closedir(d);
	return err;
}

int jars_walk(const char *root, bool whole, jar_found found, void *ctx) {
	const struct walk w = {found, ctx};
	int err = 0;
	if (whole)
		return walk_dir(&w, root, false);
	for (size_t i = 0; i < sizeof(folders) / sizeof(folders[0]) && !err; i++) {
		char in[FW89_JAVA_PATH_MAX + 1], dir[FW89_JAVA_PATH_MAX + 1];
		struct dirent *e;
		if ((size_t)snprintf(in, sizeof(in), "%s%s", root, folders[i].in) >= sizeof(in))
			return -ENAMETOOLONG;
		DIR *d = open_folder(in, &err);
		while (d && !err && (e = next(d, &err)) != NULL)
			if (strcasecmp(e->d_name, folders[i].name) == 0 &&
			        (size_t)snprintf(dir, sizeof(dir), "%s/%s", in, e->d_name) < sizeof(dir))
				err = walk_dir(&w, dir, false);
		if (d)
			closedir(d);
	}
	return err;
}
