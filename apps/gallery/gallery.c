/* SPDX-License-Identifier: MIT */
/* 7cmOS gallery adapted to FW89. The worker owns the index while scanning
 * and the next page while decoding. Only finished pages reach the UI. */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/picture.h>
#include <fw89/system/ui.h>
#include <fw89/system/fs.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <fw89/fw89.h>

enum {
	PAGE = 9,
	LIMIT = 512,
	PATH_BYTES = 256
};
enum {
	ALL,
	PHOTOS,
	SHOTS,
	REFRESH
};
static const char *const labels[] = {
        "gallery.name", "gallery.photos", "gallery.shots", "gallery.refresh"};
struct item {
	time_t modified;
	char *path;
};
struct thumbnail {
	int w, h;
	unsigned turn;
	uint16_t px[];
};

struct gallery {
	struct item *items;
	unsigned count, at, album, page;
	bool mounted, partial, scan, busy, failed;
	atomic_bool cancel, done;
	pthread_t worker;
	struct fw89_surface *grid;
	struct thumbnail *pics[PAGE];
	int cell_w, cell_h; /* of the narrowest column */
	int timer;
	fw89_screen *screen;
	char shots[PATH_BYTES]; /* Settings' screenshot location, "" for the default */
};
static struct gallery g;

static int newest(const void *a, const void *b) {
	const struct item *x = a, *y = b;
	if (x->modified != y->modified)
		return x->modified > y->modified ? -1 : 1;
	return strcmp(y->path, x->path);
}

static void collect(const char *dir, int depth) {
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *e;
	while (!atomic_load(&g.cancel) && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char path[PATH_BYTES];
		if (fw89_path_join(dir, e->d_name, path, sizeof(path)) < 0) {
			g.partial = true;
			continue;
		}
		struct stat st;
		if (stat(path, &st))
			continue;
		if (S_ISDIR(st.st_mode)) {
			if (depth)
				collect(path, depth - 1);
			continue;
		}
		if (!S_ISREG(st.st_mode) || !fw89_picture_name(path))
			continue;
		struct item item = {.modified = st.st_mtime, .path = path};
		unsigned i = g.count;
		if (i == LIMIT) {
			g.partial = true;
			i--;
			if (newest(&item, &g.items[i]) >= 0)
				continue;
		}
		item.path = strdup(path);
		if (!item.path) {
			g.partial = true;
			break;
		}
		if (g.count == LIMIT)
			free(g.items[i].path);
		else
			g.count++;
		while (i && newest(&item, &g.items[i - 1]) < 0) {
			g.items[i] = g.items[i - 1];
			i--;
		}
		g.items[i] = item;
	}
	closedir(d);
}

static bool progress(unsigned value, void *ctx) {
	(void)ctx;
	(void)value;
	return !atomic_load(&g.cancel);
}

static void *load(void *arg) {
	(void)arg;
	if (g.scan) {
		const char *roots[] = {FW89_FOLDER_PHONE, FW89_FOLDER_CARD};
		const char *folders[] = {"Pictures", "DCIM", "Screenshots", "Images"};
		/* Settings' screenshot location, unless a folder scanned here holds it. */
		bool own = g.shots[0] && g.album != PHOTOS;
		for (int i = 0; i <= (int)g.mounted; i++) {
			for (int j = 0; j < 4 && !atomic_load(&g.cancel); j++) {
				if ((g.album == PHOTOS && j > 1) || (g.album == SHOTS && j != 2))
					continue;
				char dir[64];
				if (fw89_path_join(roots[i], folders[j], dir, sizeof(dir)))
					continue;
				if (own && fw89_path_is_within(g.shots, dir))
					own = false;
				collect(dir, 2);
			}
		}
		if (own && !atomic_load(&g.cancel))
			collect(g.shots, 2);
	} else {
		for (unsigned i = 0; i < PAGE && g.page + i < g.count && !atomic_load(&g.cancel); i++) {
			const char *path = g.items[g.page + i].path;
			struct fw89_picture_info info;
			bool sideways = !fw89_picture_get_info(path, &info) && info.quarter_turns % 2;
			struct fw89_picture_options o = {.max_width = (sideways ? g.cell_h : g.cell_w) - 6,
			        .max_height = (sideways ? g.cell_w : g.cell_h) - 6,
			        .background_rgb = 0xffffff,
			        .progress = progress,
			        .mode = FW89_PICTURE_MODE_PREVIEW};
			struct fw89_picture *p = NULL;
			if (fw89_picture_open(path, &o, &p) && !atomic_load(&g.cancel)) {
				o.mode = 0;
				fw89_picture_open(path, &o, &p);
			}
			if (!p)
				continue;
			/* An animated file can hold a decoder and an open descriptor.
			 * Keep only its first frame, including when the app goes to the background. */
			if (p->width <= o.max_width && p->height <= o.max_height) {
				size_t bytes = p->width * p->height * sizeof(uint16_t);
				struct thumbnail *t = malloc(sizeof(*t) + bytes);
				if (t) {
					t->w = p->width;
					t->h = p->height;
					t->turn = p->info.quarter_turns & 3;
					memcpy(t->px, p->pixels, bytes);
					g.pics[i] = t;
				}
			}
			fw89_picture_close(p);
		}
	}
	atomic_store(&g.done, true);
	fw89_app_post(g.timer);
	return NULL;
}

static void clear_page(void) {
	for (unsigned i = 0; i < PAGE; i++) {
		free(g.pics[i]);
		g.pics[i] = NULL;
	}
}

static void clear_index(void) {
	for (unsigned i = 0; i < g.count; i++)
		free(g.items[i].path);
	g.count = g.at = 0;
	g.partial = false;
}

static void poll_page(void *ctx);

static void start(bool scan) {
	if (g.timer <= 0)
		g.timer = fw89_app_listen(fw89_screen_app(g.screen), poll_page, NULL);
	if (g.timer <= 0) {
		g.failed = true;
		return;
	}
	g.scan = scan;
	if (scan)
		fw89_screenshot_get_chosen_folder(g.shots, sizeof(g.shots));
	g.page = g.at / PAGE * PAGE;
	atomic_store(&g.cancel, false);
	atomic_store(&g.done, false);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 64 * 1024);
	struct sched_param sp = {.sched_priority = 95};
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	int err = pthread_create(&g.worker, &attr, load, NULL);
	if (err == EPERM) {
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		err = pthread_create(&g.worker, &attr, load, NULL);
	}
	pthread_attr_destroy(&attr);
	g.failed = err != 0;
	g.busy = !g.failed;
	if (!g.busy) {
		fw89_timer_stop(g.timer);
		g.timer = 0;
	}
}

static void poll_page(void *ctx) {
	(void)ctx;
	if (!g.busy || !atomic_load(&g.done))
		return;
	pthread_join(g.worker, NULL);
	g.busy = false;
	if (g.scan || atomic_load(&g.cancel)) {
		clear_page();
		g.scan = false;
		if (g.count)
			start(false);
	}
	if (!g.busy) {
		fw89_timer_stop(g.timer);
		g.timer = 0;
	}
	fw89_screen_rebuild(g.screen);
}

static void draw(unsigned i) {
	int column = i % 3, x = column * g.grid->width / 3, y = (int)(i / 3) * g.cell_h;
	/* A line between the tiles, none at the screen's edge. */
	int w = (column + 1) * g.grid->width / 3 - x - (column < 2), h = g.cell_h - 1;
	fw89_surface_fill_rectangle(g.grid, x, y, w, h,
	        fw89_theme_color(g.page + i == g.at ? FW89_COLOR_ACCENT : FW89_COLOR_DIVIDER));
	fw89_surface_fill_rectangle(g.grid, x + 2, y + 2, w - 4, h - 4, fw89_theme_color(FW89_COLOR_SURFACE));
	if (g.busy)
		return;
	struct thumbnail *p = g.pics[i];
	if (!p) {
		fw89_surface_draw_line(g.grid, x + 7, y + 7, x + w - 7, y + h - 7, fw89_theme_color(FW89_COLOR_TEXT_SECONDARY));
		return;
	}
	int tw = p->w, th = p->h;
	unsigned turn = p->turn;
	x += (w - (turn % 2 ? th : tw)) / 2;
	y += (h - (turn % 2 ? tw : th)) / 2;
	for (int r = 0; r < th; r++)
		for (int c = 0; c < tw; c++) {
			int dx = turn == 1 ? th - 1 - r : turn == 2 ? tw - 1 - c : turn == 3 ? r : c;
			int dy = turn == 1 ? c : turn == 2 ? th - 1 - r : turn == 3 ? tw - 1 - c : r;
			g.grid->pixels[(y + dy) * g.grid->stride + x + dx] = p->px[r * tw + c];
		}
}

static void build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr(labels[g.album]));
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
	/* The name below the pictures takes a caption's line, and a gap where there is room. */
	bool square = fw89_display_is_square();
	int name = square ? 12 : 20;
	fw89_screen_set_layout(s, FW89_SCREEN_LAYOUT_NO_PADDING);
	if (!g.grid) {
		int w, h;
		fw89_panel_get_inner_size(s, &w, &h);
		g.cell_w = w / 3;
		g.cell_h = (h - name) / 3;
		if (g.cell_w > 8 && g.cell_h > 8)
			g.grid = fw89_surface_create(w, g.cell_h * 3);
	}
	if (!g.grid || g.failed) {
		fw89_screen_set_empty_message(s, FW89_ICON_WARNING, fw89_tr("gallery.error"), NULL);
		return;
	}
	if (!g.scan && !g.count && !g.mounted) {
		fw89_screen_set_empty_message(s, FW89_ICON_SIM_CARD, fw89_tr("files.no_card"), fw89_tr("files.no_card_hint"));
		return;
	}
	if (g.scan || !g.count) {
		fw89_screen_set_empty_message(s, FW89_ICON_FILE_IMAGE, fw89_tr(g.scan ? "gallery.scan" : "gallery.empty"),
		        g.scan || g.album == PHOTOS ? NULL : fw89_tr("shot.hint"));
		return;
	}
	char text[32];
	snprintf(text, sizeof(text), "%u/%u%s", g.at + 1, g.count, g.partial ? "+" : "");
	fw89_screen_set_title_badge(s, text);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
	fw89_surface_fill_rectangle(g.grid, 0, 0, g.grid->width, g.grid->height, fw89_theme_color(FW89_COLOR_BACKGROUND));
	for (unsigned i = 0; i < PAGE && g.page + i < g.count; i++)
		draw(i);
	fw89_element root = fw89_screen_set_panel(s, square ? FW89_GAP_0 : FW89_GAP_XS);
	fw89_panel_add_image(s, root, 0, g.grid->pixels, g.grid->width, g.grid->height, g.grid->stride);
	fw89_panel_add_text(s, root, FW89_ELEMENT_FILL | FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CAPTION,
	        FW89_COLOR_TEXT, fw89_path_file_name(g.items[g.at].path));
}

static void stop(void) {
	if (g.busy) {
		atomic_store(&g.cancel, true);
		pthread_join(g.worker, NULL);
		g.busy = false;
	}
	clear_page();
	clear_index();
}

static void choose(fw89_screen *s, int choice) {
	if (choice < 0)
		return;
	stop();
	if (choice != REFRESH)
		g.album = choice;
	struct fw89_status st;
	fw89_status_get(&st);
	g.mounted = st.card == FW89_CARD_MOUNTED;
	start(true);
	fw89_screen_rebuild(s);
}

static void card_changed(const struct fw89_event *ev, void *ctx) {
	(void)ctx;
	if ((ev->data.card.state == FW89_CARD_MOUNTED) != g.mounted)
		choose(g.screen, REFRESH);
}

/* Pictures gets the album, so that it goes through it in the same order. */
static int show(void) {
	size_t len = 32, at;
	for (unsigned i = 0; i < g.count; i++)
		len += strlen(g.items[i].path) + 1;
	char *arg = malloc(len);
	if (!arg)
		return fw89_app_start("pictures", g.items[g.at].path);
	at = (size_t)snprintf(arg, len, "list:%u", g.at);
	for (unsigned i = 0; i < g.count; i++)
		at += (size_t)snprintf(arg + at, len - at, "\n%s", g.items[i].path);
	int err = fw89_app_start("pictures", arg);
	free(arg);
	return err;
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		const char *options[4];
		for (int i = 0; i < 4; i++)
			options[i] = fw89_tr(labels[i]);
		fw89_sheet(s, fw89_tr("ui.options"), options, 4, g.album, choose);
		return true;
	}
	if (g.scan || !g.count || g.failed)
		return false;
	if (k->role == FW89_KEY_ROLE_CENTER) {
		if (show())
			fw89_error_show(fw89_tr("gallery.open_failed"));
		return true;
	}
	int delta;
	switch (k->role) {
		case FW89_KEY_ROLE_LEFT:
			delta = -1;
			break;
		case FW89_KEY_ROLE_RIGHT:
			delta = 1;
			break;
		case FW89_KEY_ROLE_UP:
			delta = -3;
			break;
		case FW89_KEY_ROLE_DOWN:
			delta = 3;
			break;
		default:
			return false;
	}
	int next = (int)g.at + delta;
	g.at = next < 0 ? g.count - 1 : (unsigned)next >= g.count ? 0 : (unsigned)next;
	if (g.at / PAGE * PAGE != g.page) {
		if (g.busy)
			atomic_store(&g.cancel, true);
		else {
			clear_page();
			start(false);
		}
	}
	fw89_screen_rebuild(s);
	return true;
}

static const struct fw89_screen_definition grid = {.id = "gallery", .build = build, .key = key};

static void destroy(fw89_app *app) {
	(void)app;
	stop();
	if (g.grid)
		fw89_surface_destroy(g.grid);
	free(g.items);
	memset(&g, 0, sizeof(g));
}

static int create(fw89_app *app) {
	g.items = calloc(LIMIT, sizeof(*g.items));
	if (!g.items)
		return -ENOMEM;
	g.scan = true;
	g.screen = fw89_screen_push(app, &grid, NULL);
	if (!g.screen || !g.grid)
		return -ENOMEM;
	fw89_event_subscribe(app, FW89_EVENT_CARD, card_changed, NULL);
	choose(g.screen, ALL);
	return 0;
}

const struct fw89_app_definition fw89_app_gallery = {.id = "gallery",
        .name = "gallery.name",
        .icon = FW89_ICON_IMAGES,
        .create = create,
        .destroy = destroy};
