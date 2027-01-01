/* SPDX-License-Identifier: MIT */
#include <fw89/system/ui.h>
#include <fw89/fw89.h>
#include <fw89/package.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "port.h"

extern const struct fw89_screen_definition nano_tools;
struct launcher {
	bool showing;
	char path[512], font[512];
	int device, heap, speed, fps, midlet, resolution;
	bool cheats, network, bluetooth;
	struct game *game;
	fw89_screen *screen;
	fw89_element image;
	uint16_t *front;
};
static const struct {
	const char *name;
	int w, h;
} sizes[] = {{"Native", 0, 0}, {"128x128", 128, 128}, {"128x160", 128, 160}, {"132x176", 132, 176},
        {"176x208", 176, 208}, {"176x220", 176, 220}, {"240x320", 240, 320}, {"320x240", 320, 240}};
static const int heaps[] = {512, 1024, 2048, 4096};
static const int speeds[] = {50, 100, 150, 200};
static const int rates[] = {0, 15, 25, 30, 60};

static void tick(void *arg) {
	struct launcher *l = arg;
	struct game *g = l->game;
	if (!g)
		return;
	if (fw89_uptime_ms() - g->last_update >= 500) {
		g->last_update = fw89_uptime_ms();
		nano_update(g);
	}
	pthread_mutex_lock(&g->mutex);

	if (g->tools && !g->done) {
		bool show = g->parked && !l->showing && !g->paused;
		pthread_mutex_unlock(&g->mutex);
		if (show) {
			l->showing = fw89_screen_push(fw89_screen_app(l->screen), &nano_tools, g) != NULL;
			if (!l->showing) {
				pthread_mutex_lock(&g->mutex);
				g->tools = false;
				g->parked = NULL;
				pthread_mutex_unlock(&g->mutex);
			}
		}
		return;
	}
	l->showing = false;
	bool dirty = g->dirty, done = g->done, failed = g->failed, paused = g->paused;
	if (dirty && !paused) {
		memcpy(l->front, g->frame, g->screen_w * g->screen_h * 2);
		g->dirty = false;
	}
	int ms = g->vibration;
	g->vibration = -1;
	char message[80];
	strcpy(message, done ? g->result : g->notice);
	g->notice[0] = 0;
	pthread_mutex_unlock(&g->mutex);
	if (paused)
		return;
	if (ms >= 0)
		fw89_app_vibrate(fw89_screen_app(l->screen), 100 | FW89_VIBRATE_JAVA, ms);
	if (dirty)
		fw89_element_redraw_image(l->screen, l->image);
	if (done)
		fw89_screen_pop(l->screen);
	if (failed)
		fw89_error_show(message);
	else if (*message)
		fw89_toast_show(message, FW89_ICON_GAME_CONTROLLER);
}
static void draw(fw89_screen *s) {
	struct launcher *l = fw89_screen_data(s);
	struct game *g = l->game;
	fw89_screen_set_layout(s, FW89_SCREEN_LAYOUT_FULL_SCREEN);
	l->showing = false;
	l->image =
	        fw89_panel_add_image(s, fw89_screen_set_panel(s, 0), 0, l->front, g->screen_w, g->screen_h, g->screen_w);
}
static bool input(fw89_screen *s, const struct fw89_key *k) {
	struct launcher *l = fw89_screen_data(s);
	struct game *g = l->game;
	if (k->role == FW89_KEY_ROLE_END)
		return false;
	if (k->type == FW89_KEY_LONG_PRESS)
		return true;
	static const unsigned char map[FW89_KEY_ROLE_COUNT] = {[FW89_KEY_ROLE_UP] = NJ_KEY_UP,
	        [FW89_KEY_ROLE_DOWN] = NJ_KEY_DOWN,
	        [FW89_KEY_ROLE_LEFT] = NJ_KEY_LEFT,
	        [FW89_KEY_ROLE_RIGHT] = NJ_KEY_RIGHT,
	        [FW89_KEY_ROLE_CENTER] = NJ_KEY_FIRE,
	        [FW89_KEY_ROLE_SOFT_LEFT] = NJ_KEY_SOFT_LEFT,
	        [FW89_KEY_ROLE_SOFT_RIGHT] = NJ_KEY_SOFT_RIGHT,
	        [FW89_KEY_ROLE_VOLUME_UP] = NJ_KEY_VOLUP,
	        [FW89_KEY_ROLE_VOLUME_DOWN] = NJ_KEY_VOLDOWN};
	int d = fw89_key_digit(k);
	int key = d >= 0                    ? NJ_KEY_0 + d
	          : k->code == FW89_KEY_CODE_STAR ? NJ_KEY_STAR
	          : k->code == FW89_KEY_CODE_HASH ? NJ_KEY_POUND
	                                    : map[k->role];
	pthread_mutex_lock(&g->mutex);
	if (k->type == FW89_KEY_PRESS && k->role == FW89_KEY_ROLE_SEND)
		g->tools = true;
	if (key && g->head - g->tail < 32) {
		g->keys[g->head++ % 32] =
		        (nj_event){.type = k->type == FW89_KEY_PRESS     ? NJ_EV_KEY_DOWN
		                           : k->type == FW89_KEY_RELEASE ? NJ_EV_KEY_UP
		                                                         : NJ_EV_KEY_REPEAT,
		                .key = key};
	}
	pthread_mutex_unlock(&g->mutex);
	return true;
}
static void close_game(fw89_screen *s) {
	struct launcher *l = fw89_screen_data(s);
	struct game *g = l->game;
	pthread_mutex_lock(&g->mutex);
	g->stop = true;
	bool done = g->done;
	pthread_mutex_unlock(&g->mutex);
	if (done)
		nano_release(g);
	free(l->front);
	l->front = NULL;
	l->game = NULL;
	fw89_app_set_keep_screen_on(fw89_screen_app(s), false);
	fw89_app_vibrate(fw89_screen_app(s), 0, 0);
}
static const struct fw89_screen_definition play = {
        .id = "game", .build = draw, .key = input, .destroy = close_game};
static void start(fw89_app *app, bool restore) {
	struct launcher *l = fw89_app_data(app);
	if (l->game || !*l->path)
		return;
	struct game *g = calloc(1, sizeof(*g));
	if (!g || pthread_mutex_init(&g->mutex, NULL)) {
		free(g);
		goto failed;
	}
	g->screen_w = fw89_theme_size(FW89_SIZE_SCREEN_W);
	g->screen_h = fw89_theme_size(FW89_SIZE_SCREEN_H);
	g->width = l->resolution ? sizes[l->resolution].w : g->screen_w;
	g->height = l->resolution ? sizes[l->resolution].h : g->screen_h;
	g->vibration = -1;
	g->device = l->device;
	g->heap = heaps[l->heap];
	g->fps = rates[l->fps];
	g->speed = speeds[l->speed];
	g->midlet = l->midlet;
	g->cheats = l->cheats;
	g->network = l->network;
	g->bluetooth = l->bluetooth;
	nano_update(g);
	g->restore = restore;
	strcpy(g->path, l->path);
	strcpy(g->font, l->font);
	size_t bytes = g->screen_w * g->screen_h * 2;
	g->pixels = calloc(g->width * g->height, 2);
	g->frame = calloc(1, bytes);
	l->front = calloc(1, bytes);
	l->game = g;
	if (!g->pixels || !g->frame || !l->front || !(l->screen = fw89_screen_push(app, &play, l))) {
		free(l->front);
		l->game = NULL;
		nano_release(g);
		goto failed;
	}
	pthread_attr_t attr;
	pthread_t thread;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	int rc = pthread_attr_setstacksize(&attr, 192 * 1024);
	if (!rc)
		rc = pthread_create(&thread, &attr, nano_worker, g);
	pthread_attr_destroy(&attr);
	if (rc) {
		g->done = true;
		fw89_screen_pop(l->screen);
		goto failed;
	}
	fw89_app_set_keep_screen_on(app, true);
	return;
failed:
	fw89_toast_show("Cannot start VM", FW89_ICON_GAME_CONTROLLER);
}
static bool choose(fw89_screen *s, const char *path, void *ctx) {
	struct launcher *l = fw89_app_data(fw89_screen_app(s));
	char *target = ctx;
	const char *ext = strrchr(path, '.');
	if (!ext || strcasecmp(ext, target == l->path ? ".jar" : ".ttf") ||
	        strlen(path) >= sizeof(l->path)) {
		fw89_toast_show(target == l->path ? "Choose a JAR" : "Choose a TTF", FW89_ICON_NONE);
		return false;
	}
	strcpy(target, path);
	return true;
}
static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct launcher *l = fw89_screen_data(s);
	static const char *const names[] = {"Start", "Choose JAR", "Device", "Heap", "Frame limit",
	        "Speed", "MIDlet", "Font", "Cheats", "Restore state", "Controls", "Mobile data",
	        "Bluetooth", "Screen"};
	static char value[32];
	r->label = names[i];
	r->second_line_scrolls = true;
	switch (i) {
		case 0:
			r->second_line = *l->path ? strrchr(l->path, '/') + 1 : "Select a JAR";
			break;
		case 1:
			r->second_line = "Phone or memory card";
			break;
		case 2:
			r->second_line = nj_device_at(l->device)->name;
			break;
		case 3:
			snprintf(value, sizeof(value), "%d KiB", heaps[l->heap]);
			r->second_line = value;
			break;
		case 4:
			snprintf(value, sizeof(value), "%d fps", rates[l->fps]);
			r->second_line = rates[l->fps] ? value : "Adaptive";
			break;
		case 5:
			snprintf(value, sizeof(value), "%d%%", speeds[l->speed]);
			r->second_line = value;
			break;
		case 6:
			snprintf(value, sizeof(value), "%d", l->midlet + 1);
			r->second_line = value;
			break;
		case 7:
			r->second_line = *l->font ? strrchr(l->font, '/') + 1 : "Built-in";
			break;
		case 8:
			r->second_line = l->cheats ? "Tools and cheats.txt" : "Off";
			break;
		case 9:
			r->second_line = "Last save for this JAR";
			break;
		case 11:
			r->second_line = l->network ? "TCP and HTTP(S)" : "Off";
			break;
		case 12:
			r->second_line = l->bluetooth ? "Discovery" : "Off";
			break;
		case 13:
			r->second_line = sizes[l->resolution].name;
			break;
		case 10:
			r->second_line = "Send for tools, hold End to exit";
			break;
	}
}
static void activate(fw89_screen *s, unsigned i) {
	struct launcher *l = fw89_screen_data(s);
	fw89_app *app = fw89_screen_app(s);
	if (i == 1 || ((i == 0 || i == 9) && !*l->path) || (i == 7 && !*l->font)) {
		static const struct fw89_file_picker picker = {.title = "Choose file", .chosen = choose};
		fw89_file_picker_push(app, &picker, i == 7 ? l->font : l->path);
		return;
	}
	switch (i) {
		case 0:
		case 9:
			start(app, i == 9);
			return;
		case 2:
			l->device = (l->device + 1) % nj_device_count();
			break;
		case 3:
			l->heap = (l->heap + 1) % 4;
			break;
		case 4:
			l->fps = (l->fps + 1) % (sizeof(rates) / sizeof(*rates));
			break;
		case 5:
			l->speed = (l->speed + 1) % 4;
			break;
		case 6:
			l->midlet = (l->midlet + 1) % 5;
			break;
		case 7:
			*l->font = 0;
			break;
		case 8:
			l->cheats = !l->cheats;
			break;
		case 11:
			l->network = !l->network;
			break;
		case 12:
			l->bluetooth = !l->bluetooth;
			break;
		case 13:
			l->resolution = (l->resolution + 1) % (sizeof(sizes) / sizeof(sizes[0]));
			break;
	}
	fw89_list_refresh_visible_rows(s);
}
static void build(fw89_screen *s) {
	fw89_screen_set_title(s, "Nano J2ME");
	fw89_screen_set_list(s, 14, FW89_ROW_DOUBLE, row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_PLAY, fw89_app_translate(fw89_screen_app(s), "ui.back"));
}
static const struct fw89_screen_definition menu = {.id = "main", .build = build, .row_chosen = activate};
static int create(fw89_app *app) {
	struct launcher *l = calloc(1, sizeof(*l));
	if (!l)
		return -1;
	fw89_app_set_data(app, l);
	l->heap = 1;
	l->speed = 1;
	return fw89_screen_push(app, &menu, l) && fw89_timer_start_repeating(app, 33, tick, l) > 0 ? 0 : -1;
}
static void pause_game(fw89_app *app, bool paused) {
	struct launcher *l = fw89_app_data(app);
	if (!l->game)
		return;
	pthread_mutex_lock(&l->game->mutex);
	l->game->paused = paused;
	pthread_mutex_unlock(&l->game->mutex);
}
static void suspend(fw89_app *app) {
	pause_game(app, true);
}
static void resume(fw89_app *app) {
	pause_game(app, false);
}
static void destroy(fw89_app *app) {
	free(fw89_app_data(app));
}
static void launch(fw89_app *app, const char *arg) {
	struct launcher *l = fw89_app_data(app);
	const char *ext = strrchr(arg, '.');
	if (*arg == '/' && ext && !strcasecmp(ext, ".jar") && strlen(arg) < sizeof(l->path) &&
	        !l->game) {
		strcpy(l->path, arg);
		start(app, false);
	}
}
const struct fw89_app_definition nano_app = {.id = "nano",
        .name = "Nano J2ME",
        .icon = FW89_ICON_GAME_CONTROLLER,
        .create = create,
        .open = launch,
        .pause = suspend,
        .resume = resume,
        .destroy = destroy};
FW89_REQUIRES("core", "1.2");
FW89_APP("nano", FW89_APP_VERSION, nano_app);
FW89_TITLE("Nano J2ME");
