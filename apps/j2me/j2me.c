/* SPDX-License-Identifier: MIT */
/*
 * Java: the jars under /data/java, each with a .jad naming its main class (a CLDC program:
 * Main-Class; a MIDlet: MIDlet-1), run on the phone's CLDC VM (fw89/java.h, doc/java.md). The
 * run screen shows what the program printed; leaving it asks the program to stop.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <errno.h>

#include <fw89/fw89.h>

#define JARS_MAX 16
#define TEXT_MAX  2048

enum kind { K_NONE, K_CLDC, K_MIDLET };

struct jar {
	char name[FW89_JAVA_NAME_MAX + 1];
	char main[FW89_JAVA_MAIN_MAX + 1];
	char sub[48]; /* the row's second line */
	uint8_t kind;
};

struct state {
	struct jar jars[JARS_MAX];
	struct jar current; /* the program the run screen shows */
	unsigned count;
	char text[TEXT_MAX + 1];
	size_t len;
	fw89_screen *run_screen; /* the run screen while it exists */
};

static void load(struct state *st) {
	DIR *dir = opendir(FW89_JAVA_DIR);
	struct dirent *e;

	st->count = 0;
	if (!dir)
		return;
	while (st->count < JARS_MAX && (e = readdir(dir)) != NULL) {
		size_t n = strlen(e->d_name);
		if (n < 5 || n > FW89_JAVA_NAME_MAX + 4 || strcmp(e->d_name + n - 4, ".jar") != 0)
			continue;
		struct jar *j = &st->jars[st->count];
		memset(j, 0, sizeof(*j));
		memcpy(j->name, e->d_name, n - 4);
		char line[128], path[80];
		snprintf(path, sizeof(path), "%s/%s.jad", FW89_JAVA_DIR, j->name);
		FILE *f = fopen(path, "r");
		if (!f)
			continue;
		while (fgets(line, sizeof(line), f)) {
			char *value = strchr(line, ':');
			if (!value)
				continue;
			*value++ = 0;
			while (*value == ' ')
				value++;
			char *end = strpbrk(value, "\r\n");
			if (end)
				*end = 0;
			if (strcmp(line, "Main-Class") == 0 && strlen(value) <= FW89_JAVA_MAIN_MAX) {
				strcpy(j->main, value);
				j->kind = K_CLDC;
			} else if (strcmp(line, "MIDlet-1") == 0 && j->kind == K_NONE) {
				char *cls = strrchr(value, ',');
				if (cls) {
					cls++;
					while (*cls == ' ')
						cls++;
					if (*cls && strlen(cls) <= FW89_JAVA_MAIN_MAX) {
						strcpy(j->main, cls);
						j->kind = K_MIDLET;
					}
				}
			}
		}
		fclose(f);
		snprintf(j->sub, sizeof(j->sub), "%s %s",
		        j->kind == K_MIDLET ? fw89_tr("j2me.midlet") : fw89_tr("j2me.cldc"), j->main);
		st->count++;
	}
	closedir(dir);
}

static void jar_row(fw89_screen *s, unsigned i, struct fw89_row *row) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	const struct jar *j = &st->jars[i];
	(void)s;
	row->label = j->name;
	row->flags = FW89_ROW_DATA;
	if (j->kind != K_NONE) {
		row->sub = j->sub;
		row->flags |= FW89_ROW_DATA2;
	} else {
		row->sub = fw89_tr("j2me.no_main");
	}
	row->icon = FW89_ICON_CARDS;
}

static struct fw89_screen_def run_def;

static void run_build(fw89_screen *s) {
	fw89_app *app = fw89_screen_app(s);
	struct state *st = fw89_app_data(app);
	fw89_title_data(s, st->current.name[0] ? st->current.name : "Java");
	fw89_softkeys(s, fw89_tr("j2me.stop"), FW89_ICON_NONE, fw89_tr("ui.back"));
	struct fw89_java_status js;
	if (fw89_java_status(&js) == 0 && js.state == FW89_JAVA_RUNNING)
		fw89_title_pill(s, fw89_tr("j2me.running"));
	if (st->len == 0)
		fw89_empty(s, FW89_ICON_CARDS, st->current.main, fw89_tr("j2me.waiting"));
	else
		fw89_textview(s, st->text);
}

static void run_destroy(fw89_screen *s) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	st->run_screen = NULL;
	/* Leaving the screen ends the program: nothing else would show its output. */
	fw89_java_stop();
}

static bool run_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	fw89_java_stop();
	fw89_toast(fw89_tr("j2me.stopping"), FW89_ICON_INFO);
	(void)s;
	return true;
}

/* The output so far, on the screen: the newest TEXT_MAX bytes. */
static void drain(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	char buf[256];
	int n, total = 0;

	while ((n = fw89_java_output(buf, sizeof(buf))) > 0) {
		for (int i = 0; i < n; i++) {
			unsigned char c = (unsigned char)buf[i];
			if (c == '\r' || (c < 0x20 && c != '\n' && c != '\t'))
				continue;
			if (st->len == TEXT_MAX) {
				memmove(st->text, st->text + TEXT_MAX / 2, TEXT_MAX - TEXT_MAX / 2 + 1);
				st->len = TEXT_MAX - TEXT_MAX / 2;
			}
			st->text[st->len++] = (char)c;
			total++;
		}
		st->text[st->len] = 0;
	}
	if (total && st->run_screen)
		fw89_screen_rebuild(st->run_screen);
}

static void event(const struct fw89_event *ev, void *ctx) {
	fw89_app *app = ctx;
	(void)ev;
	drain(app);
}

static void list_build(fw89_screen *s) {
	fw89_app *app = fw89_screen_app(s);
	struct state *st = fw89_app_data(app);
	fw89_title(s, fw89_tr("j2me.name"));
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
	load(st);
	if (st->count == 0) {
		fw89_empty(s, FW89_ICON_CARDS, fw89_tr("j2me.no_jars"), FW89_JAVA_DIR);
		return;
	}
	fw89_list(s, st->count, FW89_ROW_DOUBLE, jar_row, 0);
}

static void list_activate(fw89_screen *s, unsigned row) {
	fw89_app *app = fw89_screen_app(s);
	struct state *st = fw89_app_data(app);

	if (row >= st->count)
		return;
	if (st->jars[row].kind == K_NONE) {
		fw89_toast(fw89_tr("j2me.no_main"), FW89_ICON_INFO);
		return;
	}
	struct jar chosen = st->jars[row];
	st->len = 0;
	st->text[0] = 0;
	st->current = chosen;
	int ret = fw89_java_run(chosen.name, chosen.main);
	st->run_screen = fw89_screen_push(app, &run_def, NULL);
	if (ret != 0 && ret != -EBUSY) {
		snprintf(st->text, sizeof(st->text), "%s: %s (%d)", fw89_tr("j2me.failed"),
		        chosen.name, ret);
		st->len = strlen(st->text);
		if (st->run_screen)
			fw89_screen_rebuild(st->run_screen);
	}
}

static const struct fw89_screen_def list_def = {
        .id = "jars", .build = list_build, .activate = list_activate};

static int j2me_create(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	if (!st) {
		st = calloc(1, sizeof(*st));
		if (!st)
			return -ENOMEM;
		fw89_app_set_data(app, st);
	}
	run_def.id = "run";
	run_def.build = run_build;
	run_def.key = run_key;
	run_def.destroy = run_destroy;
	int id = fw89_subscribe(app, FW89_EV_MASK(FW89_EV_JAVA), event, app);
	(void)id;
	return fw89_screen_push(app, &list_def, NULL) ? 0 : -ENOMEM;
}

static void j2me_destroy(fw89_app *app) {
	free(fw89_app_data(app));
}

/* fw89 j2me list: the jars and their main classes; fw89 j2me run NAME: one of them. */
static int j2me_command(fw89_app *app, int argc, char *argv[]) {
	struct state *st = fw89_app_data(app);
	load(st);
	if (argc == 2 && strcmp(argv[1], "list") == 0) {
		for (unsigned i = 0; i < st->count; i++)
			printf("j2me: %s %s %s\n", st->jars[i].name,
			        st->jars[i].kind == K_MIDLET ? "MIDlet" : st->jars[i].kind == K_CLDC ? "CLDC" : "-",
			        st->jars[i].main);
	} else if (argc == 3 && strcmp(argv[1], "run") == 0) {
		for (unsigned i = 0; i < st->count; i++) {
			if (strcmp(st->jars[i].name, argv[2]) == 0 && st->jars[i].kind != K_NONE) {
				int ret = fw89_java_run(st->jars[i].name, st->jars[i].main);
				if (ret == 0)
					printf("j2me: started %s\n", st->jars[i].main);
				return ret;
			}
		}
		return -ENOENT;
	} else {
		printf("j2me: usage list | run JAR\n");
		return -EINVAL;
	}
	return 0;
}

const struct fw89_app_def fw89_app_j2me = {
        .id = "j2me",
        .name = "j2me.name",
        .status = "j2me.status",
        .icon = FW89_ICON_CARDS,
        .create = j2me_create,
        .destroy = j2me_destroy,
        .command = j2me_command};
