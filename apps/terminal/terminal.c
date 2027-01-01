/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <fw89/clock.h>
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
#include <fw89/system/program.h>
#include <fw89/system/store.h>

#define LINE     512
#define PATH_CAP 256
#define ARGS     16
#define APP_DIR  "/app"
#define APP_BIN  "/app/bin"
#define TR(key)  fw89_tr("terminal." key)

struct session {
	char cwd[PATH_CAP];
	char line[LINE], path[PATH_CAP], buf[4097];
	bool greeted;
	/* A program running in the terminal (fw89/program.h): its pid, stdin and stdout. */
	int pid, in, out;
	int poll;
	bool watching;
	/* An install or uninstall (a store job): its poll and the progress last printed. */
	int job;
	int job_kind;
	unsigned job_shown;
	struct session *next; /* of orphans */
};

/* The terminal screen, for Files' "run:" and the debug command; the sessions whose
   screen went while their program was still stopping. */
static fw89_screen *term_screen;
#ifdef FW89_DIAGNOSTICS
static bool mirror;
#endif
static struct session *orphans;
static int orphan_timer;

#define CMD(name, min, max, usage) {#name, "terminal.cmd_" #name, usage, min, max}
static const struct command {
	const char *name, *help, *usage;
	unsigned min, max;
} commands[] = {CMD(help, 0, 1, "[command]"), CMD(pwd, 0, 0, ""), CMD(cd, 0, 1, "[dir]"),
        CMD(ls, 0, 1, "[dir]"), CMD(cat, 1, 1, "file"), CMD(df, 0, 1, "[dir]"),
        CMD(mkdir, 1, 1, "dir"), CMD(rmdir, 1, 1, "dir"), CMD(rm, 1, 1, "file"),
        CMD(echo, 0, ARGS - 1, "[text ...]"), CMD(date, 0, 0, ""), CMD(uptime, 0, 0, ""),
        CMD(ps, 0, 0, ""), CMD(free, 0, 0, ""), CMD(battery, 0, 0, ""), CMD(sys, 0, 0, ""),
        CMD(apps, 0, 0, ""), CMD(open, 1, 2, "id [arg]"), CMD(packages, 0, 0, ""), CMD(load, 1, 2, "file [name]"),
        CMD(install, 1, 1, "file"), CMD(uninstall, 1, 2, "[-a] name"), CMD(play, 0, 1, "[file]"),
        CMD(pause, 0, 0, ""), CMD(stop, 0, 0, ""), CMD(next, 0, 0, ""), CMD(prev, 0, 0, ""),
        CMD(now, 0, 0, ""), CMD(vol, 0, 1, "[0-15]"), CMD(clear, 0, 0, ""), CMD(exit, 0, 0, ""),
        CMD(fw89, 0, ARGS - 1, "[command ...]"), {0}};

/* In application builds, "fw89 terminal mirror" copies the output to the console for the tests. */
static void out(fw89_screen *s, const char *text) {
	fw89_terminal_print(s, text);
#ifdef FW89_DIAGNOSTICS
	for (const char *line = text; mirror && *line;) {
		size_t n = strcspn(line, "\n");
		printf("terminal| %.*s\n", (int)n, line);
		line += n + (line[n] == '\n');
	}
#endif
}

static void print(fw89_screen *s, const char *fmt, ...) {
	char buf[640];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	out(s, buf);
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
	int rc = fw89_path_join(t->cwd, arg, t->path, sizeof(t->path));
	if (rc < 0)
		return rc;
	return fw89_path_is_within(t->path, FW89_FOLDER_PHONE) || fw89_path_is_within(t->path, FW89_FOLDER_CARD) ||
	                       fw89_path_is_within(t->path, APP_DIR) || !strcmp(t->path, "/")
	               ? 0
	               : -EACCES;
}

static int files(fw89_screen *s, const char *cmd, const char *arg) {
	struct session *t = fw89_screen_data(s);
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
			out(s, fw89_store_available() || fw89_store_count() > 0 ? "data/\napp/\ncard/\n" : "data/\ncard/\n");
		else {
			struct dirent *e;
			unsigned count = 0;
			while ((e = readdir(d))) {
				if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
					continue;
				if (++count > 128) {
					out(s, "…\n");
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
	if (root || !strcmp(p, FW89_FOLDER_PHONE) || !strcmp(p, FW89_FOLDER_CARD))
		return -EISDIR;
	if (fw89_path_is_within(p, APP_DIR) && strcmp(cmd, "cat") && strcmp(cmd, "play"))
		return -EROFS;
	if (!strcmp(cmd, "mkdir"))
		return mkdir(p, 0777) < 0 ? -errno : 0;
	if (!strcmp(cmd, "rmdir")) {
		if (fw89_path_is_within(t->cwd, p))
			return -EBUSY;
		return rmdir(p) < 0 ? -errno : 0;
	}
	if (!strcmp(cmd, "rm"))
		return unlink(p) < 0 ? -errno : 0;
	struct stat st;
	if (stat(p, &st) < 0)
		return -errno;
	if (!S_ISREG(st.st_mode))
		return -EISDIR;
	if (!strcmp(cmd, "play"))
		return fw89_media_play_file(p);
	int fd = open(p, O_RDONLY);
	if (fd < 0)
		return -errno;
	ssize_t n = read(fd, t->buf, sizeof(t->buf) - 1);
	rc = n < 0 ? -errno : 0;
	close(fd);
	if (rc < 0)
		return rc;
	t->buf[n] = 0;
	out(s, t->buf);
	if (n < st.st_size)
		out(s, "…");
	out(s, "\n");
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

/* The installed packages: name, version, kind, state. */
static void packages(fw89_screen *s) {
	static const char *const kinds[] = {"?", "program", "app", "library", "files"};
	static const char *const states[] = {"", " (waiting for %s)", " (needs rebuild: %s)", " (relink)"};
	struct fw89_store_item it;
	bool area = fw89_store_available();
	if (!area && fw89_store_count() <= 0) {
		print(s, "%s\n", fw89_tr("store.no_area"));
		return;
	}
	for (int i = 0; fw89_store_item(i, &it) == 0; i++) {
		char state[64];
		snprintf(state, sizeof(state), states[it.state & 3], it.missing);
		print(s, "%s %s %s%s%s%s\n", it.name, it.kind == FW89_STORE_FILES ? "" : it.version,
		        kinds[it.kind >= 1 && it.kind <= 4 ? it.kind : 0], it.memory ? " (in memory)" : "",
		        state, it.open ? " *" : "");
	}
	if (!area)
		return;
	uint32_t free_bytes, total;
	fw89_store_space(&free_bytes, &total);
	print(s, "%lu / %lu KiB\n", (unsigned long)(free_bytes / 1024), (unsigned long)(total / 1024));
}

/* --- Store jobs -------------------------------------------------------------------------------- */

static const char *job_text(int kind) {
	return kind == FW89_STORE_JOB_INSTALL ? TR("installing")
	     : kind == FW89_STORE_JOB_RUN     ? TR("loading")
	                                      : TR("uninstalling");
}

static void poll_job(void *ctx) {
	fw89_screen *s = ctx;
	struct session *t = fw89_screen_data(s);
	const char *what = job_text(t->job_kind);
	char name[48], why[160] = "";
	unsigned pct = 0;
	const char *step = "";
	int ret;
	if (fw89_store_job_get(name, sizeof(name), &pct, &step) == 1) {
		if (pct >= t->job_shown + 10) {
			t->job_shown = pct - pct % 10;
			print(s, "%s %s: %u%% (%s)\n", what, name, t->job_shown, step);
		}
		return;
	}
	fw89_timer_stop(t->job);
	t->job = 0;
	fw89_store_job_end(&ret, why, sizeof(why));
	char closed[200];
	if (fw89_store_job_closed(closed, sizeof(closed)))
		print(s, "%s\n", closed);
	print(s, "%s\n", why);
	fw89_screen_rebuild(s);
}

static int start_job(fw89_screen *s, int kind, const char *arg) {
	struct session *t = fw89_screen_data(s);
	int poll = fw89_timer_start_repeating(fw89_screen_app(s), 250, poll_job, s);
	if (poll <= 0)
		return -ENOMEM;
	int rc = fw89_store_job_start(kind, arg);
	if (rc < 0) {
		fw89_timer_stop(poll);
		if (rc != -EBUSY)
			return rc;
		print(s, "%s\n", fw89_tr("store.busy"));
		return 0;
	}
	char name[48];
	unsigned pct = 0;
	const char *step = "";
	fw89_store_job_get(name, sizeof(name), &pct, &step);
	t->job = poll;
	t->job_kind = kind;
	t->job_shown = 0;
	print(s, "%s %s: %u%%\n", job_text(kind), name, pct);
	return 0;
}

static int run(fw89_screen *s, const char *cmd, int n, char **args) {
	struct session *t = fw89_screen_data(s);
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
		out(s, t->buf);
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
		out(s, "\n");
	} else if (!strcmp(cmd, "pwd"))
		print(s, "%s\n", t->cwd);
	else if (!strcmp(cmd, "clear"))
		fw89_terminal_clear(s);
	else if (!strcmp(cmd, "exit"))
		fw89_screen_pop(s);
	else if (!strcmp(cmd, "date")) {
		char date[64], clock[32];
		fw89_format_current_date(date, sizeof(date));
		fw89_format_current_time(clock, sizeof(clock));
		print(s, "%s %s\n", date, clock);
	} else if (!strcmp(cmd, "uptime")) {
		unsigned long secs = fw89_uptime_ms() / 1000;
		print(s, "%lu:%02lu:%02lu\n", secs / 3600, secs / 60 % 60, secs % 60);
	} else if (!strcmp(cmd, "battery")) {
		struct fw89_status st;
		fw89_status_get(&st);
		if (st.battery == FW89_BATTERY_UNKNOWN)
			print(s, "%s\n", fw89_tr("settings.unknown"));
		else
			print(s, "%u%% %u mV %s\n", st.battery, st.battery_mv, st.charging ? TR("charging") : "");
	} else if (!strcmp(cmd, "sys")) {
		print(s, "%s %s\nFW89 %s %s\n", fw89_device_model(), fw89_device_chip(), fw89_build_version(),
		        fw89_build_commit());
		static const char *const keys[] = {"terminal.set_language", "terminal.set_clock24h",
		        "terminal.set_timezone", "terminal.set_volume", "terminal.set_keytones",
		        "terminal.set_eq", "terminal.set_unplugged", "terminal.set_brightness",
		        "terminal.set_backlight", "terminal.set_autolock", "terminal.set_cp1251"};
		for (unsigned i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
			int32_t val;
			if (!fw89_system_setting_get(FW89_SYSTEM_SETTING_LANGUAGE + i, &val))
				print(s, "%s: %ld\n", fw89_tr(keys[i]), (long)val);
		}
	} else if (!strcmp(cmd, "apps")) {
		for (unsigned i = 0; i < fw89_app_count(); i++) {
			const struct fw89_app_definition *app = fw89_app_at(i);
			print(s, "%s - %s %s\n", app->id, fw89_tr(app->name),
			        fw89_app_is_running(app->id) ? TR("running") : "");
		}
	} else if (!strcmp(cmd, "open"))
		return fw89_app_start(arg, n == 2 ? args[1] : NULL);
	else if (!strcmp(cmd, "packages"))
		packages(s);
	else if (!strcmp(cmd, "install") || !strcmp(cmd, "load")) {
		int rc = resolve(t, arg);
		if (rc < 0)
			return rc;
		struct fw89_store_member *m = NULL;
		int members = cmd[0] == 'l' ? fw89_store_members(t->path, &m) : 0;
		for (int i = 0; n < 2 && i < members; i++)
			print(s, "load %s %s\n", arg, m[i].name);
		free(m);
		if (n < 2 && members > 0)
			return 0;
		if (n == 2) {
			size_t used = strlen(t->path);
			snprintf(t->path + used, sizeof(t->path) - used, "\n%s", args[1]);
		}
		return start_job(s, cmd[0] == 'i' ? FW89_STORE_JOB_INSTALL : FW89_STORE_JOB_RUN, t->path);
	} else if (!strcmp(cmd, "uninstall")) {
		/* "uninstall -a NAME": with what uses it. */
		bool all = n == 2 && !strcmp(arg, "-a");
		const char *name = all ? args[1] : arg;
		char users[200], line[280];
		if (!all && fw89_store_users(name, users, sizeof(users))) {
			fw89_store_uninstall_text(name, line, sizeof(line));
			line[strcspn(line, "\n")] = 0;
			print(s, "%s\nuninstall -a %s\n", line, name);
			return 0;
		}
		return start_job(s, all ? FW89_STORE_JOB_UNINSTALL_USERS : FW89_STORE_JOB_UNINSTALL, name);
	}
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
		return fw89_media_toggle_playback();
	else if (!strcmp(cmd, "pause"))
		return fw89_audio_pause();
	else if (!strcmp(cmd, "stop"))
		return fw89_audio_stop();
	else if (!strcmp(cmd, "next"))
		return fw89_media_skip_to_next_song();
	else if (!strcmp(cmd, "prev"))
		return fw89_media_skip_to_previous_song();
	else if (!strcmp(cmd, "now")) {
		struct fw89_media_now_playing now;
		int rc = fw89_media_get_now_playing(&now);
		if (rc < 0)
			return rc;
		print(s, "%lu/%lu %lu s\n", now.queue_length ? (unsigned long)now.queue_position + 1 : 0,
		        (unsigned long)now.queue_length, (unsigned long)now.position_ms / 1000);
		if (now.queue_length && fw89_media_get_song_path(now.song_id, t->path, sizeof(t->path)) >= 0)
			print(s, "%s\n", t->path);
	} else
		return files(s, cmd, !n && !strcmp(cmd, "cd") ? FW89_FOLDER_PHONE : arg);
	return 0;
}


/* --- Programs (fw89/program.h) --------------------------------------------------------------- */

static bool drain(fw89_screen *s, int fd) {
	struct session *t = fw89_screen_data(s);
	ssize_t n;
	while ((n = read(fd, t->buf, sizeof(t->buf) - 1)) > 0) {
		t->buf[n] = 0;
		out(s, t->buf);
	}
	return n == 0;
}

static void end_program(fw89_screen *s, int status) {
	struct session *t = fw89_screen_data(s);
	drain(s, t->out);
	fw89_terminal_watch_output(-1, 0);
	close(t->in);
	close(t->out);
	t->pid = 0;
	fw89_timer_stop(t->poll);
	t->poll = 0;
	if (status) {
		char line[96];
		snprintf(line, sizeof(line), "%s", fw89_tr("program.exited"));
		char *at = strstr(line, "{n}");
		if (at) {
			char rest[64];
			snprintf(rest, sizeof(rest), "%d%s", status, at + 3);
			snprintf(at, sizeof(line) - (size_t)(at - line), "%s", rest);
		}
		char *name = strstr(line, "{name}");
		if (name) {
			const char *after = name + 6 + (name[6] == ' ');
			memmove(name, after, strlen(after) + 1);
		}
		print(s, "%s\n", line);
	}
	fw89_screen_rebuild(s);
}

static void poll_program(void *ctx) {
	fw89_screen *s = ctx;
	struct session *t = fw89_screen_data(s);
	int status = 0;
	bool eof = drain(s, t->out);
	if (fw89_program_poll(t->pid, &status) != 0) {
		end_program(s, status);
	} else if (eof && t->watching) {
		/* A program can close stdout before exiting. A hung-up pipe stays readable. */
		fw89_terminal_watch_output(-1, 0);
		t->watching = false;
	}
}

static void reap_orphans(void *ctx) {
	(void)ctx;
	for (struct session **p = &orphans; *p;) {
		struct session *t = *p;
		int status;
		char sink[256];
		while (read(t->out, sink, sizeof(sink)) > 0)
			;
		if (fw89_program_poll(t->pid, &status) != 0) {
			close(t->in);
			close(t->out);
			*p = t->next;
			free(t);
		} else
			p = &t->next;
	}
	if (!orphans) {
		fw89_timer_stop(orphan_timer);
		orphan_timer = 0;
	}
}

static bool installed(const char *name);

/* ARGV[0] a path to an .elf (absolute, or from the working directory: "x.elf", "./x.elf"), or
   an installed program's name with or without ".elf", which a file of that name in the working
   directory hides. A UI app opens on its own. */
static int run_program(fw89_screen *s, int n, char **argv) {
	struct session *t = fw89_screen_data(s);
	char why[160];
	struct stat st;
	int rc = resolve(t, argv[0]);
	if (!strchr(argv[0], '/') && (rc < 0 || stat(t->path, &st) < 0) && installed(argv[0]))
		rc = fw89_path_join(APP_BIN, argv[0], t->path, sizeof(t->path));
	if (rc < 0)
		return rc;
	why[0] = 0;
	if (fw89_program_get_kind(t->path) == FW89_MODULE_UI) {
		if (fw89_app_start_from_file(t->path, n > 1 ? argv[1] : NULL, why, sizeof(why)) < 0)
			print(s, "%s\n", why[0] ? why : error_text(EIO));
		return 0;
	}
	int pid = fw89_program_start(t->path, n, argv, &t->in, &t->out, why, sizeof(why));
	if (pid < 0) {
		print(s, "%s\n", why[0] ? why : error_text(-pid));
		return 0;
	}
	t->pid = pid;
	/* Even a silent program needs program_poll to enforce a stop or a stack
	 * overflow. Pipe readiness requests an earlier tick for interactive output. */
	t->poll = fw89_timer_start_repeating(fw89_screen_app(s), 250, poll_program, s);
	t->watching = t->poll > 0 && fw89_terminal_watch_output(t->out, t->poll);
	if (!t->watching) {
		fw89_timer_stop(t->poll);
		t->poll = fw89_timer_start_repeating(fw89_screen_app(s), 30, poll_program, s);
	}
	fw89_screen_rebuild(s);
	return 0;
}

/* A program or UI app in /app/bin, the PATH (D111), NAME with or without ".elf": a built-in
   command of the same name wins. */
static bool installed(const char *name) {
	char path[64];
	if (strchr(name, '/') || snprintf(path, sizeof(path), "%s/%s", APP_BIN, name) >= (int)sizeof(path))
		return false;
	int kind = fw89_program_get_kind(path);
	return kind == FW89_MODULE_CONSOLE || kind == FW89_MODULE_UI;
}

static bool is_program(const char *name) {
	size_t n = strlen(name);
	return strchr(name, '/') || (n > 4 && !strcmp(name + n - 4, ".elf")) ||
	       (n > 3 && !strcmp(name + n - 3, ".so"));
}

static void ctrl_c(fw89_screen *s) {
	struct session *t = fw89_screen_data(s);
	if (t->pid > 0 && fw89_program_stop(t->pid) == 0)
		out(s, "^C\n");
}

static void submit(fw89_screen *s, const char *line) {
	struct session *t = fw89_screen_data(s);
	char *argv[ARGS];
	if (strlen(line) >= LINE) {
		print(s, "%s\n", TR("too_long"));
		return;
	}
	if (t->job > 0) {
		print(s, "%s\n", fw89_tr("store.busy"));
		return;
	}
	if (t->pid > 0) {
		/* A line for the program's stdin; a full pipe drops it. */
		snprintf(t->line, sizeof(t->line), "%s\n", line);
		if (write(t->in, t->line, strlen(t->line)) < 0)
			print(s, "%s\n", TR("busy"));
		return;
	}
	line += strspn(line, " \t");
	if (!strncmp(line, "fw89", 4) && (!line[4] || line[4] == ' ' || line[4] == '\t')) {
		const char *args = line + 4;
		args += strspn(args, " \t");
		int rc = fw89_terminal_run_console_command(s, *args ? line : "fw89 help");
		if (rc < 0)
			print(s, "fw89: %s\n", error_text(-rc));
		return;
	}
	strcpy(t->line, line);
	int n = split(t->line, argv);
	if (n == 0)
		return;
	if (n < 0 || !strcmp(argv[0], "fw89")) {
		print(s, "%s\n", TR("invalid"));
		return;
	}
	const struct command *c = lookup(argv[0]);
	if (!c && (is_program(argv[0]) || installed(argv[0]))) {
		int rc = run_program(s, n, argv);
		if (rc < 0)
			print(s, "%s: %s\n", argv[0], error_text(-rc));
		return;
	}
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
			out(s, "…");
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
	struct session *t = fw89_screen_data(s);
	unsigned cursor;
	fw89_terminal_get_input(s, &cursor, t->line, LINE);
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
	if (command && prefixed) {
		const char *name;
		for (unsigned i = 0; (name = fw89_console_command_name(i)); i++)
			match(s, &m, name, false);
	} else if (command) {
		for (const struct command *c = commands; c->name; c++)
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
		out(s, "\n");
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
		fw89_terminal_set_input(s, t->line, cursor);
}

static void build(fw89_screen *s) {
	struct session *t = fw89_screen_data(s);
	static const struct fw89_terminal_definition term = {
	        .prompt = "> ", .line_entered = submit, .complete_word = complete};
	static const struct fw89_terminal_definition program = {.prompt = "", .line_entered = submit};
	term_screen = s;
	if (t->pid > 0)
		fw89_screen_set_softkeys(s, fw89_tr("program.ctrl_c"), FW89_ICON_ARROW_RIGHT, fw89_tr("ui.back"));
	else
		fw89_screen_set_softkeys(s, TR("history"), FW89_ICON_ARROW_RIGHT, fw89_tr("ui.back"));
	fw89_screen_set_terminal(s, t->pid > 0 ? &program : &term);
	if (!t->greeted) {
		print(s, "%s\n", TR("banner"));
		t->greeted = true;
	}
}
static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct session *t = fw89_screen_data(s);
	if (t->pid > 0 && k->type == FW89_KEY_PRESS && k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		ctrl_c(s);
		return true;
	}
	return false;
}

static void destroy(fw89_screen *s) {
	struct session *t = fw89_screen_data(s);
	if (term_screen == s)
		term_screen = NULL;
	/* A job runs on; the next one collects it. */
	if (t->job > 0)
		fw89_timer_stop(t->job);
	if (t->pid > 0) {
		/* The program is stopped; a timer of no app reaps it once it has ended. */
		fw89_terminal_watch_output(-1, 0);
		fw89_timer_stop(t->poll);
		fw89_program_stop(t->pid);
		t->next = orphans;
		orphans = t;
		if (orphan_timer <= 0)
			orphan_timer = fw89_timer_start_repeating(NULL, 100, reap_orphans, NULL);
		return;
	}
	free(t);
}
static int create(fw89_app *app) {
	static const struct fw89_screen_definition screen = {
	        .id = "console", .build = build, .key = key, .destroy = destroy};
	struct session *t = calloc(1, sizeof(*t));
	if (!t)
		return -ENOMEM;
	strcpy(t->cwd, FW89_FOLDER_PHONE);
	if (!fw89_screen_push(app, &screen, t)) {
		free(t);
		return -ENOMEM;
	}
	return 0;
}
/* "run:PATH" (Files opens a console program): runs it in the terminal. */
static void open_arg(fw89_app *app, const char *arg) {
	(void)app;
	if (!term_screen || strncmp(arg, "run:", 4) != 0)
		return;
	struct session *t = fw89_screen_data(term_screen);
	if (t->pid > 0)
		return;
	char path[PATH_CAP];
	snprintf(path, sizeof(path), "%s", arg + 4);
	char *argv[1] = {path};
	print(term_screen, "%s\n", path);
	run_program(term_screen, 1, argv);
}

#ifdef FW89_DIAGNOSTICS
/* "fw89 terminal mirror|type WORDS...|ctrl-c" for the emulator tests (test/emu/programs_test.py). */
static int command(fw89_app *app, int argc, char *argv[]) {
	(void)app;
	if (!term_screen) {
		printf("terminal: FAIL no terminal screen\n");
		return -1;
	}
	if (argc >= 1 && !strcmp(argv[0], "mirror"))
		mirror = true;
	else if (argc >= 1 && !strcmp(argv[0], "ctrl-c"))
		ctrl_c(term_screen);
	else if (argc >= 1 && !strcmp(argv[0], "type")) {
		char line[LINE];
		size_t o = 0;
		line[0] = 0;
		for (int i = 1; i < argc && o < sizeof(line); i++)
			o += (size_t)snprintf(line + o, sizeof(line) - o, "%s%s", i > 1 ? " " : "", argv[i]);
		print(term_screen, "> %s\n", line);
		submit(term_screen, line);
	} else {
		printf("terminal: FAIL usage: mirror | type WORDS... | ctrl-c\n");
		return -1;
	}
	printf("terminal: OK\n");
	return 0;
}
#endif

const struct fw89_app_definition fw89_app_terminal = {.id = "terminal",
        .name = "terminal.name",
        .status_line = "terminal.status",
        .icon = FW89_ICON_CARET_RIGHT,
        .create = create,
        .open = open_arg,
#ifdef FW89_DIAGNOSTICS
        .console_command = command,
#endif
};
