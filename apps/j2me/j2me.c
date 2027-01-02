/* SPDX-License-Identifier: MIT */
/*
 * Java: the screen of a program on the phone's Java VM (fw89/java.h, doc/java-games.md). Apps and
 * Files start it with a jar's path. A jar with a .jad naming a main class is a CLDC program: it
 * runs and its output is shown. Anything else is a MIDlet suite: it runs on FW89's MIDP 2.0
 * classes, draws into the frame buffer that a full-screen surface shows, and takes every key of
 * that screen; the End key minimizes it. Leaving the screen ends the program and closes the app.
 */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/event.h>
#include <fw89/system/java.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <fw89/fw89.h>
#include <fw89/system/jars.h>

#define TEXT_MAX 2048

struct state {
	fw89_app *app;
	struct java_jar current; /* path "": no program yet */
	char text[TEXT_MAX + 1];
	size_t len;
	fw89_screen *run_screen; /* the run screen while it exists */
	fw89_element image; /* the MIDlet's frame on it, -1 while there is none */
	bool drew;     /* the MIDlet has drawn: its screen is its frame, also once that is gone */
	unsigned frame;
	bool midlet_shown;  /* the run screen shows a MIDlet's frame, not a program's output */
	bool ended;        /* the run is over; its screen stays */
	/* Of a MIDlet that ended before it drew: the text that says why, NULL for none. What it printed is
	   shown in its place when asked for. */
	const char *why;
	bool details;
	bool show_pending; /* a start from the console: the next Java event shows the screen */
	bool started;      /* the run screen's run was started here (leaving it stops it) */
	bool paused;       /* the app is in the background: its run is not shown */
	/* A start asked for while another jar ran: it waits for that run to end. */
	struct java_jar next;
	bool next_pending;
	bool asking; /* next waits for the dialog's answer too */
	char link[FW89_JAVA_PATH_MAX + 1]; /* what the dialog asks about opening */
};

/* --- CLDC programs: the output ------------------------------------------------------------- */

static void output_build(fw89_screen *s) {
	fw89_app *app = fw89_screen_app(s);
	struct state *st = fw89_app_data(app);
	if (!st->current.path[0]) {
		/* Opened by itself, or with a file it can't run: text says which. */
		fw89_screen_set_title(s, fw89_tr("j2me.name"));
		fw89_screen_set_empty_message(s, FW89_ICON_COFFEE,
		        fw89_tr(st->next_pending ? "j2me.stopping"
		                : st->len        ? "j2me.failed"
		                                 : "j2me.no_program"),
		        st->next_pending ? NULL
		        : st->len        ? st->text
		                  : fw89_tr(fw89_device_has_card_slot() ? "j2me.where" : "j2me.where_phone"));
		fw89_screen_set_softkeys(s, fw89_tr("apps.name"), FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	if (st->why && !st->details) {
		fw89_title_data(s, st->current.title);
		fw89_screen_set_empty_message(s, FW89_ICON_CARDS, fw89_tr(st->why), NULL);
		fw89_screen_set_softkeys(
		        s, st->len ? fw89_tr("calls.details") : NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_title_data(s, st->current.name);
	bool runs = st->started && !st->ended;
	fw89_screen_set_softkeys(s, runs ? fw89_tr("j2me.stop") : NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
	if (runs)
		fw89_screen_set_title_badge(s, fw89_tr("j2me.running"));
	if (st->len == 0)
		fw89_screen_set_empty_message(s, FW89_ICON_CARDS, st->current.main,
		        fw89_tr(st->ended ? "j2me.ended" : "j2me.waiting"));
	else
		fw89_textview_log(s, st->text);
}

static bool output_key(fw89_screen *s, const struct fw89_key *k) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	if (k->type == FW89_KEY_PRESS && st->why && st->len &&
	        k->role == (st->details ? FW89_KEY_ROLE_SOFT_RIGHT : FW89_KEY_ROLE_SOFT_LEFT)) {
		st->details = !st->details;
		fw89_screen_rebuild(s);
		return true;
	}
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	if (!st->current.path[0]) {
		fw89_app_start("apps", NULL);
		return true;
	}
	if (!st->started || st->ended)
		return false;
	fw89_java_stop();
	fw89_toast_show(fw89_tr("j2me.stopping"), FW89_ICON_INFO);
	return true;
}

/* The output so far, on the screen: the newest TEXT_MAX bytes. Changed: the screen is made again
   even without new output. */
static void drain(fw89_app *app, bool changed) {
	struct state *st = fw89_app_data(app);
	char buf[256];
	int n;

	while ((n = fw89_java_read_output(buf, sizeof(buf))) > 0) {
		for (int i = 0; i < n; i++) {
			unsigned char c = (unsigned char)buf[i];
			if (c == '\r' || (c < 0x20 && c != '\n' && c != '\t'))
				continue;
			if (st->len == TEXT_MAX) {
				size_t from = TEXT_MAX / 2;
				while (from < TEXT_MAX && ((unsigned char)st->text[from] & 0xC0) == 0x80)
					from++;
				st->len = TEXT_MAX - from;
				memmove(st->text, st->text + from, st->len);
			}
			st->text[st->len++] = (char)c;
			changed = true;
		}
		st->text[st->len] = 0;
	}
	if (changed && st->run_screen)
		fw89_screen_rebuild(st->run_screen);
}

/* Why a MIDlet ended before it drew anything. */
static const char *why_ended(const struct state *st, const struct fw89_java_status *js) {
	char jad[FW89_JAVA_PATH_MAX + 1];
	struct jar_info info;
	jar_jad(st->current.path, jad, sizeof(jad));
	switch (jar_suite(st->current.path, jad, &info)) {
		case -EBADMSG:
			return "files.err_jar";
		case -ENOEXEC:
			return "files.err_midlet";
		default:
			return js->state == FW89_JAVA_EXITED && !js->code ? "j2me.ended" : "j2me.crashed";
	}
}

/* The run is over: what it printed, or why it could not start. */
static void drain_end(fw89_app *app, const struct fw89_java_status *js, bool changed) {
	struct state *st = fw89_app_data(app);
	bool no_memory = js->state == FW89_JAVA_FAILED && js->code == -ENOMEM;
	if (changed && st->midlet_shown && !no_memory)
		st->why = why_ended(st, js);
	drain(app, changed);
	if (!no_memory)
		return;
	snprintf(st->text, sizeof(st->text), "%s", fw89_tr("j2me.no_memory"));
	st->len = strlen(st->text);
	if (st->run_screen)
		fw89_screen_rebuild(st->run_screen);
}

/* --- MIDlets: the full-screen frame -------------------------------------------------------- */

static void midlet_build(fw89_screen *s) {
	fw89_app *app = fw89_screen_app(s);
	struct state *st = fw89_app_data(app);
	int w, h;
	if (st->ended && fw89_java_has_frame(&w, &h) < 0) {
		/* Something else was in front since the run ended: its last frame went with this screen. */
		st->image = -1;
		fw89_title_data(s, st->current.title);
		fw89_screen_set_empty_message(s, FW89_ICON_CARDS, fw89_tr("j2me.ended"), NULL);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_screen_set_layout(s, FW89_SCREEN_LAYOUT_FULL_SCREEN);
	/* The frame is shown where javad keeps it: building draws the newest pixels. */
	st->image = fw89_panel_add_java_frame(s, fw89_screen_set_panel(s, 0), 0);
	st->drew |= st->image >= 0;
}

/* Every key is the MIDlet's, the End key included only as the way back. */
static bool midlet_key(fw89_screen *s, const struct fw89_key *k) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	if (k->role == FW89_KEY_ROLE_END && k->type == FW89_KEY_PRESS)
		return false;
	if (st->ended) {
		/* Not the release of the key that ended it. */
		if (k->type == FW89_KEY_PRESS)
			fw89_screen_pop(s);
		return true;
	}
	fw89_java_send_key(k);
	return true;
}

/* --- A run's screen ------------------------------------------------------------------------- */

/* A MIDlet that ended before it drew anything shows what it printed: that says why. */
static bool shows_frame(const struct state *st) {
	return st->midlet_shown && (!st->ended || st->drew);
}

static void run_build(fw89_screen *s) {
	(shows_frame(fw89_app_data(fw89_screen_app(s))) ? midlet_build : output_build)(s);
}

static bool run_key(fw89_screen *s, const struct fw89_key *k) {
	return (shows_frame(fw89_app_data(fw89_screen_app(s))) ? midlet_key : output_key)(s, k);
}

/* Leaving the screen ends the program: nothing else would show its output. */
static void run_destroy(fw89_screen *s) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	st->run_screen = NULL;
	st->image = -1;
	if (st->started)
		fw89_java_stop();
	st->started = false;
	fw89_app_set_switcher_name(st->app, NULL);
}

/* The run's screen, on the UI thread, with the error of a start that failed. */
static void show(struct state *st) {
	fw89_app_set_switcher_name(st->app, st->current.path[0] ? st->current.title : NULL);
	st->image = -1;
	st->drew = false;
	if (st->run_screen)
		fw89_screen_rebuild(st->run_screen);
	if (st->len && st->midlet_shown)
		fw89_error_show(st->text);
}

/* Starts the jar. 0, or the error of fw89_java_start_program(). */
static int start(struct state *st, const struct java_jar *j) {
	st->len = 0;
	st->text[0] = 0;
	st->current = *j;
	st->ended = st->details = false;
	st->why = NULL;
	st->midlet_shown = j->kind != JAR_CLDC;
	/* What the run before printed after its screen had gone. */
	char old[64];
	while (fw89_java_read_output(old, sizeof(old)) > 0)
		;
	int ret = j->kind == JAR_CLDC ? fw89_java_start_program(j->path, j->main) : fw89_java_start_midlet(j->path);
	st->started = ret == 0;
	if (ret == 0 && st->paused)
		fw89_java_set_visible(false);
	if (ret == -EBUSY) {
		struct fw89_java_status js;
		bool stuck = fw89_java_get_status(&js) == 0 && js.state == FW89_JAVA_STUCK;
		snprintf(st->text, sizeof(st->text), "%s", fw89_tr(stuck ? "j2me.stuck" : "j2me.busy"));
		st->len = strlen(st->text);
	} else if (ret != 0) {
		snprintf(st->text, sizeof(st->text), "%s: %s (%d)", fw89_tr("j2me.failed"),
		        (const char *)j->name, ret);
		st->len = strlen(st->text);
	}
	return ret;
}

/* --- What a MIDlet asks the phone to open -------------------------------------------------- */

static void ask_link(struct state *st);

static void link_chosen(fw89_screen *s, bool left) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	char url[sizeof(st->link)];
	strcpy(url, st->link);
	st->link[0] = 0;
	if (!left)
		ask_link(st);
	else if (!strncmp(url, "tel:", 4))
		fw89_call_dial(url + 4);
	else
		fw89_app_start("agave", url);
}

static void ask_link(struct state *st) {
	if (st->paused || st->asking || st->link[0] || !st->run_screen ||
	        !fw89_java_take_link(st->link, sizeof(st->link)))
		return;
	bool dial = !strncmp(st->link, "tel:", 4);
	struct fw89_dialog d = {.icon = dial ? FW89_ICON_DEVICE_MOBILE : FW89_ICON_GLOBE,
	        .title = fw89_tr(dial ? "j2me.dial_title" : "j2me.link_title"),
	        .subject = dial ? st->link + 4 : NULL,
	        .text = dial ? NULL : st->link,
	        .accept_label = fw89_tr("files.open"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = link_chosen};
	fw89_dialog_show(st->run_screen, &d);
}

static bool running(void) {
	struct fw89_java_status js;
	return fw89_java_get_status(&js) == 0 && js.state == FW89_JAVA_RUNNING;
}

/* A file that can't be run, or a run that can't be shown: says why, over a program that runs in a
   dialog. */
static void fail(struct state *st, const char *key) {
	if (st->started) {
		fw89_error_show(fw89_tr(key));
		return;
	}
	memset(&st->current, 0, sizeof(st->current));
	st->midlet_shown = false;
	st->why = NULL;
	snprintf(st->text, sizeof(st->text), "%s", fw89_tr(key));
	st->len = strlen(st->text);
	show(st);
}

/* The waiting start, once the run before has ended.
   A start that failed shows why, never a MIDlet's screen: the frame there is another run's. */
static void launch_next(struct state *st) {
	st->next_pending = st->asking = false;
	if (start(st, &st->next) != 0)
		st->midlet_shown = false;
	show(st);
}

/* The text KEY with {running} and {next} filled in. */
static void stop_text(
        char *out, size_t len, const char *key, const char *running_name, const char *next_name) {
	const char *t = fw89_tr(key);
	size_t n = 0;
	out[0] = 0;
	while (*t && n + 1 < len) {
		const char *v = NULL;
		if (!strncmp(t, "{running}", 9))
			v = running_name;
		else if (!strncmp(t, "{next}", 6))
			v = next_name;
		if (v) {
			n += (size_t)snprintf(out + n, len - n, "%s", v);
			if (n >= len)
				n = len - 1;
			t += v == running_name ? 9 : 6;
		} else {
			out[n++] = *t++;
			out[n] = 0;
		}
	}
}

static void stop_chosen(fw89_screen *s, bool left) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	if (!st->asking)
		return; /* another start took the place of the one in the question */
	st->asking = false;
	if (!left) {
		st->next_pending = false;
		ask_link(st);
	} else if (running())
		/* The run's state event (javad publishes it last, once the VM's thread is done) starts
		   the next one. */
		fw89_java_stop();
	else
		launch_next(st);
}

/* Starts j and shows it. A run of another jar is stopped first if the user agrees; a run of this
   one comes back to the front. */
static void request(struct state *st, const struct java_jar *j) {
	if (running() && st->started && !strcmp(st->current.path, j->path))
		return;
	st->next = *j;
	if (!running()) {
		launch_next(st);
		return;
	}
	st->next_pending = true;
	if (!st->started) {
		/* A run whose screen is gone (the switcher closed Java) is being stopped: this one
		   starts once it has ended, or says why not. */
		fw89_screen_rebuild(st->run_screen);
		return;
	}
	char text[160];
	stop_text(text, sizeof(text), "j2me.stop_text", st->current.title, j->title);
	struct fw89_dialog d = {.icon = FW89_ICON_CARDS,
	        .tone = FW89_DIALOG_WARNING,
	        .title = fw89_tr("j2me.stop_title"),
	        .text = text,
	        .accept_label = fw89_tr("j2me.stop"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = stop_chosen};
	st->asking = true;
	st->link[0] = 0;
	fw89_dialog_show(st->run_screen, &d);
}

static void run_event(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	if (st->next_pending && !st->asking && !running()) {
		launch_next(st);
		return;
	}
	if (st->show_pending) {
		/* "fw89 j2me run" started the run from the console thread: its first event
		   (the VM started) brings the screen up, here on the UI thread. */
		st->show_pending = false;
		show(st);
	}
	if (!st->run_screen)
		return;
	if (st->midlet_shown) {
		if (st->ended && st->drew)
			return;
		struct fw89_java_status js;
		bool known = fw89_java_get_status(&js) == 0;
		if (known && js.state == FW89_JAVA_STUCK) {
			/* Its stop was not taken: what it draws is not to be shown. */
			st->started = false;
			fail(st, "j2me.stuck");
			return;
		}
		if (known && js.state != FW89_JAVA_RUNNING) {
			bool changed = !st->ended;
			st->ended = true;
			if (!st->drew) {
				drain_end(app, &js, changed);
				return;
			}
			/* The MIDlet ended by itself: its last frame stays, a key goes back. */
			if (st->image >= 0)
				st->frame = (unsigned)fw89_java_show_new_frame(st->run_screen, st->image);
			fw89_toast_show(fw89_tr("j2me.ended"), FW89_ICON_INFO);
			return;
		}
		if (st->image < 0) {
			/* The screen was pushed before the MIDlet drew: its first frame is here
			 * now, and the build shows it. */
			fw89_screen_rebuild(st->run_screen);
			return;
		}
		st->frame = (unsigned)fw89_java_show_new_frame(st->run_screen, st->image);
	} else {
		struct fw89_java_status js;
		bool over = st->started && fw89_java_get_status(&js) == 0 && js.state != FW89_JAVA_RUNNING &&
		            js.state != FW89_JAVA_STUCK;
		bool changed = over && !st->ended;
		st->ended |= over;
		if (over)
			drain_end(app, &js, changed);
		else
			drain(app, changed);
	}
}

static void event(const struct fw89_system_event *ev, void *ctx) {
	(void)ev;
	run_event(ctx);
	ask_link(fw89_app_data(ctx));
}

/* Without its jar a program can load nothing more. */
static void card_event(const struct fw89_event *ev, void *ctx) {
	struct state *st = fw89_app_data(ctx);
	if (ev->data.card.state == FW89_CARD_MOUNTED || !st->started || st->ended ||
	        strncmp(st->current.path, FW89_FOLDER_CARD "/", sizeof(FW89_FOLDER_CARD)))
		return;
	char text[200];
	stop_text(text, sizeof(text), "j2me.card_out", st->current.title, NULL);
	fw89_screen_pop(st->run_screen);
	fw89_error_show(text);
}

/* --- The app -------------------------------------------------------------------------------- */

/* A jar anywhere, with the .jad beside it (same name, .jad for .jar), from Apps or Files. A .jad
   runs the jar it names. Back from its screen returns to where it was opened. */
static void j2me_open(fw89_app *app, const char *arg) {
	struct state *st = fw89_app_data(app);
	char named[FW89_JAVA_PATH_MAX + 1];
	const char *jad = NULL;
	size_t len = strlen(arg);
	struct java_jar j;
	if (arg[0] == '/' && len > 4 && len <= FW89_JAVA_PATH_MAX && !strcasecmp(arg + len - 4, ".jad")) {
		if (!jar_of_jad(arg, named, sizeof(named))) {
			fail(st, "j2me.no_jar");
			return;
		}
		jad = arg;
		arg = named;
	}
	if (strchr(arg, ';') || !jar_describe(&j, arg, jad)) {
		fail(st, "j2me.cant_open");
		return;
	}
	struct jar_info info;
	if (!j.titled && jar_info(arg, NULL, &info) == 0 && info.name[0])
		snprintf(j.title, sizeof(j.title), "%s", info.name);
	request(st, &j);
}

static const struct fw89_screen_definition run_def = {
        .id = "run", .build = run_build, .key = run_key, .destroy = run_destroy};

static int j2me_create(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	if (!st) {
		st = calloc(1, sizeof(*st));
		if (!st)
			return -ENOMEM;
		fw89_app_set_data(app, st);
	}
	st->app = app;
	st->image = -1;
	fw89_system_event_subscribe(app, FW89_SYSTEM_EVENT_JAVA, event, app);
	fw89_event_subscribe(app, FW89_EVENT_CARD, card_event, app);
	st->run_screen = fw89_screen_push(app, &run_def, NULL);
	return st->run_screen ? 0 : -ENOMEM;
}

static void j2me_destroy(fw89_app *app) {
	free(fw89_app_data(app));
}

/* The VM applies the suite’s background policy between time slices. */
static void j2me_pause(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	st->paused = true;
	fw89_java_set_visible(false);
}

static void j2me_resume(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	st->paused = false;
	fw89_java_set_visible(true);
	ask_link(st);
}

/* The console's words for enum fw89_java_scale and enum fw89_java_platform. */
static const char *const scale_words[] = {"fit", "smooth", "integer", "fill", "off"};
#define N_SCALES (sizeof(scale_words) / sizeof(scale_words[0]))
static const char *const platform_words[] = {"auto", "fw89", "siemens"};
#define N_PLATFORMS (sizeof(platform_words) / sizeof(platform_words[0]))

struct named {
	const char *name; /* NULL: all of them are printed */
	struct java_jar jar;
};

static int look(void *ctx, const char *path, bool folder) {
	struct named *w = ctx;
	(void)folder;
	if (!jar_describe(&w->jar, path, NULL))
		return 0;
	if (w->name)
		return strcmp(w->jar.name, w->name) == 0;
	printf("j2me: %s %s %s\n", (const char *)w->jar.name,
	        w->jar.kind == JAR_MIDLET ? "MIDlet" : "CLDC", (const char *)w->jar.main);
	return 0;
}

/* Looks through the folders of the phone and the card: 1 once look() found the one it wants. */
static int look_through(struct named *w) {
	int ret = jars_walk(FW89_FOLDER_PHONE, false, look, w);
	return ret == 1 ? ret : jars_walk(FW89_FOLDER_CARD, false, look, w);
}

/* fw89 j2me list: the jars and their main classes; fw89 j2me run NAME: one of them; fw89 j2me
   open PATH: a jar anywhere, as Files opens it (a run going on asks first); fw89 j2me centre
   NAME auto|off|WxH: its "Centre on screen" option (D74); fw89 j2me scale NAME
   fit|smooth|integer|fill|off: its "Scale to screen" option; fw89 j2me platform NAME
   auto|fw89|siemens: its "Phone name" option. */
static int j2me_command(fw89_app *app, int argc, char *argv[]) {
	struct state *st = fw89_app_data(app);
	if (argc == 1 && strcmp(argv[0], "list") == 0) {
		struct named all = {0};
		look_through(&all);
	} else if (argc == 2 && strcmp(argv[0], "open") == 0) {
		j2me_open(app, argv[1]);
		printf("j2me: opened %s\n", argv[1]);
	} else if (argc == 3 && strcmp(argv[0], "centre") == 0) {
		struct fw89_java_options o;
		unsigned w, h;
		fw89_java_get_options(argv[1], &o);
		if (strcmp(argv[2], "auto") == 0) {
			o.centre = FW89_JAVA_CENTRE_AUTO;
		} else if (strcmp(argv[2], "off") == 0) {
			o.centre = FW89_JAVA_CENTRE_OFF;
		} else if (sscanf(argv[2], "%ux%u", &w, &h) == 2 && w && h && w <= 0xffff && h <= 0xffff) {
			o.centre = FW89_JAVA_CENTRE_ON;
			o.w = (uint16_t)w;
			o.h = (uint16_t)h;
		} else {
			printf("j2me: usage centre JAR auto | off | WxH\n");
			return -EINVAL;
		}
		int ret = fw89_java_set_options(argv[1], &o);
		printf("j2me: centre %s %s %d\n", argv[1], argv[2], ret);
		return ret < 0 ? -1 : 0;
	} else if (argc == 3 && strcmp(argv[0], "scale") == 0) {
		struct fw89_java_options o;
		fw89_java_get_options(argv[1], &o);
		unsigned i = 0;
		while (i < N_SCALES && strcmp(argv[2], scale_words[i]) != 0)
			i++;
		if (i == N_SCALES) {
			printf("j2me: usage scale JAR fit | smooth | integer | fill | off\n");
			return -EINVAL;
		}
		o.scale = (uint8_t)i;
		int ret = fw89_java_set_options(argv[1], &o);
		printf("j2me: scale %s %s %d\n", argv[1], argv[2], ret);
		return ret < 0 ? -1 : 0;
	} else if (argc == 3 && !strcmp(argv[0], "background")) {
		int mode = !strcmp(argv[2], "run")     ? FW89_JAVA_RUN
		           : !strcmp(argv[2], "delay") ? FW89_JAVA_DELAY
		           : !strcmp(argv[2], "pause") ? FW89_JAVA_PAUSE
		                                       : -1;
		int rc = fw89_java_background_set(argv[1], mode);
		printf("j2me: background %s %s %d\n", argv[1], argv[2], rc);
		return rc;
	} else if (argc == 3 && strcmp(argv[0], "platform") == 0) {
		struct fw89_java_options o;
		fw89_java_get_options(argv[1], &o);
		unsigned i = 0;
		while (i < N_PLATFORMS && strcmp(argv[2], platform_words[i]) != 0)
			i++;
		if (i == N_PLATFORMS) {
			printf("j2me: usage platform JAR auto | fw89 | siemens\n");
			return -EINVAL;
		}
		o.platform = (uint8_t)i;
		int ret = fw89_java_set_options(argv[1], &o);
		printf("j2me: platform %s %s %d\n", argv[1], argv[2], ret);
		return ret < 0 ? -1 : 0;
	} else if (argc == 2 && strcmp(argv[0], "run") == 0) {
		struct named one = {.name = argv[1]};
		if (look_through(&one) != 1)
			return -ENOENT;
		struct fw89_java_status js;
		if (fw89_java_get_status(&js) == 0 &&
		        (js.state == FW89_JAVA_RUNNING || js.state == FW89_JAVA_STUCK)) {
			/* The run going on keeps its screen and its state: leaving that screen still stops
			   it. */
			printf("j2me: FAIL %d\n", -EBUSY);
			return -1;
		}
		int ret = start(st, &one.jar);
		if (ret == 0)
			printf("j2me: started %s\n", (const char *)one.jar.main);
		else
			printf("j2me: FAIL %d\n", ret);
		/* The app comes to the front, and the run's screen follows with the run's first event. */
		fw89_app_start("j2me", NULL);
		st->show_pending = ret == 0;
		return ret < 0 ? -1 : 0;
	} else {
		printf("j2me: usage list | run JAR | open PATH | centre JAR auto|off|WxH | "
		       "scale JAR fit|smooth|integer|fill|off | platform JAR auto|fw89|siemens\n");
		return -EINVAL;
	}
	return 0;
}

const struct fw89_app_definition fw89_app_j2me = {
        .id = "j2me",
        .name = "j2me.name",
        .status_line = "j2me.status",
        .icon = FW89_ICON_COFFEE,
        .hidden_in_menu = true,
        .create = j2me_create,
        .resume = j2me_resume,
        .pause = j2me_pause,
        .destroy = j2me_destroy,
        .open = j2me_open,
        .console_command = j2me_command};
