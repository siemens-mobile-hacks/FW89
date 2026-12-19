/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/system/camera.h>
#include "photo.h"
#include "prefs.h"

#define W 208
#define H 156

enum state {
	OPENING,
	READY,
	SAVING,
	SAVED,
	SAVE_FAILED,
	FAILED
};

static const char *const labels[] = {[OPENING] = "camera.opening",
        [READY] = "camera.ready",
        [SAVING] = "camera.saving",
        [SAVE_FAILED] = "camera.failed_save",
        [FAILED] = "camera.failed"};

static bool can_shoot(enum state state) {
	return state == READY || state == SAVED || state == SAVE_FAILED;
}

struct viewfinder {
	fw89_screen *screen;
	fw89_timer *timer;
	fw89_settings *settings;
	struct camera_prefs shot;
	fw89_el image;
	uint16_t display[W * H];
	pthread_mutex_t lock;
	pthread_t worker;
	bool started, stop, shutter, card, fresh;
	enum state state, shown;
	char path[PHOTO_PATH_SIZE], shown_path[PHOTO_PATH_SIZE];
	uint16_t preview[W * H];
};

static void preview(uint16_t *out, const uint8_t *pixels) {
	for (int y = 0; y < H; y++) {
		int row = FW89_CAMERA_HEIGHT - 1 - y * FW89_CAMERA_HEIGHT / H;
		for (int x = 0; x < W; x++) {
			const uint8_t *p = pixels + 3 * (row * FW89_CAMERA_WIDTH + x * FW89_CAMERA_WIDTH / W);
			*out++ = ((p[2] & 248) << 8) | ((p[1] & 252) << 3) | (p[0] >> 3);
		}
	}
}

static void *capture(void *arg) {
	struct viewfinder *v = arg;
	uint8_t *pixels = malloc(FW89_CAMERA_BYTES);
	int ret = pixels ? fw89_camera_open() : -ENOMEM;
	if (!ret) {
		for (;;) {
			pthread_mutex_lock(&v->lock);
			bool stop = v->stop, shoot = v->shutter, card = v->card;
			struct camera_prefs shot = v->shot;
			v->shutter = false;
			pthread_mutex_unlock(&v->lock);
			if (stop)
				break;
			char path[PHOTO_PATH_SIZE];
			int err = 0;
			if (shoot) {
				int fd = photo_create(card ? FW89_DIR_CARD "/Pictures" : FW89_DIR_DATA "/Pictures",
				        shot.format == FW89_CAMERA_BMP ? "bmp" : "jpg", path);
				err = fd < 0 ? fd
				             : photo_finish(fd, path,
				                       fw89_camera_still(shot.size,
				                               (enum fw89_camera_format)shot.format, shot.quality,
				                               fd));
				if (err)
					printf("camera: saving failed %d\n", err);
			}
			ret = fw89_camera_frame(pixels);
			if (ret)
				break;
			pthread_mutex_lock(&v->lock);
			preview(v->preview, pixels);
			v->fresh = true;
			if (shoot) {
				v->state = err ? SAVE_FAILED : SAVED;
				if (!err)
					strcpy(v->path, path);
			} else if (v->state == OPENING) {
				v->state = READY;
			}
			pthread_mutex_unlock(&v->lock);
		}
		/* The pause's abort ends the frame in progress. */
		if (ret == -ECANCELED)
			ret = 0;
		int close_result = fw89_camera_close();
		if (!ret)
			ret = close_result;
	}
	free(pixels);
	if (ret) {
		printf("camera: capture failed %d\n", ret);
		pthread_mutex_lock(&v->lock);
		v->state = FAILED;
		pthread_mutex_unlock(&v->lock);
	}
	return NULL;
}

static void update(void *ctx) {
	struct viewfinder *v = ctx;
	pthread_mutex_lock(&v->lock);
	bool fresh = v->fresh;
	if (fresh) {
		memcpy(v->display, v->preview, sizeof(v->display));
		v->fresh = false;
	}
	bool changed = v->shown != v->state || strcmp(v->path, v->shown_path);
	v->shown = v->state;
	strcpy(v->shown_path, v->path);
	pthread_mutex_unlock(&v->lock);
	if (changed) {
		fw89_app_keep_screen_on(fw89_screen_app(v->screen), v->shown != FAILED);
		fw89_screen_rebuild(v->screen);
	} else if (fresh)
		fw89_el_refresh(v->screen, v->image);
}

static void build(fw89_screen *s) {
	struct viewfinder *v = fw89_screen_ctx(s);
	fw89_title(s, fw89_tr("camera.name"));
	if (v->shown == OPENING || v->shown == FAILED) {
		fw89_empty(s, v->shown == OPENING ? FW89_ICON_FILE_IMAGE : FW89_ICON_WARNING,
		        fw89_tr(labels[v->shown]), "");
	} else {
		fw89_screen_style(s, FW89_SCREEN_NO_PAD);
		fw89_el root = fw89_panel(s, FW89_GAP_S);
		fw89_el box = fw89_el_box(s, root, FW89_EL_CENTER | FW89_EL_FILL, FW89_GAP_S);
		v->image = fw89_el_image(s, box, 0, v->display, W, H, W);
		if (v->shown != READY)
			fw89_el_text(s, box, FW89_EL_WRAP, FW89_TEXT_CAPTION, FW89_C_TEXT,
			        v->shown == SAVED ? v->shown_path : fw89_tr(labels[v->shown]));
	}
	bool ready = can_shoot(v->shown);
	fw89_softkeys(s, v->shown == SAVING ? NULL : fw89_tr("camera.settings"),
	        ready ? FW89_ICON_CIRCLE : FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct viewfinder *v = fw89_screen_ctx(s);
	if (k->role == FW89_ROLE_SOFT_LEFT) {
		if (k->type == FW89_KEY_PRESS && v->shown != SAVING)
			camera_prefs_push(fw89_screen_app(s), v->settings);
		return true;
	}
	if (k->role != FW89_ROLE_CAMERA && k->role != FW89_ROLE_CENTER)
		return false;
	if (k->type == FW89_KEY_PRESS) {
		struct fw89_status status;
		fw89_status_get(&status);
		pthread_mutex_lock(&v->lock);
		if (can_shoot(v->shown) && can_shoot(v->state)) {
			v->state = SAVING;
			v->shutter = true;
			camera_prefs_get(v->settings, &v->shot);
			v->card = status.card == FW89_CARD_MOUNTED;
		}
		pthread_mutex_unlock(&v->lock);
	}
	return true;
}

static void start(fw89_app *app) {
	struct viewfinder *v = fw89_app_data(app);
	if (v->started)
		return;
	v->shown = v->state = OPENING;
	v->stop = v->shutter = v->fresh = false;
	v->timer = fw89_timer_start(app, 80, true, update, v);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 16384);
	v->started = v->timer && !pthread_create(&v->worker, &attr, capture, v);
	pthread_attr_destroy(&attr);
	if (!v->started) {
		v->state = FAILED;
		update(v);
	}
}

static void pause_camera(fw89_app *app) {
	fw89_app_keep_screen_on(app, false);
	struct viewfinder *v = fw89_app_data(app);
	if (v->timer) {
		fw89_timer_stop(v->timer);
		v->timer = NULL;
	}
	if (v->started) {
		pthread_mutex_lock(&v->lock);
		v->stop = true;
		pthread_mutex_unlock(&v->lock);
		/* Without it the join waits for the frame in progress, long in the dark (245 ms). */
		fw89_camera_abort();
		pthread_join(v->worker, NULL);
		v->started = false;
	}
}

static int create(fw89_app *app) {
	static const struct fw89_screen_def screen = {.id = "viewfinder", .build = build, .key = key};
	struct viewfinder *v = calloc(1, sizeof(*v));
	if (!v)
		return -ENOMEM;
	pthread_mutex_init(&v->lock, NULL);
	v->settings = camera_prefs_open();
	fw89_app_set_data(app, v);
	v->screen = fw89_screen_push(app, &screen, v);
	if (!v->screen) {
		if (v->settings)
			fw89_settings_close(v->settings);
		pthread_mutex_destroy(&v->lock);
		free(v);
		fw89_app_set_data(app, NULL);
		return -ENOMEM;
	}
	start(app);
	return 0;
}

static void destroy(fw89_app *app) {
	struct viewfinder *v = fw89_app_data(app);
	if (v) {
		v->timer = NULL; /* ui_sdk_app_closed already removed it. */
		pause_camera(app);
		if (v->settings)
			fw89_settings_close(v->settings);
		pthread_mutex_destroy(&v->lock);
		free(v);
	}
}

const struct fw89_app_def fw89_app_camera = {
        .id = "camera",
        .name = "camera.name",
        .icon = FW89_ICON_FILE_IMAGE,
        .create = create,
        .pause = pause_camera,
        .resume = start,
        .destroy = destroy,
};
