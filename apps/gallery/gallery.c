/* SPDX-License-Identifier: MIT */
/* 7cmOS gallery adapted to FW89. The worker owns the index it makes while scanning
 * and the next page while decoding. Only finished indexes and pages reach the UI. */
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

#include <fw89/system/file_actions.h>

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
        "gallery.all", "gallery.photos", "gallery.shots", "gallery.refresh"};
enum {
	OPTIONS = REFRESH + 1 + FILE_ACTIONS
};
struct item {
	time_t modified;
	char *path;
};
struct index {
	struct item *items; /* room for LIMIT, the newest first */
	unsigned count;
	bool partial;
	uint32_t names; /* the sum of the paths' hashes */
};
struct thumbnail {
	int w, h;
	unsigned turn;
	uint16_t px[];
};

enum job {
	SCAN,       /* the album, with nothing to show until it is there */
	CHECK,      /* only the names, whether they are still the same */
	RESCAN,     /* the album again, behind the one shown */
	THUMBNAILS, /* the page's */
};

/* Freed by whoever is last, the app or its worker: a read can take long, and leaving doesn't wait. */
struct gallery {
	atomic_int refs;
	struct index shown, found; /* found: the worker's, for SCAN to RESCAN */
	unsigned at, album, page;
	enum job job;
	bool mounted, busy, failed;
	bool again; /* scan once the worker has stopped */
	bool stale; /* check once it has nothing else to do */
	char *gone; /* deleted here: to leave the album once the worker has stopped */
	uint8_t offered[OPTIONS]; /* what each row of the options does */
	struct {
		unsigned album;
		bool card;
	} scanned; /* what the scan goes through; the user may choose again meanwhile */
	atomic_bool cancel, done;
	pthread_t worker;
	struct fw89_surface *grid;
	struct thumbnail *pics[PAGE];
	int cell_w, cell_h; /* of the narrowest column */
	atomic_int timer;
	fw89_screen *screen;
};
static struct gallery *g;

static int newest(const void *a, const void *b) {
	const struct item *x = a, *y = b;
	if (x->modified != y->modified)
		return x->modified > y->modified ? -1 : 1;
	return strcmp(y->path, x->path);
}

static uint32_t hash(const char *path) {
	uint32_t h = 2166136261u;
	while (*path)
		h = (h ^ (uint8_t)*path++) * 16777619u;
	return h;
}

/* Without x->items only the names. */
static void collect(struct gallery *w, struct index *x, const char *dir, int depth) {
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *e;
	while (!atomic_load(&w->cancel) && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char path[PATH_BYTES];
		if (fw89_path_join(dir, e->d_name, path, sizeof(path)) < 0) {
			x->partial = true;
			continue;
		}
		struct stat st = {
		        .st_mode = e->d_type == DT_DIR ? S_IFDIR : e->d_type == DT_REG ? S_IFREG : 0};
		if ((x->items || !st.st_mode) && stat(path, &st))
			continue;
		if (S_ISDIR(st.st_mode)) {
			if (depth)
				collect(w, x, path, depth - 1);
			continue;
		}
		if (!S_ISREG(st.st_mode) || !fw89_picture_name(path))
			continue;
		x->names += hash(path);
		if (!x->items)
			continue;
		struct item item = {.modified = st.st_mtime, .path = path};
		unsigned i = x->count;
		while (i && newest(&item, &x->items[i - 1]) < 0)
			i--;
		if (i && !newest(&item, &x->items[i - 1])) /* one folder scanned is in another */
			continue;
		x->partial |= x->count == LIMIT;
		if (i == LIMIT)
			continue;
		item.path = strdup(path);
		if (!item.path) {
			x->partial = true;
			break;
		}
		if (x->count == LIMIT)
			free(x->items[--x->count].path);
		memmove(x->items + i + 1, x->items + i, (x->count - i) * sizeof(item));
		x->items[i] = item;
		x->count++;
	}
	closedir(d);
}

/* The Camera's save location, "" for its default: KEY_LOCATION of apps/camera/prefs.c. */
#define CAMERA_LOCATION_KEY 7
static void camera_folder(char *buf, size_t len) {
	static const struct fw89_setting location = {
	        CAMERA_LOCATION_KEY, FW89_SETTING_STRING, "location", 0, 0, 0, PATH_BYTES, ""};
	static const struct fw89_settings_definition camera = {"camera", 1, &location, 1};
	fw89_settings *st;
	buf[0] = '\0';
	if (fw89_settings_open(&camera, &st))
		return;
	fw89_settings_get_string(st, location.id, buf, len);
	fw89_settings_close(st);
}

static void collect_album(struct gallery *w, struct index *x) {
	const char *roots[] = {FW89_FOLDER_PHONE, FW89_FOLDER_CARD};
	const char *folders[] = {"Pictures", "DCIM", "Screenshots", "Images"};
	/* The folders chosen in Settings and in the Camera, unless one scanned here holds them. */
	char own[2][PATH_BYTES] = {"", ""};
	if (w->scanned.album != PHOTOS)
		fw89_screenshot_get_chosen_folder(own[0], sizeof(own[0]));
	if (w->scanned.album != SHOTS)
		camera_folder(own[1], sizeof(own[1]));
	for (int i = 0; i <= (int)w->scanned.card; i++) {
		for (int j = 0; j < 4 && !atomic_load(&w->cancel); j++) {
			if ((w->scanned.album == PHOTOS && j > 1) || (w->scanned.album == SHOTS && j != 2))
				continue;
			char dir[64];
			if (fw89_path_join(roots[i], folders[j], dir, sizeof(dir)))
				continue;
			for (int k = 0; k < 2; k++)
				if (fw89_path_is_within(own[k], dir))
					own[k][0] = '\0';
			collect(w, x, dir, 2);
		}
	}
	for (int k = 0; k < 2; k++)
		if (own[k][0] && !atomic_load(&w->cancel))
			collect(w, x, own[k], 2);
}

static bool progress(unsigned value, void *ctx) {
	struct gallery *w = ctx;
	(void)value;
	return !atomic_load(&w->cancel);
}

static void clear_page(struct gallery *w) {
	for (unsigned i = 0; i < PAGE; i++) {
		free(w->pics[i]);
		w->pics[i] = NULL;
	}
}

static void clear_index(struct index *x) {
	for (unsigned i = 0; i < x->count; i++)
		free(x->items[i].path);
	free(x->items);
	memset(x, 0, sizeof(*x));
}

static void put(struct gallery *w) {
	if (atomic_fetch_sub(&w->refs, 1) != 1)
		return;
	clear_page(w);
	clear_index(&w->shown);
	clear_index(&w->found);
	free(w->gone);
	free(w);
}

static void *load(void *arg) {
	struct gallery *w = arg;
	if (w->job != THUMBNAILS) {
		if (w->job != CHECK)
			w->found.items = calloc(LIMIT, sizeof(*w->found.items));
		if (w->job == CHECK || w->found.items)
			collect_album(w, &w->found);
	} else {
		for (unsigned i = 0; i < PAGE && w->page + i < w->shown.count && !atomic_load(&w->cancel); i++) {
			const char *path = w->shown.items[w->page + i].path;
			struct fw89_picture_options o = {.max_width = w->cell_w - 6,
			        .max_height = w->cell_h - 6,
			        .background_rgb = 0xffffff,
			        .progress = progress,
			        .context = w,
			        .mode = FW89_PICTURE_MODE_THUMBNAIL};
			struct fw89_picture *p = NULL;
			if (fw89_picture_open(path, &o, &p))
				continue;
			size_t bytes = p->width * p->height * sizeof(uint16_t);
			struct thumbnail *t = malloc(sizeof(*t) + bytes);
			if (t) {
				t->w = p->width;
				t->h = p->height;
				t->turn = p->info.quarter_turns & 3;
				memcpy(t->px, p->pixels, bytes);
				w->pics[i] = t;
			}
			fw89_picture_close(p);
		}
	}
	atomic_store(&w->done, true);
	fw89_app_post(w->timer);
	put(w);
	return NULL;
}

static void poll_page(void *ctx);

static void start(enum job job) {
	/* What is shown is good without the others. */
	bool needed = job == SCAN || job == THUMBNAILS;
	if (g->timer <= 0)
		g->timer = fw89_app_listen(fw89_screen_app(g->screen), poll_page, NULL);
	if (g->timer <= 0) {
		g->failed |= needed;
		return;
	}
	g->job = job;
	if (job == THUMBNAILS) {
		g->page = g->at / PAGE * PAGE;
	} else {
		clear_index(&g->found);
		g->scanned.album = g->album;
		g->scanned.card = g->mounted;
	}
	atomic_store(&g->cancel, false);
	atomic_store(&g->done, false);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 64 * 1024);
	struct sched_param sp = {.sched_priority = 95};
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	atomic_fetch_add(&g->refs, 1);
	int err = pthread_create(&g->worker, &attr, load, g);
	if (err == EPERM) {
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		err = pthread_create(&g->worker, &attr, load, g);
	}
	pthread_attr_destroy(&attr);
	if (needed)
		g->failed = err != 0;
	g->busy = !err;
	if (!g->busy) {
		atomic_fetch_sub(&g->refs, 1);
		fw89_timer_stop(g->timer);
		g->timer = 0;
	}
}

static void scan_anew(void) {
	clear_page(g);
	clear_index(&g->shown);
	g->at = 0;
	start(SCAN);
}

static void load_page(void) {
	clear_page(g);
	if (g->shown.count)
		start(THUMBNAILS);
}

/* The focus stays on its picture, or on its place once that is gone. */
static void take_found(void) {
	unsigned i = g->found.count;
	while (g->shown.count && i && strcmp(g->found.items[i - 1].path, g->shown.items[g->at].path))
		i--;
	if (g->shown.count && i)
		g->at = i - 1;
	else if (g->at >= g->found.count)
		g->at = g->found.count ? g->found.count - 1 : 0;
	clear_index(&g->shown);
	g->shown = g->found;
	memset(&g->found, 0, sizeof(g->found));
}

/* The file deleted leaves the album, which needs no scan for it unless another one moves up into
   the LIMIT. */
static void forget(void) {
	struct index *x = &g->shown;
	unsigned i = 0;
	if (!g->gone)
		return;
	while (i < x->count && strcmp(x->items[i].path, g->gone))
		i++;
	if (i < x->count) {
		if (x->partial)
			g->stale = true;
		else
			x->names -= hash(g->gone);
		free(x->items[i].path);
		x->count--;
		memmove(x->items + i, x->items + i + 1, (x->count - i) * sizeof(*x->items));
		if (g->at > i || (g->at && g->at == x->count))
			g->at--;
	}
	free(g->gone);
	g->gone = NULL;
}

static void poll_page(void *ctx) {
	(void)ctx;
	if (!g->busy || !atomic_load(&g->done))
		return;
	pthread_join(g->worker, NULL);
	g->busy = false;
	bool stopped = atomic_load(&g->cancel), redraw = true;
	forget();
	if (g->again) {
		g->again = false;
		scan_anew();
	} else if (stopped) { /* for another page */
		g->stale |= g->job != THUMBNAILS;
		load_page();
	} else if (g->job == CHECK) {
		redraw = false;
		if (g->found.names != g->shown.names)
			start(RESCAN);
	} else if (g->job != THUMBNAILS) {
		if (g->found.items) {
			take_found();
			load_page();
		} else {
			g->failed |= g->job == SCAN;
		}
	}
	if (!g->busy && g->stale) {
		g->stale = false;
		start(CHECK);
	}
	if (!g->busy) {
		fw89_timer_stop(g->timer);
		g->timer = 0;
	}
	if (redraw)
		fw89_screen_rebuild(g->screen);
}

static bool scanning(void) {
	return g->again || (g->busy && g->job == SCAN);
}

static void draw(unsigned i) {
	int column = i % 3, x = column * g->grid->width / 3, y = (int)(i / 3) * g->cell_h;
	/* A line between the tiles, none at the screen's edge. */
	int w = (column + 1) * g->grid->width / 3 - x - (column < 2), h = g->cell_h - 1;
	fw89_surface_fill_rectangle(g->grid, x, y, w, h,
	        fw89_theme_color(g->page + i == g->at ? FW89_COLOR_ACCENT : FW89_COLOR_DIVIDER));
	fw89_surface_fill_rectangle(g->grid, x + 2, y + 2, w - 4, h - 4, fw89_theme_color(FW89_COLOR_SURFACE));
	if (g->busy && g->job == THUMBNAILS)
		return;
	struct thumbnail *p = g->pics[i];
	if (!p) {
		fw89_surface_draw_line(g->grid, x + 7, y + 7, x + w - 7, y + h - 7, fw89_theme_color(FW89_COLOR_TEXT_SECONDARY));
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
			g->grid->pixels[(y + dy) * g->grid->stride + x + dx] = p->px[r * tw + c];
		}
}

static void build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr(g->album == ALL ? "gallery.name" : labels[g->album]));
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
	/* The name below the pictures takes a caption's line, and a gap where there is room. */
	bool square = fw89_display_is_square();
	int name = square ? 12 : 20;
	fw89_screen_set_layout(s, FW89_SCREEN_LAYOUT_NO_PADDING);
	if (!g->grid) {
		int w, h;
		fw89_panel_get_inner_size(s, &w, &h);
		g->cell_w = w / 3;
		g->cell_h = (h - name) / 3;
		if (g->cell_w > 8 && g->cell_h > 8)
			g->grid = fw89_surface_create(w, g->cell_h * 3);
	}
	if (!g->grid || g->failed) {
		fw89_screen_set_empty_message(s, FW89_ICON_WARNING, fw89_tr("gallery.error"), NULL);
		return;
	}
	if (scanning() || !g->shown.count) {
		fw89_screen_set_empty_message(s, FW89_ICON_FILE_IMAGE, fw89_tr(scanning() ? "gallery.scan" : "gallery.empty"),
		        scanning() || g->album == PHOTOS ? NULL : fw89_tr("shot.hint"));
		return;
	}
	char text[32];
	snprintf(text, sizeof(text), "%u/%u%s", g->at + 1, g->shown.count, g->shown.partial ? "+" : "");
	fw89_screen_set_title_badge(s, text);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
	fw89_surface_fill_rectangle(g->grid, 0, 0, g->grid->width, g->grid->height, fw89_theme_color(FW89_COLOR_BACKGROUND));
	for (unsigned i = 0; i < PAGE && g->page + i < g->shown.count; i++)
		draw(i);
	fw89_element root = fw89_screen_set_panel(s, square ? FW89_GAP_0 : FW89_GAP_XS);
	fw89_panel_add_image(s, root, 0, g->grid->pixels, g->grid->width, g->grid->height, g->grid->stride);
	fw89_panel_add_text(s, root, FW89_ELEMENT_FILL | FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CAPTION,
	        FW89_COLOR_TEXT, fw89_path_file_name(g->shown.items[g->at].path));
}

static void choose(fw89_screen *s, int choice) {
	if (choice < 0)
		return;
	if (choice != REFRESH)
		g->album = choice;
	struct fw89_status st;
	fw89_status_get(&st);
	g->mounted = st.card == FW89_CARD_MOUNTED;
	g->again = g->busy;
	if (g->busy)
		atomic_store(&g->cancel, true);
	else
		scan_anew();
	fw89_screen_rebuild(s);
}

static void delete_picture(fw89_screen *s, const char *path) {
	if (!file_delete(path))
		return;
	if (scanning()) {
		choose(s, REFRESH);
		return;
	}
	free(g->gone);
	g->gone = strdup(path);
	if (g->busy) {
		atomic_store(&g->cancel, true);
		return;
	}
	forget();
	load_page();
	fw89_screen_rebuild(s);
}

static bool on_picture(void) {
	return !scanning() && g->shown.count && !g->failed;
}

static void option_chosen(fw89_screen *s, int i) {
	int option = i < 0 ? i : g->offered[i];
	if (option <= REFRESH) {
		choose(s, option);
		return;
	}
	if (!on_picture())
		return;
	const char *path = g->shown.items[g->at].path;
	switch (option - REFRESH - 1) {
		case FILE_SEND:
			file_send(path);
			break;
		case FILE_SHOW:
			file_show(path);
			break;
		default:
			file_ask_delete(s, path, delete_picture);
			break;
	}
}

static void options(fw89_screen *s) {
	const char *items[OPTIONS];
	unsigned n = 0;
	for (; n <= REFRESH; n++) {
		items[n] = fw89_tr(labels[n]);
		g->offered[n] = (uint8_t)n;
	}
	for (unsigned a = 0; a < FILE_ACTIONS; a++) {
		if (!on_picture() || !file_action_offered(a))
			continue;
		items[n] = file_action_label(a);
		g->offered[n++] = (uint8_t)(REFRESH + 1 + a);
	}
	fw89_sheet(s, fw89_tr("ui.options"), items, n, g->album, option_chosen);
}

static void card_changed(const struct fw89_event *ev, void *ctx) {
	(void)ctx;
	if ((ev->data.card.state == FW89_CARD_MOUNTED) != g->mounted)
		choose(g->screen, REFRESH);
}

/* Pictures gets the album, so that it goes through it in the same order. */
static int show(void) {
	size_t len = 32, at;
	for (unsigned i = 0; i < g->shown.count; i++)
		len += strlen(g->shown.items[i].path) + 1;
	char *arg = malloc(len);
	if (!arg)
		return fw89_app_start("pictures", g->shown.items[g->at].path);
	at = (size_t)snprintf(arg, len, "list:%u", g->at);
	for (unsigned i = 0; i < g->shown.count; i++)
		at += (size_t)snprintf(arg + at, len - at, "\n%s", g->shown.items[i].path);
	int err = fw89_app_start("pictures", arg);
	free(arg);
	return err;
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		options(s);
		return true;
	}
	if (!on_picture())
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
	int next = (int)g->at + delta;
	g->at = next < 0 ? g->shown.count - 1 : (unsigned)next >= g->shown.count ? 0 : (unsigned)next;
	if (g->at / PAGE * PAGE != g->page) {
		if (g->busy)
			atomic_store(&g->cancel, true);
		else
			load_page();
	}
	fw89_screen_rebuild(s);
	return true;
}

static const struct fw89_screen_definition grid = {.id = "gallery", .build = build, .key = key};

static void destroy(fw89_app *app) {
	(void)app;
	if (!g)
		return;
	if (g->busy) {
		atomic_store(&g->cancel, true);
		pthread_detach(g->worker);
		fw89_timer_stop(g->timer);
		g->timer = 0;
	}
	if (g->grid)
		fw89_surface_destroy(g->grid);
	put(g);
	g = NULL;
}

static int create(fw89_app *app) {
	g = calloc(1, sizeof(*g));
	if (!g)
		return -ENOMEM;
	g->refs = 1;
	g->again = true;
	g->screen = fw89_screen_push(app, &grid, NULL);
	if (!g->screen || !g->grid)
		return -ENOMEM;
	fw89_event_subscribe(app, FW89_EVENT_CARD, card_changed, NULL);
	choose(g->screen, ALL);
	return 0;
}

/* The Camera, Files or a viewer may have been in front. */
static void resume(fw89_app *app) {
	(void)app;
	if (!g->busy)
		start(CHECK);
	else if (g->job != SCAN)
		g->stale = true;
}

/* fw89 gallery idle: 1 while it looks for pictures or reads them, else 0. */
static int command(fw89_app *app, int argc, char *argv[]) {
	(void)app;
	return argc == 1 && !strcmp(argv[0], "idle") ? g->busy : -1;
}

const struct fw89_app_definition fw89_app_gallery = {.id = "gallery",
        .name = "gallery.name",
        .icon = FW89_ICON_IMAGES,
        .create = create,
        .resume = resume,
        .destroy = destroy,
        .console_command = command};
