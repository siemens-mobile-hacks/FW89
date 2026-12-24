/* SPDX-License-Identifier: MIT */
/*
 * The colour scheme in use, the installed schemes and the choice between them (fw89/theme.h,
 * fw89/system/theme.h). An installed scheme is its .7cscheme file, as it came, in SCHEMES_DIR under
 * its id. The choice is kept as "ID/dark" or "ID/light" in the phone's settings; one that can't be
 * shown (its file is gone or damaged) leaves FW89's own look, and the setting as it is.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <safefile/safefile.h>

#include "ui/core.h"
#include "ui/scheme.h"

#ifndef SCHEMES_DIR /* the host tests' own */
#define SCHEMES_DIR FW89_VAR_SETTINGS "/themes"
#endif
#define SUFFIX   ".7cscheme"
#define PATH_LEN (sizeof(SCHEMES_DIR) + FW89_THEME_ID_MAX + sizeof(SUFFIX) + sizeof(".tmp"))

static struct {
	uint32_t palette[UI_C_COUNT];
	unsigned serial; /* 0 before the first palette */
	char id[FW89_THEME_ID_MAX];
	bool light;
} T;

static struct {
	lv_timer_t *timer; /* while a trial runs */
	uint32_t start;
	char before[UI_THEME_VARIANT_MAX];
	char *file; /* the new version of the scheme before, written when it is kept; or NULL */
	size_t size;
} trial;

struct installed {
	char id[FW89_THEME_ID_MAX];
	char name[sizeof(((struct fw89_theme_info *)0)->name)];
	unsigned modes;
};
static struct installed *list; /* sorted by id */
static unsigned nlist;
static bool listed;

/* --- The palette ---------------------------------------------------------------------------- */

static void use(const uint32_t *palette, const char *id, bool light) {
	memcpy(T.palette, palette, sizeof(T.palette));
	memmove(T.id, id, strlen(id) + 1); /* id may be T.id */
	T.light = light;
	T.serial++;
}

static void use_builtin(unsigned index, bool light) {
	ui_scheme_builtin_palette(index, light, T.palette);
	snprintf(T.id, sizeof(T.id), "%s", ui_scheme_builtin_id(index));
	T.light = light;
	T.serial++;
}

uint32_t ui_color_argb(enum ui_color c) {
	if (!T.serial)
		use_builtin(0, false);
	return T.palette[c];
}

bool ui_theme_plain(void) {
	int index = ui_scheme_builtin_find(T.id);
	return index >= 0 && ui_scheme_plain((unsigned)index);
}

unsigned ui_theme_serial(void) {
	return T.serial;
}

int fw89_theme_lookup(const char *token, uint32_t *argb) {
	int c = ui_scheme_token(token);
	if (c < 0)
		return c;
	*argb = ui_color_argb((enum ui_color)c);
	return 0;
}

/* --- Files ---------------------------------------------------------------------------------- */

static void file_path(char *buf, const char *id) {
	snprintf(buf, PATH_LEN, SCHEMES_DIR "/%s" SUFFIX, id);
}

/* The file's bytes, to be freed, or NULL with the error in *ret. */
static char *read_file(const char *path, size_t *size, int *ret) {
	struct stat st;
	char *buf = NULL;
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		*ret = -errno;
		return NULL;
	}
	*ret = 0;
	if (fstat(fd, &st) < 0)
		*ret = -errno;
	else if (!S_ISREG(st.st_mode) || st.st_size <= 0)
		*ret = -EBADMSG;
	else if (st.st_size > UI_SCHEME_FILE_MAX)
		*ret = -EFBIG;
	else if (!(buf = malloc((size_t)st.st_size)))
		*ret = -ENOMEM;
	size_t n = 0;
	while (!*ret && n < (size_t)st.st_size) {
		ssize_t got = read(fd, buf + n, (size_t)st.st_size - n);
		if (got > 0)
			n += (size_t)got;
		else if (got == 0 || errno != EINTR)
			*ret = got ? -errno : -EIO;
	}
	close(fd);
	if (*ret) {
		free(buf);
		return NULL;
	}
	*size = n;
	return buf;
}

/* The scheme in the file, to be freed, or NULL with the error in *ret. */
static struct ui_scheme *load(const char *path, int *ret) {
	size_t size;
	char *json = read_file(path, &size, ret);
	if (!json)
		return NULL;
	struct ui_scheme *s = malloc(sizeof(*s));
	*ret = s ? ui_scheme_parse(json, size, s) : -ENOMEM;
	free(json);
	if (*ret) {
		free(s);
		return NULL;
	}
	return s;
}

static bool valid(const char *path, void *ctx) {
	(void)ctx;
	int ret;
	struct ui_scheme *s = load(path, &ret);
	free(s);
	return s != NULL;
}

static struct ui_scheme *load_installed(const char *id, int *ret) {
	char path[PATH_LEN];
	file_path(path, id);
	*ret = safefile_recover(path, valid, NULL);
	if (*ret < 0)
		return NULL;
	struct ui_scheme *s = load(path, ret);
	if (s && strcmp(s->info.id, id)) {
		free(s);
		*ret = -EBADMSG;
		return NULL;
	}
	return s;
}

static int compare_installed(const void *a, const void *b) {
	return strcmp(((const struct installed *)a)->id, ((const struct installed *)b)->id);
}

/* The id in a file name of SCHEMES_DIR: "ID.7cscheme", or its .tmp of an update that was cut. */
static bool id_of(const char *name, char *id) {
	size_t n = strlen(name), suffix = strlen(SUFFIX), tmp = strlen(".tmp");
	if (n > tmp && !strcmp(name + n - tmp, ".tmp"))
		n -= tmp;
	if (n <= suffix || n - suffix >= FW89_THEME_ID_MAX || memcmp(name + n - suffix, SUFFIX, suffix))
		return false;
	memcpy(id, name, n - suffix);
	id[n - suffix] = '\0';
	return true;
}

static void refresh(void) {
	if (listed)
		return;
	free(list);
	list = NULL;
	nlist = 0;
	listed = true;
	DIR *d = opendir(SCHEMES_DIR);
	if (!d)
		return;
	struct installed *found = calloc(FW89_THEME_USER_MAX, sizeof(*found));
	unsigned n = 0;
	struct dirent *e;
	while (found && n < FW89_THEME_USER_MAX && (e = readdir(d))) {
		char id[FW89_THEME_ID_MAX];
		bool known = !id_of(e->d_name, id);
		for (unsigned i = 0; !known && i < n; i++)
			known = !strcmp(found[i].id, id);
		if (!known)
			strcpy(found[n++].id, id);
	}
	closedir(d);
	/* The files are read, and cut updates finished, once the directory is closed. */
	unsigned kept = 0;
	for (unsigned i = 0; i < n; i++) {
		int ret;
		struct ui_scheme *s = load_installed(found[i].id, &ret);
		if (!s) {
			printf("theme: %s: error %d\n", found[i].id, ret);
			continue;
		}
		struct installed *in = &found[kept++];
		strcpy(in->id, s->info.id);
		strcpy(in->name, s->info.name);
		in->modes = s->info.modes;
		free(s);
	}
	if (kept) {
		qsort(found, kept, sizeof(*found), compare_installed);
		struct installed *fit = realloc(found, kept * sizeof(*found));
		list = fit ? fit : found;
		nlist = kept;
	} else {
		free(found);
	}
}

static const struct installed *installed_at(unsigned index) {
	refresh();
	index -= ui_scheme_builtins();
	return index < nlist ? &list[index] : NULL;
}

/* --- The schemes ---------------------------------------------------------------------------- */

bool fw89_theme_builtin(unsigned index) {
	return index < ui_scheme_builtins();
}

unsigned fw89_theme_scheme_count(void) {
	refresh();
	return ui_scheme_builtins() + nlist;
}

const char *fw89_theme_scheme_id(unsigned index) {
	if (fw89_theme_builtin(index))
		return ui_scheme_builtin_id(index);
	const struct installed *in = installed_at(index);
	return in ? in->id : NULL;
}

const char *fw89_theme_scheme_name(unsigned index) {
	if (fw89_theme_builtin(index)) {
		const char *name = ui_scheme_builtin_name(index);
		return strchr(name, '.') ? ui_tr(name) : name;
	}
	const struct installed *in = installed_at(index);
	return in ? in->name : NULL;
}

unsigned fw89_theme_modes(unsigned index) {
	if (fw89_theme_builtin(index))
		return FW89_THEME_DARK | FW89_THEME_LIGHT;
	const struct installed *in = installed_at(index);
	return in ? in->modes : 0;
}

int fw89_theme_find(const char *id) {
	int builtin = ui_scheme_builtin_find(id);
	if (builtin >= 0)
		return builtin;
	refresh();
	for (unsigned i = 0; i < nlist; i++)
		if (!strcmp(list[i].id, id))
			return (int)(ui_scheme_builtins() + i);
	return -ENOENT;
}

int fw89_theme_info(unsigned index, struct fw89_theme_info *info) {
	const char *id = fw89_theme_scheme_id(index);
	if (!id)
		return -ENOENT;
	if (fw89_theme_builtin(index)) {
		memset(info, 0, sizeof(*info));
		snprintf(info->id, sizeof(info->id), "%s", id);
		snprintf(info->name, sizeof(info->name), "%s", fw89_theme_scheme_name(index));
		info->modes = FW89_THEME_DARK | FW89_THEME_LIGHT;
		return 0;
	}
	int ret;
	struct ui_scheme *s = load_installed(id, &ret);
	if (!s)
		return ret;
	*info = s->info;
	free(s);
	return 0;
}

unsigned fw89_theme_selected(bool *light) {
	ui_color_argb(0);
	if (light)
		*light = T.light;
	int index = fw89_theme_find(T.id);
	return index < 0 ? 0 : (unsigned)index;
}

/* --- The choice ----------------------------------------------------------------------------- */

static int show(const char *id, bool light) {
	int builtin = ui_scheme_builtin_find(id);
	if (builtin >= 0) {
		use_builtin((unsigned)builtin, light);
		return 0;
	}
	int ret;
	struct ui_scheme *s = load_installed(id, &ret);
	if (!s)
		return ret;
	if (s->info.modes & 1u << light)
		use(s->palette[light], id, light);
	else
		ret = -ENOENT;
	free(s);
	return ret < 0 ? ret : 0;
}

static void variant_text(char *buf) {
	snprintf(buf, UI_THEME_VARIANT_MAX, "%s/%s", T.id, T.light ? "light" : "dark");
}

int ui_theme_show(const char *variant) {
	const char *slash = strrchr(variant, '/');
	char id[FW89_THEME_ID_MAX];
	bool light = slash && !strcmp(slash, "/light");
	if (!slash || slash - variant >= (ptrdiff_t)sizeof(id) || (!light && strcmp(slash, "/dark")))
		return -EINVAL;
	memcpy(id, variant, (size_t)(slash - variant));
	id[slash - variant] = '\0';
	return show(id, light);
}

void ui_theme_load(const char *variant) {
	int ret = ui_theme_show(variant);
	if (ret < 0)
		printf("theme: %s: error %d\n", variant, ret);
}

static void trial_end(void) {
	if (trial.timer)
		lv_timer_delete(trial.timer);
	trial.timer = NULL;
	free(trial.file);
	trial.file = NULL;
}

static int keep(void) {
	char variant[UI_THEME_VARIANT_MAX];
	variant_text(variant);
	return ui_theme_store(variant);
}

int fw89_theme_apply(unsigned index, bool light) {
	const char *id = fw89_theme_scheme_id(index);
	if (!id)
		return -ENOENT;
	int ret = show(id, light);
	if (ret < 0)
		return ret;
	trial_end();
	ret = keep();
	ui_rebuild_all();
	return ret;
}

int fw89_theme_reset(void) {
	return fw89_theme_apply(0, false);
}

void fw89_theme_cancel(void) {
	if (!trial.timer)
		return;
	trial_end();
	if (ui_theme_show(trial.before) < 0)
		use_builtin(0, false);
	ui_rebuild_all();
}

static void trial_over(lv_timer_t *t) {
	(void)t;
	fw89_theme_cancel();
}

/* The colours in use are on trial from now on, instead of "before" or of what an earlier trial
   goes back to. */
static void trial_start(const char *before) {
	if (!trial.timer) {
		strcpy(trial.before, before);
		trial.timer = lv_timer_create(trial_over, FW89_THEME_TRIAL_S * 1000, NULL);
	}
	lv_timer_reset(trial.timer);
	trial.start = ui_ms();
	free(trial.file);
	trial.file = NULL;
	ui_rebuild_all();
}

int fw89_theme_trial(unsigned index, bool light) {
	const char *id = fw89_theme_scheme_id(index);
	char before[UI_THEME_VARIANT_MAX];
	if (!id)
		return -ENOENT;
	ui_color_argb(0);
	variant_text(before);
	int ret = show(id, light);
	if (ret < 0)
		return ret;
	trial_start(before);
	return 0;
}

static int write_installed(const char *id, const char *json, size_t size) {
	char to[PATH_LEN];
	file_path(to, id);
	int ret = safefile_mkdirs(SCHEMES_DIR);
	if (ret >= 0)
		ret = safefile_replace(to, json, size);
	listed = false;
	return ret;
}

int fw89_theme_keep(void) {
	if (!trial.timer)
		return -ENOENT;
	int ret = trial.file ? write_installed(T.id, trial.file, trial.size) : 0;
	if (ret >= 0)
		ret = keep();
	if (ret < 0)
		fw89_theme_cancel();
	else
		trial_end();
	return ret;
}

unsigned fw89_theme_trial_seconds(void) {
	uint32_t passed = ui_ms() - trial.start, all = FW89_THEME_TRIAL_S * 1000;
	return !trial.timer ? 0 : passed >= all ? 1 : (all - passed + 999) / 1000;
}

/* --- Installing ----------------------------------------------------------------------------- */

int fw89_theme_file_info(const char *path, struct fw89_theme_info *info) {
	int ret;
	struct ui_scheme *s = load(path, &ret);
	if (s)
		*info = s->info;
	free(s);
	return ret;
}

/* Whether the scheme is the one shown after a restart, whatever is on trial; its variant in kept. */
static bool is_kept(const char *id, char *kept) {
	size_t n = strlen(id);
	ui_color_argb(0);
	if (trial.timer)
		strcpy(kept, trial.before);
	else
		variant_text(kept);
	return !strncmp(kept, id, n) && kept[n] == '/';
}

int fw89_theme_install(const char *path) {
	size_t size;
	int ret;
	char *json = read_file(path, &size, &ret);
	if (!json)
		return ret;
	char *copy = malloc(size);
	struct ui_scheme *s = malloc(sizeof(*s));
	ret = -ENOMEM;
	if (copy && s) {
		memcpy(copy, json, size);
		ret = ui_scheme_parse(copy, size, s);
	}
	free(copy);
	char kept[UI_THEME_VARIANT_MAX];
	if (!ret && is_kept(s->info.id, kept) && fw89_theme_find(s->info.id) >= 0) {
		/* The old file is the way back until the new colours are confirmed. */
		bool light = strcmp(s->info.id, T.id) ? !strcmp(strrchr(kept, '/'), "/light") : T.light;
		if (!(s->info.modes & 1u << light))
			light = !light;
		use(s->palette[light], s->info.id, light);
		trial_start(kept);
		trial.file = json;
		trial.size = size;
		free(s);
		return 0;
	}
	if (!ret && fw89_theme_find(s->info.id) < 0 && nlist >= FW89_THEME_USER_MAX)
		ret = -ENOSPC;
	if (!ret)
		ret = write_installed(s->info.id, json, size);
	if (ret >= 0 && !strcmp(s->info.id, T.id)) {
		if (show(T.id, T.light) < 0)
			ret = fw89_theme_reset();
		else
			ui_rebuild_all();
	}
	free(s);
	free(json);
	return ret < 0 ? ret : 0;
}

int fw89_theme_export(unsigned index, const char *folder, char *path, size_t len) {
	const struct installed *in = installed_at(index);
	if (fw89_theme_builtin(index) || !in)
		return -ENOENT;
	char from[PATH_LEN];
	size_t size;
	int ret, fd = -1;
	file_path(from, in->id);
	char *json = read_file(from, &size, &ret);
	if (!json)
		return ret;
	for (unsigned n = 1; fd < 0 && n < 100; n++) {
		char number[8] = "";
		if (n > 1)
			snprintf(number, sizeof(number), "-%u", n);
		if ((size_t)snprintf(path, len, "%s/%s%s" SUFFIX, folder, in->id, number) >= len) {
			errno = ENAMETOOLONG;
			break;
		}
		fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
		if (fd < 0 && errno != EEXIST)
			break;
	}
	ret = fd < 0 ? -errno : 0;
	for (size_t at = 0; !ret && at < size;) {
		ssize_t put = write(fd, json + at, size - at);
		if (put > 0)
			at += (size_t)put;
		else if (put == 0 || errno != EINTR)
			ret = put ? -errno : -EIO;
	}
	if (fd >= 0) {
		if (close(fd) < 0 && !ret)
			ret = -errno;
		if (ret)
			unlink(path);
	}
	free(json);
	return ret;
}

int fw89_theme_delete(unsigned index) {
	const struct installed *in = installed_at(index);
	if (fw89_theme_builtin(index))
		return -EPERM;
	if (!in)
		return -ENOENT;
	char path[PATH_LEN];
	file_path(path, in->id);
	if (!strcmp(in->id, T.id)) {
		int ret = fw89_theme_reset();
		if (ret < 0)
			return ret;
	}
	if (unlink(path) < 0)
		return -errno;
	listed = false;
	return 0;
}
