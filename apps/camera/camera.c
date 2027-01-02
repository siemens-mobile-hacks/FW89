/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <fw89/fw89.h>
#include <fw89/system/camera.h>
#include "photo.h"
#include "prefs.h"
#include "view.h"

/* A recording stops, complete, below this much free space (D140). */
#define MIN_FREE (1024u * 1024u)
/* The viewfinder's frames at least this far apart: less than the sensors' 66 ms, so every one is
   shown while the phone keeps up. */
#define VIEWFINDER_US 60000
/* Within a picture's time at the sensor's 15 a second: a recording may show every one. */
#define UPDATE_MS 30
/* An open camera nobody uses drains the battery: it closes this long after the last key. */
#define UNUSED_MS (5 * 60 * 1000)
/* Below the UI's 100 (SCHED_FIFO without time slices, D127): a worker that never waits for a
   frame would otherwise hold off keys and drawing. */
#define WORKER_PRIORITY 90
/* A call rings after this even if the card is still busy with the recording. */
#define CALL_WAIT_S 5
/* powerd's "Battery low" (POWERD_ALERT_LOW); the flashlight doesn't come on below it either. */
#define LOW_BATTERY 10

enum state {
	OPENING,
	READY,
	SAVING,
	SAVED,
	SAVE_FAILED,
	RECORDING,
	FAILED
};

/* Why a recording ended other than by its stop key, or a photo failed: shown until the next key. */
enum notice {
	NOTICE_NONE,
	NOTICE_FULL,
	NOTICE_PHOTO_FULL,
	NOTICE_BATTERY,
	NOTICE_CARD_REMOVED,
	NOTICE_CARD_NONE, /* the same, before anything was safe */
	NOTICE_CALL,
	NOTICE_FAILED,
	NOTICE_DEFAULT, /* the save location is missing: saved to the default */
};

static const char *const notices[] = {[NOTICE_FULL] = "camera.stop_full",
        [NOTICE_PHOTO_FULL] = "camera.photo_full",
        [NOTICE_BATTERY] = "camera.stop_battery",
        [NOTICE_CARD_REMOVED] = "camera.stop_card",
        [NOTICE_CARD_NONE] = "camera.card_none",
        [NOTICE_CALL] = "camera.stop_call",
        [NOTICE_FAILED] = "camera.failed_record",
        [NOTICE_DEFAULT] = "camera.location_missing"};

static bool idle(enum state state) {
	return state == READY || state == SAVED || state == SAVE_FAILED;
}

struct viewfinder {
	fw89_screen *screen;
	int timer;
	uint64_t used; /* camera_ms() of the last key or recording */
	fw89_settings *settings;
	struct camera_prefs shot; /* the settings, read again when they may have changed */
	unsigned zoom;            /* step */
	bool flash;               /* the phone has one */
	struct camera_layout layout;
	struct camera_view view;
	pthread_mutex_t lock;
	pthread_cond_t wake;  /* a key, a stop or Settings closing, for the waiting worker */
	pthread_cond_t ended; /* a recording, for a call that waits to ring */
	pthread_t worker;
	bool started, stop, shutter, card, record, finish, mute;
	bool hurry;    /* the next viewfinder frame now: it shows something else */
	bool parked;   /* Settings is open: no viewfinder frames */
	bool rec_card; /* the recording in progress is on the card */
	enum notice halt, notice, shown_notice;
	bool shown_mute, low, shown_low;
	enum state state, shown;
	uint32_t rec_s, shown_s;
	char path[PHOTO_PATH_SIZE];
	char leftover[PHOTO_PATH_SIZE]; /* empty, on a card that is out: deleted once it is back */
	bool card_in;
	/* The worker writes preview while it isn't fresh, the UI copies it while it is. A frame of
	   another shape than the layout's by then is dropped. */
	bool fresh;
	unsigned shape; /* counts the layouts */
	size_t pixels;
	uint16_t *display;
	uint16_t preview[];
};

/* What a viewfinder frame shows, taken under the lock. */
struct aim {
	bool video;
	unsigned size, zoom, shape;
	int exposure;
	unsigned w, h;
};

static struct aim aim_of(const struct viewfinder *v) {
	return (struct aim){v->shot.video, v->shot.video ? v->shot.video_size : v->shot.size, v->zoom,
	        v->shape, v->shot.exposure, (unsigned)v->layout.w, (unsigned)v->layout.h};
}

/* The sensor's setting at a, if it isn't already. */
static int point(const struct aim *a, int *exposure) {
	if (a->exposure != *exposure) {
		*exposure = a->exposure;
		int ret = fw89_camera_exposure(a->exposure);
		if (ret)
			printf("camera: exposure %d failed %d\n", a->exposure, ret);
	}
	return fw89_camera_aim(a->video, a->size, a->zoom);
}

/* Under the lock: a frame of a is in preview. */
static void shown_by(struct viewfinder *v, const struct aim *a) {
	v->fresh = a->shape == v->shape;
}

static const char *folder(const struct camera_prefs *p, bool card, const char *name, char *buf,
        size_t len, bool *fallback) {
	*fallback = photo_folder(p->location, card, name, buf, len) < 0;
	return buf;
}

static bool space_low(const char *dir) {
	struct statvfs st;
	return !statvfs(dir, &st) && (uint64_t)st.f_bavail * st.f_frsize < MIN_FREE;
}

static bool card_lost(const char *dir, int err) {
	return photo_on_card(dir) && (err == -EIO || err == -ENODEV || err == -ENOENT);
}

static void leave(struct viewfinder *v, const char *path) {
	pthread_mutex_lock(&v->lock);
	strcpy(v->leftover, path);
	pthread_mutex_unlock(&v->lock);
}

/* A recording from start to stop: the worker's loop while it runs, at first at zoom. Returns the
   notice. */
static enum notice record(
        struct viewfinder *v, bool card, const struct camera_prefs *shot, unsigned zoom) {
	char dir[CAMERA_LOCATION_SIZE], path[PHOTO_PATH_SIZE];
	bool fallback, avi = shot->video_format == 1;
	folder(shot, card, "Videos", dir, sizeof(dir), &fallback);
	/* What the battery and card checks watch: the card while the recording is on it. */
	card = photo_on_card(dir);
	pthread_mutex_lock(&v->lock);
	v->rec_card = card;
	pthread_mutex_unlock(&v->lock);
	int fd = photo_create(dir, "VID", avi ? "avi" : "mp4", path);
	int err =
	        fd < 0 ? fd : fw89_camera_record_start(shot->video_size, fd, avi ? FW89_RECORD_AVI : 0);
	if (err) {
		printf("camera: recording failed to start %d\n", err);
		bool lost = card_lost(dir, err);
		if (fd >= 0) {
			photo_finish(fd, path, err);
			if (lost)
				leave(v, path);
		}
		return err == -ENOSPC ? NOTICE_FULL : lost ? NOTICE_CARD_NONE : NOTICE_FAILED;
	}
	pthread_mutex_lock(&v->lock);
	v->state = RECORDING;
	v->rec_s = 0;
	v->mute = fw89_camera_record_sound() != 0;
	struct aim a = aim_of(v);
	pthread_mutex_unlock(&v->lock);
	enum notice notice = NOTICE_NONE;
	uint32_t checked = 0;
	for (unsigned frame = 0;; frame++) {
		pthread_mutex_lock(&v->lock);
		bool end = v->stop || v->finish;
		if (!notice)
			notice = v->halt;
		bool show = !v->fresh && frame % shot->video_preview == 0;
		a.zoom = v->zoom;
		pthread_mutex_unlock(&v->lock);
		if (end || notice)
			break;
		err = a.zoom == zoom ? 0 : fw89_camera_aim(a.video, a.size, a.zoom);
		zoom = a.zoom;
		if (!err)
			err = fw89_camera_record_view(show ? v->preview : NULL, a.w, a.h);
		if (err) {
			notice = err == -ECANCELED     ? NOTICE_NONE
			         : err == -ENOSPC      ? NOTICE_FULL
			         : card_lost(dir, err) ? NOTICE_CARD_REMOVED
			                               : NOTICE_FAILED;
			break;
		}
		int sound = fw89_camera_record_sound();
		if (sound == -EINTR || sound == -ESHUTDOWN) {
			/* At a switch-off the screen says so. */
			notice = sound == -EINTR ? NOTICE_CALL : NOTICE_NONE;
			break;
		}
		uint32_t ms;
		fw89_camera_record_progress(&ms, NULL, NULL);
		if (ms / 1000 != checked) {
			checked = ms / 1000;
			if (space_low(dir)) {
				notice = NOTICE_FULL;
				break;
			}
		}
		pthread_mutex_lock(&v->lock);
		if (show)
			shown_by(v, &a);
		v->rec_s = ms / 1000;
		v->mute = sound != 0;
		pthread_mutex_unlock(&v->lock);
	}
	/* A recording cut short keeps what it has: every complete fragment plays. One without a
	   picture is an empty video: not kept. */
	uint32_t pictures;
	fw89_camera_record_progress(NULL, NULL, &pictures);
	int stop = fw89_camera_record_stop();
	if (stop == -ENODATA) {
		pictures = 0;
		if (card && notice == NOTICE_CARD_REMOVED) {
			notice = NOTICE_CARD_NONE;
			leave(v, path);
		}
	}
	err = photo_finish(fd, path, pictures ? 0 : -ENODATA);
	if (!pictures)
		err = 0;
	if (!err)
		err = stop;
	if (err && !notice)
		notice = NOTICE_FAILED;
	if (!notice && fallback && pictures)
		notice = NOTICE_DEFAULT;
	printf("camera: recording %s ended (%d, notice %d)%s\n", path, err, notice,
	        pictures ? "" : ", no pictures, deleted");
	pthread_mutex_lock(&v->lock);
	strcpy(v->path, pictures ? path : "");
	v->halt = NOTICE_NONE;
	v->finish = false;
	pthread_mutex_unlock(&v->lock);
	return notice;
}

static uint64_t now_us(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* Under the lock: waits while Settings is open or until the viewfinder's next frame is due,
   unless a key or a stop wants the worker sooner. */
static void pace(struct viewfinder *v, uint64_t due_us) {
	while (!v->stop && !v->shutter && !v->record) {
		uint64_t now = now_us(), wait_us = 1000000;
		if (!v->parked && !v->fresh) {
			if (v->hurry || now >= due_us)
				return;
			wait_us = due_us - now;
		}
		/* Otherwise the UI signals wake: it took the last frame, or Settings closed. */
		struct timespec until;
		clock_gettime(CLOCK_REALTIME, &until);
		uint64_t ns = (uint64_t)until.tv_nsec + wait_us * 1000u;
		until.tv_sec += (time_t)(ns / 1000000000u);
		until.tv_nsec = (long)(ns % 1000000000u);
		pthread_cond_timedwait(&v->wake, &v->lock, &until);
	}
}

/* A photo into its file. Returns the notice, and *path empty when nothing was saved. */
static enum notice shoot(struct viewfinder *v, bool card, const struct camera_prefs *shot,
        unsigned zoom, bool low, char path[PHOTO_PATH_SIZE], int *err) {
	char dir[CAMERA_LOCATION_SIZE];
	bool fallback = false;
	int fd = photo_create(folder(shot, card, "Pictures", dir, sizeof(dir), &fallback), "IMG",
	        shot->format == FW89_CAMERA_BMP ? "bmp" : "jpg", path);
	*err = fd < 0 ? fd
	              : photo_finish(fd, path,
	                        fw89_camera_shoot(shot->size, zoom,
	                                low ? FW89_CAMERA_FLASH_OFF : shot->flash,
	                                (enum fw89_camera_format)shot->format, shot->quality, fd));
	if (*err)
		printf("camera: saving failed %d\n", *err);
	bool lost = card_lost(dir, *err);
	if (fd >= 0 && lost)
		leave(v, path);
	return *err == -ENOSPC     ? NOTICE_PHOTO_FULL
	       : lost              ? NOTICE_CARD_NONE
	       : !*err && fallback ? NOTICE_DEFAULT
	                           : NOTICE_NONE;
}

static void *capture(void *arg) {
	struct viewfinder *v = arg;
	int ret = fw89_camera_open(), exposure = 0;
	if (!ret) {
		uint64_t due = 0, last = 0, span = 0;
		unsigned long frames = 0;
		for (;;) {
			pthread_mutex_lock(&v->lock);
			pace(v, due);
			bool stop = v->stop, shutter = v->shutter, card = v->card, rec = v->record;
			bool low = v->low;
			struct camera_prefs shot = v->shot;
			struct aim a = aim_of(v);
			v->shutter = v->record = v->hurry = false;
			pthread_mutex_unlock(&v->lock);
			if (stop && !shutter)
				break;
			ret = point(&a, &exposure);
			if (ret)
				break;
			if (rec) {
				enum notice n = record(v, card, &shot, a.zoom);
				pthread_mutex_lock(&v->lock);
				v->notice = n;
				v->state = n == NOTICE_FAILED ? SAVE_FAILED
				           : v->path[0]       ? SAVED
				           : n                ? SAVE_FAILED
				                              : READY; /* stopped before a picture */
				pthread_cond_signal(&v->ended);
				pthread_mutex_unlock(&v->lock);
				due = 0;
				continue;
			}
			if (shutter) {
				char path[PHOTO_PATH_SIZE];
				int err;
				enum notice n = shoot(v, card, &shot, a.zoom, low, path, &err);
				pthread_mutex_lock(&v->lock);
				v->state = err ? SAVE_FAILED : SAVED;
				v->notice = n;
				if (!err)
					strcpy(v->path, path);
				pthread_mutex_unlock(&v->lock);
				due = 0;
				continue;
			}
			due = now_us() + VIEWFINDER_US;
			ret = fw89_camera_view(v->preview, a.w, a.h);
			if (ret)
				break;
			uint64_t now = now_us();
			if (now - last < 1000000) { /* not after Settings, a photo or a recording */
				frames++;
				span += now - last;
			}
			last = now;
			pthread_mutex_lock(&v->lock);
			shown_by(v, &a);
			if (v->state == OPENING)
				v->state = READY;
			pthread_mutex_unlock(&v->lock);
		}
		if (frames)
			printf("camera: viewfinder %lu.%lu pictures/s over %lu ms\n",
			        (unsigned long)(frames * 1000000u / span),
			        (unsigned long)(frames * 10000000u / span % 10), (unsigned long)(span / 1000));
		/* The pause's abort ends the frame in progress. */
		if (ret == -ECANCELED)
			ret = 0;
		int close_result = fw89_camera_close();
		if (!ret)
			ret = close_result;
	}
	if (ret) {
		printf("camera: capture failed %d\n", ret);
		pthread_mutex_lock(&v->lock);
		v->state = FAILED;
		pthread_mutex_unlock(&v->lock);
	}
	return NULL;
}

/* The UI thread's checks while recording: the battery and the card (D140). */
static void watch(struct viewfinder *v, const struct fw89_status *status) {
	enum notice n = NOTICE_NONE;
	if (v->low)
		n = NOTICE_BATTERY;
	else if (v->rec_card && status->card != FW89_CARD_MOUNTED)
		n = NOTICE_CARD_REMOVED;
	if (n && !v->halt)
		v->halt = n;
}

/* Under the lock. */
static void clean_card(struct viewfinder *v, const struct fw89_status *status) {
	struct stat st;
	bool in = status->card == FW89_CARD_MOUNTED;
	if (in && !v->card_in && v->leftover[0]) {
		if (stat(v->leftover, &st) == 0 && st.st_size == 0)
			unlink(v->leftover);
		v->leftover[0] = '\0';
	}
	v->card_in = in;
}

static void update(void *ctx) {
	struct viewfinder *v = ctx;
	char saved[PHOTO_PATH_SIZE] = "";
	struct fw89_status status;
	fw89_status_get(&status);
	pthread_mutex_lock(&v->lock);
	bool busy = v->state == RECORDING || v->state == SAVING;
	if (busy)
		v->used = camera_ms();
	if (!busy && camera_ms() - v->used >= UNUSED_MS) {
		pthread_mutex_unlock(&v->lock);
		printf("camera: closed, no key for %d s\n", UNUSED_MS / 1000);
		fw89_app_close(fw89_screen_app(v->screen));
		return;
	}
	bool fresh = v->fresh;
	if (fresh) {
		memcpy(v->display, v->preview, (size_t)(v->layout.w * v->layout.h) * sizeof(*v->display));
		v->fresh = false;
		pthread_cond_signal(&v->wake);
	}
	v->low = status.battery_mv && !status.charging && status.battery <= LOW_BATTERY;
	if (v->state == RECORDING)
		watch(v, &status);
	clean_card(v, &status);
	bool changed = v->shown != v->state || v->shown_notice != v->notice ||
	               v->shown_mute != v->mute || v->shown_low != v->low;
	bool tick = v->shown_s != v->rec_s;
	/* What the screen shows from now on, for tests: the keys act on it. */
	if (v->shown == OPENING && v->state == READY)
		printf("camera: viewfinder ready\n");
	if (v->shown != SAVED && v->state == SAVED && v->path[0]) {
		if (!v->shot.video)
			printf("camera: saved %s\n", v->path);
		if (!v->notice)
			strcpy(saved, v->path);
	}
	v->shown = v->state;
	v->shown_s = v->rec_s;
	v->shown_notice = v->notice;
	v->shown_mute = v->mute;
	v->shown_low = v->low;
	pthread_mutex_unlock(&v->lock);
	if (changed) {
		fw89_app_set_keep_screen_on(fw89_screen_app(v->screen), v->shown != FAILED);
		fw89_screen_rebuild(v->screen);
	} else {
		if (tick && v->shown == RECORDING)
			camera_view_time(v->screen, &v->view, v->shown_s);
		if (fresh)
			fw89_element_redraw_image(v->screen, v->view.image);
	}
	if (saved[0]) {
		char path[PHOTO_PATH_SIZE + 32];
		fw89_folder_display(path, sizeof(path), saved);
		fw89_toast_show(path, FW89_ICON_CHECK);
	}
}

/* The line over the picture: what is going on, or what went wrong until the next key. */
static const char *message(const struct viewfinder *v, char *buf, size_t len) {
	if (v->shown == OPENING || v->shown == SAVING)
		return fw89_tr(v->shown == OPENING ? "camera.opening" : "camera.saving");
	if (v->shown == SAVE_FAILED && !v->shown_notice)
		return fw89_tr("camera.failed_save");
	if ((v->shown != SAVED && v->shown != SAVE_FAILED) || !v->shown_notice)
		return NULL;
	if (v->shown == SAVE_FAILED || !v->path[0])
		return fw89_tr(notices[v->shown_notice]);
	char path[PHOTO_PATH_SIZE + 32];
	fw89_folder_display(path, sizeof(path), v->path);
	snprintf(buf, len, "%s: %s", fw89_tr(notices[v->shown_notice]), path);
	return buf;
}

static void build(fw89_screen *s) {
	struct viewfinder *v = fw89_screen_data(s);
	bool recording = v->shown == RECORDING;
	if (v->shown == FAILED) {
		fw89_screen_set_title(s, fw89_tr("camera.name"));
		fw89_screen_set_empty_message(s, FW89_ICON_WARNING, fw89_tr("camera.failed"), "");
		fw89_screen_set_softkeys(s, fw89_tr("camera.settings"), FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	unsigned w = 0, h = 0;
	fw89_camera_video_size(v->shot.video_size, &w, &h);
	char text[PHOTO_PATH_SIZE + 96], format[32];
	snprintf(format, sizeof(format), "%u×%u · %s", w, h,
	        fw89_tr(v->shot.video_format ? "camera.avi_short" : "camera.mp4_short"));
	int zoom = fw89_camera_zoom(v->zoom);
	struct camera_look look = {.video = v->shot.video,
	        .recording = recording,
	        .muted = v->shown_mute,
	        .flash = v->flash,
	        .flash_mode = v->shown_low ? FW89_CAMERA_FLASH_OFF : v->shot.flash,
	        .zoom = zoom > 0 ? (unsigned)zoom : 10,
	        .exposure = v->shot.exposure,
	        .seconds = v->shown_s,
	        .format = format,
	        .message = message(v, text, sizeof(text)),
	        .pixels = v->display};
	camera_view_build(s, &v->layout, &look, &v->view);
	fw89_screen_set_softkeys(s, v->shown == SAVING || recording ? NULL : fw89_tr("camera.settings"),
	        recording        ? FW89_ICON_CHECK_CIRCLE
	        : idle(v->shown) ? FW89_ICON_CIRCLE
	                         : FW89_ICON_NONE,
	        fw89_tr(recording ? "camera.stop" : "ui.back"));
}

static void layout_for(struct camera_layout *l, bool video, unsigned size) {
	unsigned w, h;
	if (video ? fw89_camera_video_size(size, &w, &h) : fw89_camera_size(size, &w, &h)) {
		w = 4;
		h = 3;
	}
	camera_layout(l, w, h);
}

/* Under the lock: the picture's shape for the mode and size now set, black until its first
   frame. */
static void reshape(struct viewfinder *v) {
	struct camera_layout l;
	layout_for(&l, v->shot.video, v->shot.video ? v->shot.video_size : v->shot.size);
	if (l.w != v->layout.w || l.h != v->layout.h) {
		v->shape++;
		v->fresh = false;
		memset(v->display, 0, v->pixels * sizeof(*v->display));
	}
	v->layout = l;
	v->hurry = true;
	pthread_cond_signal(&v->wake);
}

static void used(void *ctx) {
	((struct viewfinder *)ctx)->used = camera_ms();
}

static void settings_closed(void *ctx) {
	struct viewfinder *v = ctx;
	pthread_mutex_lock(&v->lock);
	v->parked = false;
	camera_prefs_get(v->settings, &v->shot);
	reshape(v);
	pthread_mutex_unlock(&v->lock);
}

/* A picture mode's values: Up and Down, during a recording too, 2 and 8, star. Under the lock;
   whether k is one of their keys, and *rebuild if it changed something. */
static bool value_key(struct viewfinder *v, const struct fw89_key *k, bool can, bool *rebuild) {
	int digit = fw89_key_digit(k), step = 0;
	bool zoom = k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN;
	if (!zoom && digit != 2 && digit != 8 && k->code != FW89_KEY_CODE_STAR)
		return false;
	if (!can && !(zoom && v->shown == RECORDING && v->state == RECORDING))
		return true;
	if (zoom) {
		if (k->role == FW89_KEY_ROLE_UP)
			step = fw89_camera_zoom(v->zoom + 1) > 0;
		else
			step = v->zoom ? -1 : 0;
		v->zoom = (unsigned)((int)v->zoom + step);
	} else if (digit >= 0) {
		int level = v->shot.exposure + (digit == 2 ? 1 : -1);
		if (level >= -FW89_CAMERA_EXPOSURE_MAX && level <= FW89_CAMERA_EXPOSURE_MAX) {
			step = 1;
			v->shot.exposure = level;
			camera_prefs_set_exposure(v->settings, level);
		}
	} else if (v->flash && !v->shot.video && !v->low) {
		static const enum fw89_camera_flash next[] = {
		        [FW89_CAMERA_FLASH_AUTO] = FW89_CAMERA_FLASH_ON,
		        [FW89_CAMERA_FLASH_ON] = FW89_CAMERA_FLASH_OFF,
		        [FW89_CAMERA_FLASH_OFF] = FW89_CAMERA_FLASH_AUTO};
		step = 1;
		v->shot.flash = next[v->shot.flash];
		camera_prefs_set_flash(v->settings, v->shot.flash);
	}
	if (step) {
		v->hurry = *rebuild = true;
		pthread_cond_signal(&v->wake);
	}
	return true;
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct viewfinder *v = fw89_screen_data(s);
	bool again =
	        k->type == FW89_KEY_REPEAT && (k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN);
	used(v);
	if (k->type != FW89_KEY_PRESS && !again)
		return k->role == FW89_KEY_ROLE_SOFT_LEFT || k->role == FW89_KEY_ROLE_CAMERA ||
		       k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_LEFT ||
		       k->role == FW89_KEY_ROLE_RIGHT || k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN ||
		       k->code == FW89_KEY_CODE_2 || k->code == FW89_KEY_CODE_8 || k->code == FW89_KEY_CODE_STAR ||
		       (v->shown == RECORDING && k->role == FW89_KEY_ROLE_SOFT_RIGHT);
	pthread_mutex_lock(&v->lock);
	bool handled = true, rebuild = false;
	bool can = idle(v->shown) && idle(v->state);
	bool dark = k->code == FW89_KEY_CODE_STAR && can && v->flash && !v->shot.video && v->low;
	if (can && (v->state != READY || v->notice)) {
		/* Any key puts away what the last picture had to say. */
		v->state = READY;
		v->notice = NOTICE_NONE;
		v->path[0] = '\0';
		rebuild = true;
	}
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_LEFT:
			if (v->shown != SAVING && v->shown != RECORDING && v->state != RECORDING &&
			        !v->record) {
				v->parked = true;
				pthread_mutex_unlock(&v->lock);
				camera_prefs_push(fw89_screen_app(s), v->settings, v->shot.video, v->flash,
				        used, settings_closed, v);
				return true;
			}
			break;
		case FW89_KEY_ROLE_LEFT:
		case FW89_KEY_ROLE_RIGHT:
			/* Photo and video: the joystick switches, kept for the next start. */
			if (can || v->state == FAILED) {
				v->shot.video = !v->shot.video;
				camera_prefs_set_video(v->settings, v->shot.video);
				reshape(v);
				rebuild = true;
			}
			break;
		case FW89_KEY_ROLE_SOFT_RIGHT:
			if (v->state == RECORDING)
				v->finish = true;
			else
				handled = false;
			break;
		case FW89_KEY_ROLE_CAMERA:
		case FW89_KEY_ROLE_CENTER:
			if (v->state == RECORDING && v->record) {
				/* Stopped before the worker began it. */
				v->record = false;
				v->state = READY;
				rebuild = true;
			} else if (v->state == RECORDING) {
				v->finish = true;
			} else if (can) {
				struct fw89_status status;
				fw89_status_get(&status);
				v->card = status.card == FW89_CARD_MOUNTED;
				/* Shown at once: the worker opens the file and starts meanwhile. */
				if (v->shot.video) {
					v->record = true;
					/* Left by the last recording, or by a stop while one failed to start. */
					v->finish = v->rec_card = false;
					v->halt = NOTICE_NONE;
					v->rec_s = 0;
					v->mute = false;
					v->state = RECORDING;
				} else {
					v->state = SAVING;
					v->shutter = true;
				}
				pthread_cond_signal(&v->wake);
				rebuild = true;
			}
			break;
		default:
			handled = value_key(v, k, can, &rebuild);
	}
	if (rebuild)
		v->shown = v->state; /* the screen is built below */
	pthread_mutex_unlock(&v->lock);
	if (rebuild) {
		v->shown_notice = NOTICE_NONE;
		fw89_screen_rebuild(s);
	}
	if (dark)
		fw89_toast_show(fw89_tr("camera.flash_low"), FW89_ICON_WARNING);
	return handled;
}

/* A call ends the recording before it rings: the ring needs the microphone's audio path. */
static void on_event(const struct fw89_event *ev, void *ctx) {
	struct viewfinder *v = ctx;
	if (ev->data.call.state == FW89_CALL_NONE || ev->data.call.state == FW89_CALL_ENDED)
		return;
	pthread_mutex_lock(&v->lock);
	if (v->state == RECORDING && v->record) {
		/* The worker hasn't begun it. */
		v->record = false;
		v->state = READY;
	} else if (v->state == RECORDING) {
		if (!v->halt)
			v->halt = NOTICE_CALL;
		struct timespec until;
		clock_gettime(CLOCK_MONOTONIC, &until);
		until.tv_sec += CALL_WAIT_S;
		while (v->state == RECORDING && !pthread_cond_timedwait(&v->ended, &v->lock, &until))
			;
	}
	pthread_mutex_unlock(&v->lock);
}

static void start(fw89_app *app) {
	struct viewfinder *v = fw89_app_data(app);
	if (v->started)
		return;
	v->shown = v->state = OPENING;
	v->stop = v->shutter = v->fresh = v->record = v->finish = v->parked = v->hurry = false;
	v->notice = v->shown_notice = NOTICE_NONE;
	v->halt = NOTICE_NONE;
	used(v);
	v->timer = fw89_timer_start_repeating(app, UPDATE_MS, update, v);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 16384);
	struct sched_param sp = {.sched_priority = WORKER_PRIORITY};
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	v->started = v->timer && !pthread_create(&v->worker, &attr, capture, v);
	pthread_attr_destroy(&attr);
	if (!v->started) {
		v->state = FAILED;
		update(v);
	}
}

static void pause_camera(fw89_app *app) {
	fw89_app_set_keep_screen_on(app, false);
	struct viewfinder *v = fw89_app_data(app);
	if (v->timer > 0) {
		fw89_timer_stop(v->timer);
		v->timer = 0;
	}
	if (v->started) {
		pthread_mutex_lock(&v->lock);
		bool saving = v->state == SAVING;
		v->stop = true;
		pthread_cond_signal(&v->wake);
		pthread_mutex_unlock(&v->lock);
		/* Without it the join waits for the frame in progress, long in the dark (245 ms). A
		   recording ends with the pictures it has, complete. */
		if (!saving)
			fw89_camera_abort();
		pthread_join(v->worker, NULL);
		v->started = false;
	}
}

/* The largest picture any size makes. */
static size_t most_pixels(void) {
	size_t most = 0;
	unsigned w, h;
	for (int video = 0; video < 2; video++)
		for (unsigned i = 0; i == 0 || !(video ? fw89_camera_video_size(i, &w, &h)
		                                       : fw89_camera_size(i, &w, &h));
		        i++) {
			struct camera_layout l;
			layout_for(&l, video, i);
			if ((size_t)(l.w * l.h) > most)
				most = (size_t)(l.w * l.h);
		}
	return most;
}

static int create(fw89_app *app) {
	static const struct fw89_screen_definition screen = {.id = "viewfinder", .build = build, .key = key};
	size_t pixels = most_pixels();
	struct viewfinder *v = calloc(1, sizeof(*v) + 2 * pixels * sizeof(uint16_t));
	if (!v)
		return -ENOMEM;
	v->pixels = pixels;
	v->display = v->preview + pixels;
	pthread_mutex_init(&v->lock, NULL);
	pthread_cond_init(&v->wake, NULL);
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&v->ended, &attr);
	pthread_condattr_destroy(&attr);
	v->settings = camera_prefs_open();
	v->flash = fw89_camera_has_flash();
	camera_prefs_get(v->settings, &v->shot);
	reshape(v);
	fw89_app_set_data(app, v);
	v->screen = fw89_screen_push(app, &screen, v);
	if (!v->screen) {
		if (v->settings)
			fw89_settings_close(v->settings);
		pthread_cond_destroy(&v->wake);
		pthread_cond_destroy(&v->ended);
		pthread_mutex_destroy(&v->lock);
		free(v);
		fw89_app_set_data(app, NULL);
		return -ENOMEM;
	}
	fw89_event_subscribe(app, FW89_EVENT_CALL, on_event, v);
	start(app);
	return 0;
}

static void destroy(fw89_app *app) {
	struct viewfinder *v = fw89_app_data(app);
	if (v) {
		v->timer = 0; /* ui_sdk_app_closed already removed it. */
		pause_camera(app);
		if (v->settings)
			fw89_settings_close(v->settings);
		pthread_cond_destroy(&v->wake);
		pthread_cond_destroy(&v->ended);
		pthread_mutex_destroy(&v->lock);
		free(v);
	}
}

const struct fw89_app_definition fw89_app_camera = {
        .id = "camera",
        .name = "camera.name",
        .icon = FW89_ICON_CAMERA,
        .create = create,
        .pause = pause_camera,
        .resume = start,
        .destroy = destroy,
};
