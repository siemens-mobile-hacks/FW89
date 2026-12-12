/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <fw89/fw89.h>

#define LINE     512
#define PATH_CAP 256
#define ARGS     16
#define TR(key)  fw89_tr("terminal." key)

struct session {
	char cwd[PATH_CAP];
	char line[LINE], path[PATH_CAP], buf[4097];
	bool greeted;
};

#define CMD(name, min, max, usage) {#name, "terminal.cmd_" #name, usage, min, max}
static const struct command {
	const char *name, *help, *usage;
	unsigned min, max;
} commands[] = {CMD(help, 0, 1, "[command]"), CMD(pwd, 0, 0, ""), CMD(cd, 0, 1, "[dir]"),
        CMD(ls, 0, 1, "[dir]"), CMD(cat, 1, 1, "file"), CMD(df, 0, 1, "[dir]"),
        CMD(mkdir, 1, 1, "dir"), CMD(rmdir, 1, 1, "dir"), CMD(rm, 1, 1, "file"),
        CMD(echo, 0, ARGS - 1, "[text ...]"), CMD(date, 0, 0, ""), CMD(uptime, 0, 0, ""),
        CMD(ps, 0, 0, ""), CMD(free, 0, 0, ""), CMD(battery, 0, 0, ""), CMD(sys, 0, 0, ""),
        CMD(apps, 0, 0, ""), CMD(open, 1, 2, "id [arg]"), CMD(play, 0, 1, "[file]"),
        CMD(pause, 0, 0, ""), CMD(stop, 0, 0, ""), CMD(next, 0, 0, ""), CMD(prev, 0, 0, ""),
        CMD(now, 0, 0, ""), CMD(vol, 0, 1, "[0-15]"), CMD(clear, 0, 0, ""), CMD(exit, 0, 0, ""),
        CMD(fw89, 0, ARGS - 1, "[command ...]"), {0}};

static void print(fw89_screen *s, const char *fmt, ...) {
	char buf[640];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	fw89_term_print(s, buf);
}

static const char *error_text(int e) {
	switch (e) {
		case ENOENT:
			return TR("not_found");
		case EISDIR:
			return TR("is_folder");
		case ENOTDIR:
			return TR("not_folder");
		case ENOTEMPTY:
			return TR("not_empty");
		case EEXIST:
			return TR("exists");
		case EROFS:
		case EACCES:
			return TR("read_only");
		case ENAMETOOLONG:
			return TR("too_long");
		case EINVAL:
			return TR("invalid");
		case ENOSYS:
			return TR("not_supported");
		case ENOMEM:
			return TR("no_memory");
		case ENOSPC:
			return TR("no_space");
		case EBUSY:
			return TR("busy");
		default:
			return TR("io_error");
	}
}

/* Strip quotes in place. Reject the entire line before executing any command. */
static int split(char *p, char **argv) {
	int n = 0;
	char *dst = p;
	while (*p) {
		while (*p == ' ')
			p++;
		if (!*p)
			break;
		if (n == ARGS)
			return -EINVAL;
		argv[n++] = dst;
		bool quoted = false;
		while (*p) {
			char c = *p++;
			if (c == '"')
				quoted = !quoted;
			else if (c == ' ' && !quoted)
				break;
			else
				*dst++ = c;
		}
		if (quoted)
			return -EINVAL;
		*dst++ = 0;
	}
	return n;
}

static int resolve(struct session *t, const char *arg) {
	int rc = fw89_path_join(t->path, sizeof(t->path), t->cwd, arg);
	if (rc < 0)
		return rc;
	return fw89_path_within(t->path, FW89_DIR_DATA) || fw89_path_within(t->path, FW89_DIR_CARD) ||
	                       !strcmp(t->path, "/")
	               ? 0
	               : -EACCES;
}

static int files(fw89_screen *s, const char *cmd, const char *arg) {
	struct session *t = fw89_screen_ctx(s);
	int rc = resolve(t, arg);
	if (rc < 0)
		return rc;
	char *p = t->path;
	bool root = !strcmp(p, "/");
	if (!strcmp(cmd, "ls") || !strcmp(cmd, "cd")) {
		DIR *d = root ? NULL : opendir(p);
		if (!root && !d)
			return -errno;
		if (!strcmp(cmd, "cd"))
			strcpy(t->cwd, p);
		else if (root)
			fw89_term_print(s, "data/\ncard/\n");
		else {
			struct dirent *e;
			unsigned count = 0;
			while ((e = readdir(d))) {
				if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
					continue;
				if (++count > 128) {
					fw89_term_print(s, "…\n");
					break;
				}
				print(s, "%s%s\n", e->d_name, e->d_type == DT_DIR ? "/" : "");
			}
		}
		if (d)
			closedir(d);
		return 0;
	}
	if (!strcmp(cmd, "df")) {
		struct statvfs st;
		if (statvfs(p, &st) < 0)
			return -errno;
		char free_space[32], total[32];
		uint64_t unit = st.f_frsize ? st.f_frsize : st.f_bsize;
		fw89_format_size(free_space, sizeof(free_space), (uint64_t)st.f_bavail * unit);
		fw89_format_size(total, sizeof(total), (uint64_t)st.f_blocks * unit);
		print(s, "%s / %s\n", free_space, total);
		return 0;
	}
	if (root || !strcmp(p, FW89_DIR_DATA) || !strcmp(p, FW89_DIR_CARD))
		return -EISDIR;
	if (!strcmp(cmd, "mkdir"))
		return mkdir(p, 0777) < 0 ? -errno : 0;
	if (!strcmp(cmd, "rmdir")) {
		if (fw89_path_within(t->cwd, p))
			return -EBUSY;
		return rmdir(p) < 0 ? -errno : 0;
	}
	if (!strcmp(cmd, "rm"))
		return unlink(p) < 0 ? -errno : 0;
	if (!strcmp(cmd, "play"))
		return fw89_media_play_file(p);
	struct stat st;
	if (stat(p, &st) < 0)
		return -errno;
	if (!S_ISREG(st.st_mode))
		return -EISDIR;
	int fd = open(p, O_RDONLY);
	if (fd < 0)
		return -errno;
	ssize_t n = read(fd, t->buf, sizeof(t->buf) - 1);
	rc = n < 0 ? -errno : 0;
	close(fd);
	if (rc < 0)
		return rc;
	t->buf[n] = 0;
	fw89_term_print(s, t->buf);
	if (n < st.st_size)
		fw89_term_print(s, "…");
	fw89_term_print(s, "\n");
	return 0;
}

static const struct command *lookup(const char *name) {
	for (const struct command *c = commands; c->name; c++)
		if (!strcmp(name, c->name))
			return c;
	return NULL;
}

static int threads(fw89_screen *s) {
	DIR *d = opendir("/proc");
	if (!d)
		return -ENOSYS;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] < '0' || e->d_name[0] > '9')
			continue;
		char path[64], line[96];
		if (snprintf(path, sizeof(path), "/proc/%.10s/status", e->d_name) < 0)
			continue;
		FILE *f = fopen(path, "r");
		if (!f)
			continue;
		while (fgets(line, sizeof(line), f)) {
			if (strncmp(line, "Name:", 5))
				continue;
			print(s, "%s %s", e->d_name, line + 5 + strspn(line + 5, " \t"));
			break;
		}
		fclose(f);
	}
	closedir(d);
	return 0;
}

static int run(fw89_screen *s, const char *cmd, int n, char **args) {
	struct session *t = fw89_screen_ctx(s);
	const char *arg = n ? args[0] : "";
	if (!strcmp(cmd, "ps"))
		return threads(s);
	if (!strcmp(cmd, "free")) {
		FILE *f = fopen("/proc/meminfo", "r");
		if (!f)
			return -ENOSYS;
		size_t len = fread(t->buf, 1, sizeof(t->buf) - 1, f);
		t->buf[len] = 0;
		fclose(f);
		fw89_term_print(s, t->buf);
		return 0;
	}
	if (!strcmp(cmd, "help")) {
		if (n && !lookup(arg)) {
			print(s, "%s: %s\n", arg, TR("unknown"));
			return 0;
		}
		for (const struct command *c = commands; c->name; c++) {
			if (!n || !strcmp(c->name, arg))
				print(s, "%s%s%s - %s\n", c->name, *c->usage ? " " : "", c->usage,
				        fw89_tr(c->help));
		}
	} else if (!strcmp(cmd, "echo")) {
		for (int i = 0; i < n; i++)
			print(s, "%s%s", i ? " " : "", args[i]);
		fw89_term_print(s, "\n");
	} else if (!strcmp(cmd, "pwd"))
		print(s, "%s\n", t->cwd);
	else if (!strcmp(cmd, "clear"))
		fw89_term_clear(s);
	else if (!strcmp(cmd, "exit"))
		fw89_screen_pop(s);
	else if (!strcmp(cmd, "date")) {
		char date[64], clock[32];
		fw89_format_date(date, sizeof(date));
		fw89_format_clock(clock, sizeof(clock));
		print(s, "%s %s\n", date, clock);
	} else if (!strcmp(cmd, "uptime")) {
		unsigned long secs = fw89_ms() / 1000;
		print(s, "%lu:%02lu:%02lu\n", secs / 3600, secs / 60 % 60, secs % 60);
	} else if (!strcmp(cmd, "battery")) {
		struct fw89_status st;
		fw89_status_get(&st);
		print(s, "%u%% %u mV %s\n", st.battery, st.battery_mv, st.charging ? TR("charging") : "");
	} else if (!strcmp(cmd, "sys")) {
		struct fw89_device dev;
		fw89_device_info(&dev);
		print(s, "%s %s\nFW89 %s %s\n", dev.model, dev.chip, dev.version, dev.commit);
		static const char *const keys[] = {"terminal.set_language", "terminal.set_clock24h",
		        "terminal.set_timezone", "terminal.set_volume", "terminal.set_keytones",
		        "terminal.set_eq", "terminal.set_unplugged", "terminal.set_brightness",
		        "terminal.set_backlight", "terminal.set_autolock", "terminal.set_cp1251"};
		for (unsigned i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
			int32_t val;
			if (!fw89_sys_get(FW89_SYS_LANGUAGE + i, &val))
				print(s, "%s: %ld\n", fw89_tr(keys[i]), (long)val);
		}
	} else if (!strcmp(cmd, "apps")) {
		for (unsigned i = 0; i < fw89_app_count(); i++) {
			const struct fw89_app_def *app = fw89_app_at(i);
			print(s, "%s - %s %s\n", app->id, fw89_tr(app->name),
			        fw89_app_running(app->id) ? TR("running") : "");
		}
	} else if (!strcmp(cmd, "open"))
		return fw89_app_start(arg, n == 2 ? args[1] : NULL);
	else if (!strcmp(cmd, "vol")) {
		if (n) {
			char *end;
			long v = strtol(arg, &end, 10);
			if (end == arg || *end || v < 0 || v > FW89_VOLUME_MAX)
				return -EINVAL;
			return fw89_audio_set_volume(v);
		}
		print(s, "%u/%u\n", fw89_audio_volume(), FW89_VOLUME_MAX);
	} else if (!strcmp(cmd, "play") && !n)
		return fw89_media_play_pause();
	else if (!strcmp(cmd, "pause"))
		return fw89_audio_pause();
	else if (!strcmp(cmd, "stop"))
		return fw89_audio_stop();
	else if (!strcmp(cmd, "next"))
		return fw89_media_next();
	else if (!strcmp(cmd, "prev"))
		return fw89_media_prev();
	else if (!strcmp(cmd, "now")) {
		struct fw89_now now;
		int rc = fw89_media_now_cached(&now);
		if (rc < 0)
			return rc;
		print(s, "%lu/%lu %lu s\n", now.len ? (unsigned long)now.pos + 1 : 0,
		        (unsigned long)now.len, (unsigned long)now.position_ms / 1000);
		if (now.len && fw89_media_path(now.song, t->path, sizeof(t->path)) >= 0)
			print(s, "%s\n", t->path);
	} else
		return files(s, cmd, !n && !strcmp(cmd, "cd") ? FW89_DIR_DATA : arg);
	return 0;
}

static void submit(fw89_screen *s, const char *line) {
	struct session *t = fw89_screen_ctx(s);
	char *words[ARGS], **argv = words;
	if (strlen(line) >= LINE) {
		print(s, "%s\n", TR("too_long"));
		return;
	}
	strcpy(t->line, line);
	int n = split(t->line, argv);
	if (n == 0)
		return;
	if (n < 0) {
		print(s, "%s\n", TR("invalid"));
		return;
	}
	if (!strcmp(argv[0], "fw89")) {
		if (n == 1 || (n == 2 && !strcmp(argv[1], "help"))) {
			print(s, "%s\n", TR("fw89_usage"));
			for (const struct command *entry = commands; entry->name; entry++)
				if (strcmp(entry->name, "fw89"))
					print(s, "%s ", entry->name);
			fw89_term_print(s, "\n");
			return;
		}
		argv++;
		n--;
		if (!strcmp(argv[0], "fw89")) {
			print(s, "%s\n", TR("fw89_usage"));
			return;
		}
	}
	const struct command *c = lookup(argv[0]);
	if (!c) {
		print(s, "%s: %s\n", argv[0], TR("unknown"));
		return;
	}
	if ((unsigned)n - 1 < c->min || (unsigned)n - 1 > c->max || (c->min && !argv[1][0])) {
		print(s, "%s: %s %s\n", TR("usage"), c->name, c->usage);
		return;
	}
	int rc = run(s, c->name, n - 1, argv + 1);
	if (rc < 0)
		print(s, "%s: %s\n", c->name, error_text(-rc));
}

struct matches {
	const char *prefix;
	char common[LINE];
	unsigned count;
};

static void match(fw89_screen *s, struct matches *m, const char *name, bool dir) {
	if (strncmp(name, m->prefix, strlen(m->prefix)) || strchr(name, '"'))
		return;
	if (!m->count)
		snprintf(m->common, sizeof(m->common), "%s%s", name, dir ? "/" : "");
	else {
		if (m->count == 1)
			print(s, "%s ", m->common);
		if (m->count < 32)
			print(s, "%s%s ", name, dir ? "/" : "");
		else if (m->count == 32)
			fw89_term_print(s, "…");
		size_t i = 0;
		while (m->common[i] && m->common[i] == name[i])
			i++;
		while (i && ((unsigned char)m->common[i] & 192) == 128)
			i--;
		m->common[i] = 0;
	}
	m->count++;
}

static unsigned characters(const char *p) {
	unsigned n = 0;
	for (; *p; p++)
		if (((unsigned char)*p & 192) != 128)
			n++;
	return n;
}

static void complete(fw89_screen *s) {
	struct session *t = fw89_screen_ctx(s);
	unsigned cursor;
	fw89_term_line(s, t->line, LINE, &cursor);
	char *end = t->line, *word = end;
	bool quoted = false, command = true, prefixed = false;
	while (*end && cursor) {
		if (*end == '"')
			quoted = !quoted;
		if (*end == ' ' && !quoted) {
			if (end != word) {
				if (command && !prefixed && end - word == 4 && !strncmp(word, "fw89", 4))
					prefixed = true;
				else
					command = false;
			}
			word = end + 1;
		}
		end++;
		while (((unsigned char)*end & 192) == 128)
			end++;
		cursor--;
	}
	strcpy(t->buf, end);
	*end = 0;
	bool quote = *word == '"';
	if (quote)
		word++;
	struct matches m = {.prefix = word};
	if (command) {
		for (const struct command *c = commands; c->name; c++)
			if (!prefixed || strcmp(c->name, "fw89"))
				match(s, &m, c->name, false);
	} else {
		char *slash = strrchr(word, '/');
		if (slash) {
			m.prefix = slash + 1;
			*slash = 0;
		}
		int rc = resolve(t, slash == word ? "/" : word == m.prefix ? "" : word);
		if (slash)
			*slash = '/';
		if (rc < 0)
			return;
		if (!strcmp(t->path, "/")) {
			match(s, &m, "data", true);
			match(s, &m, "card", true);
		} else {
			DIR *d = opendir(t->path);
			if (!d)
				return;
			struct dirent *e;
			while ((e = readdir(d)))
				if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
					match(s, &m, e->d_name, e->d_type == DT_DIR);
			closedir(d);
		}
	}
	if (m.count > 1)
		fw89_term_print(s, "\n");
	if (!m.count || !m.common[0])
		return;
	size_t len = strlen(m.common);
	bool done = m.count == 1 && m.common[len - 1] != '/';
	bool add_quote = !quote && strchr(m.common, ' ');
	if ((size_t)(m.prefix - t->line) + len + strlen(t->buf) + 4 >= LINE)
		return;
	if (add_quote) {
		memmove(word + 1, word, m.prefix - word);
		*word = '"';
	}
	char *dst = t->line + (m.prefix - t->line) + add_quote;
	strcpy(dst, m.common);
	if (done && (add_quote || quoted) && t->buf[0] != '"')
		strcat(dst, "\"");
	if (done && !t->buf[0])
		strcat(dst, " ");
	cursor = characters(t->line);
	strcat(dst, t->buf);
	if (characters(t->line) <= 120)
		fw89_term_set_line(s, t->line, cursor);
}

static void build(fw89_screen *s) {
	struct session *t = fw89_screen_ctx(s);
	static const struct fw89_term_def term = {
	        .prompt = "> ", .submit = submit, .complete = complete};
	fw89_softkeys(s, TR("history"), FW89_ICON_ARROW_RIGHT, fw89_tr("ui.back"));
	fw89_terminal(s, &term);
	if (!t->greeted) {
		print(s, "%s\n", TR("banner"));
		t->greeted = true;
	}
}
static void destroy(fw89_screen *s) {
	free(fw89_screen_ctx(s));
}
static int create(fw89_app *app) {
	static const struct fw89_screen_def screen = {
	        .id = "console", .build = build, .destroy = destroy};
	struct session *t = calloc(1, sizeof(*t));
	if (!t)
		return -ENOMEM;
	strcpy(t->cwd, FW89_DIR_DATA);
	if (!fw89_screen_push(app, &screen, t)) {
		free(t);
		return -ENOMEM;
	}
	return 0;
}
const struct fw89_app_def fw89_app_terminal = {.id = "terminal",
        .name = "terminal.name",
        .status = "terminal.status",
        .icon = FW89_ICON_CARET_RIGHT,
        .create = create};
