/* SPDX-License-Identifier: MIT */
/* The jars of the Java folders (fw89/system/jars.h). */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <fw89/fs.h>
#include <fw89/system/jars.h>

struct found {
	struct java_jar *jars;
	unsigned count, room;
	const atomic_bool *stop;
	int err;
};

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
	if (f)
		fclose(f);
	bool cldc = main_class[0] && strlen(main_class) <= FW89_JAVA_MAIN_MAX;
	const char *cls = cldc ? main_class : midlet_class;
	j->kind = cldc ? JAR_CLDC : JAR_MIDLET;
	if (strlen(cls) <= FW89_JAVA_MAIN_MAX)
		strcpy(j->main, cls);
}

bool jar_describe(struct java_jar *j, const char *path, const char *jad) {
	const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	size_t n = strlen(base);
	char beside[FW89_JAVA_PATH_MAX + 1];
	memset(j, 0, sizeof(*j));
	if (path[0] != '/' || strlen(path) > FW89_JAVA_PATH_MAX || n < 5 || n > FW89_JAVA_NAME_MAX ||
	        strcasecmp(base + n - 4, ".jar") != 0)
		return false;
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

/* Where suites are found besides FW89_JAVA_DIR (doc/java-games.md): FW89's folder on the card,
   and the stock firmware's folders, the SGOLD2 phones' Games and Applications and the SGOLD
   phones' Java/jam ones. Each is a folder whose name matches ignoring
   case (the card's FAT matches long names exactly). A suite is a folder of its own there
   ("Java/Chess/Chess.jar" and its .jad), or a jar right in it. */
static const struct {
	const char *root, *name;
} stock_dirs[] = {
        {FW89_DIR_CARD, FW89_JAVA_FOLDER}, {FW89_DIR_DATA, "Games"}, {FW89_DIR_DATA, "Applications"},
        {FW89_DIR_CARD, "Games"}, {FW89_DIR_CARD, "Applications"},
#ifdef FW89_SGOLD_FULL
        {FW89_DIR_DATA "/Java/jam", "Applications"}, {FW89_DIR_DATA "/Java/jam", "Games"},
#endif
};

/* root has a folder called name, ignoring case. */
static bool has_folder(const char *root, const char *name) {
	DIR *d = opendir(root);
	struct dirent *e;
	bool found = false;
	while (d && !found && (e = readdir(d)) != NULL)
		found = strcasecmp(e->d_name, name) == 0;
	if (d)
		closedir(d);
	return found;
}

static bool going_on(const struct found *f) {
	return !f->err && f->count < JARS_MAX && !(f->stop && atomic_load(f->stop));
}

static void add_jar(struct found *f, const char *path, bool folder) {
	if (f->count == f->room) {
		unsigned room = f->room ? f->room * 2 : 16;
		struct java_jar *more = realloc(f->jars, room * sizeof(*more));
		if (!more) {
			f->err = -ENOMEM;
			return;
		}
		f->jars = more;
		f->room = room;
	}
	struct java_jar *j = &f->jars[f->count];
	if (jar_describe(j, path, NULL)) {
		j->folder = folder;
		f->count++;
	}
}

static void load_dir(struct found *f, const char *dir, bool folder) {
	DIR *d = opendir(dir);
	struct dirent *e;
	if (!d)
		return;
	while (going_on(f) && (e = readdir(d)) != NULL) {
		char path[FW89_JAVA_PATH_MAX + 1];
		size_t n = strlen(e->d_name);
		if (e->d_name[0] == '.' ||
		        (size_t)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= sizeof(path))
			continue;
		const char *ext = n >= 4 ? e->d_name + n - 4 : "";
		if (strcasecmp(ext, ".jar") == 0)
			add_jar(f, path, folder);
		else if (!folder && strcasecmp(ext, ".jad") != 0)
			/* Any other name may be a suite's folder; opendir() refuses a file. */
			load_dir(f, path, true);
	}
	closedir(d);
}

/* The suites of root's folders called name, ignoring case. */
static void load_named(struct found *f, const char *root, const char *name) {
	DIR *d = opendir(root);
	struct dirent *e;
	if (!d)
		return;
	while (going_on(f) && (e = readdir(d)) != NULL) {
		char dir[FW89_JAVA_PATH_MAX + 1];
		if (strcasecmp(e->d_name, name) == 0 &&
		        (size_t)snprintf(dir, sizeof(dir), "%s/%s", root, e->d_name) < sizeof(dir))
			load_dir(f, dir, false);
	}
	closedir(d);
}

int jars_scan(const char *dir, bool card, const atomic_bool *stop, struct java_jar **out) {
	struct found f = {.stop = stop};
	*out = NULL;
	if (dir[0]) {
		load_dir(&f, dir, false);
	} else {
		/* So that the place Java names for games is there (the phone's is javad's). */
		if (card && !has_folder(FW89_DIR_CARD, FW89_JAVA_FOLDER))
			mkdir(FW89_DIR_CARD "/" FW89_JAVA_FOLDER, 0755);
		load_dir(&f, FW89_JAVA_DIR, false);
		for (size_t i = 0; i < sizeof(stock_dirs) / sizeof(stock_dirs[0]); i++)
			load_named(&f, stock_dirs[i].root, stock_dirs[i].name);
	}
	if (!f.err && stop && atomic_load(stop))
		f.err = -ECANCELED;
	if (f.err) {
		free(f.jars);
		return f.err;
	}
	*out = f.jars;
	return (int)f.count;
}
