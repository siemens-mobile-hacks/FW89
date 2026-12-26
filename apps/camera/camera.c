/* SPDX-License-Identifier: MIT */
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

/* A recording stops, complete, below this much free space (D140). */
#define MIN_FREE      (1024u * 1024u)
#define PREVIEW_EVERY 8u
/* The viewfinder's frames at most 8 a second: at the sensor's 15 the handset's conversion alone
   (about 95 ms a frame) took the whole CPU. */
#define VIEWFINDER_US 125000
/* Below the UI's 100 (SCHED_FIFO without time slices, D127): a worker that never waits for a
   frame would otherwise hold off keys and drawing. */
#define WORKER_PRIORITY 90
/* A call rings after this even if the card is still busy with the recording. */
#define CALL_WAIT_S 5
/* powerd's "Battery low" (POWERD_ALERT_LOW). */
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

/* Why a recording ended other than by its stop key, or a photo failed: the caption afterwards. */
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

static const char *const labels[] = {[OPENING] = "camera.opening",
        [READY] = "camera.ready",
        [SAVING] = "camera.saving",
        [SAVE_FAILED] = "camera.failed_save",
        [FAILED] = "camera.failed"};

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
	fw89_timer *timer;
	fw89_settings *settings;
	struct camera_prefs shot;
	fw89_el image;
	int width, height;
	uint16_t *display;
	pthread_mutex_t lock;
	pthread_cond_t wake;  /* a key, a stop or Settings closing, for the waiting worker */
	pthread_cond_t ended; /* a recording, for a call that waits to ring */
	pthread_t worker;
	bool started, stop, shutter, card, fresh, record, finish, mute;
	bool parked;   /* Settings is open: no viewfinder frames */
	bool rec_card; /* the recording in progress is on the card */
	enum notice halt, notice, shown_notice;
	bool video, shown_video, shown_mute;
	enum state state, shown;
	uint32_t rec_s, shown_s;
	char path[PHOTO_PATH_SIZE], shown_path[PHOTO_PATH_SIZE];
	char leftover[PHOTO_PATH_SIZE]; /* empty, on a card that is out: deleted once it is back */
	bool card_in;
	uint16_t preview[];
};

static void preview(struct viewfinder *v, const uint8_t *pixels) {
	uint16_t *out = v->preview;
	for (int y = 0; y < v->height; y++) {
		int row = FW89_CAMERA_HEIGHT - 1 - y * FW89_CAMERA_HEIGHT / v->height;
		for (int x = 0; x < v->width; x++) {
			const uint8_t *p =
			        pixels + 3 * (row * FW89_CAMERA_WIDTH + x * FW89_CAMERA_WIDTH / v->width);
			*out++ = ((p[2] & 248) << 8) | ((p[1] & 252) << 3) | (p[0] >> 3);
		}
	}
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

/* A recording from start to stop: the worker's loop while it runs. Returns the notice. */
static enum notice record(
        struct viewfinder *v, uint8_t *pixels, bool card, const struct camera_prefs *shot) {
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
		if (fd >= 0)
			photo_finish(fd, path, err);
		return NOTICE_FAILED;
	}
	pthread_mutex_lock(&v->lock);
	v->state = RECORDING;
	v->rec_s = 0;
	v->mute = fw89_camera_record_sound() != 0;
	pthread_mutex_unlock(&v->lock);
	enum notice notice = NOTICE_NONE;
	uint32_t checked = 0;
	for (unsigned frame = 0;; frame++) {
		pthread_mutex_lock(&v->lock);
		bool end = v->stop || v->finish;
		if (!notice)
			notice = v->halt;
		pthread_mutex_unlock(&v->lock);
		if (end || notice)
			break;
		/* The preview every eighth picture (the owner, D140): its conversion costs about as
		   much as coding a 176x144 picture. */
		bool show = frame % PREVIEW_EVERY == 0;
		err = fw89_camera_record_frame(show ? pixels : NULL);
		if (err) {
			notice = err == -ECANCELED     ? NOTICE_NONE
			         : err == -ENOSPC      ? NOTICE_FULL
			         : card_lost(dir, err) ? NOTICE_CARD_REMOVED
			                               : NOTICE_FAILED;
			break;
		}
		int sound = fw89_camera_record_sound();
		if (sound == -EINTR) {
			notice = NOTICE_CALL;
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
		if (show) {
			preview(v, pixels);
			v->fresh = true;
		}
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
		uint64_t now = now_us();
		if (!v->parked && now >= due_us)
			return;
		struct timespec until;
		clock_gettime(CLOCK_REALTIME, &until);
		uint64_t ns = (uint64_t)until.tv_nsec + (v->parked ? 1000000000u : (due_us - now) * 1000u);
		until.tv_sec += (time_t)(ns / 1000000000u);
		until.tv_nsec = (long)(ns % 1000000000u);
		pthread_cond_timedwait(&v->wake, &v->lock, &until);
	}
}

static void *capture(void *arg) {
	struct viewfinder *v = arg;
	uint8_t *pixels = malloc(FW89_CAMERA_BYTES);
	int ret = pixels ? fw89_camera_open() : -ENOMEM;
	if (!ret) {
		uint64_t due = 0;
		for (;;) {
			pthread_mutex_lock(&v->lock);
			pace(v, due);
			bool stop = v->stop, shoot = v->shutter, card = v->card, rec = v->record;
			struct camera_prefs shot = v->shot;
			v->shutter = v->record = false;
			pthread_mutex_unlock(&v->lock);
			if (stop && !shoot)
				break;
			if (rec) {
				enum notice n = record(v, pixels, card, &shot);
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
			char path[PHOTO_PATH_SIZE], dir[CAMERA_LOCATION_SIZE];
			int err = 0;
			bool fallback = false;
			if (shoot) {
				int fd = photo_create(folder(&shot, card, "Pictures", dir, sizeof(dir), &fallback),
				        "IMG", shot.format == FW89_CAMERA_BMP ? "bmp" : "jpg", path);
				err = fd < 0 ? fd
				             : photo_finish(fd, path,
				                       fw89_camera_still(shot.size,
				                               (enum fw89_camera_format)shot.format, shot.quality,
				                               fd));
				if (err)
					printf("camera: saving failed %d\n", err);
				if (fd >= 0 && card_lost(dir, err))
					leave(v, path);
				pthread_mutex_lock(&v->lock);
				stop = v->stop;
				pthread_mutex_unlock(&v->lock);
				if (stop)
					break;
			}
			due = now_us() + VIEWFINDER_US;
			ret = fw89_camera_frame(pixels);
			if (ret)
				break;
			pthread_mutex_lock(&v->lock);
			preview(v, pixels);
			v->fresh = true;
			if (shoot) {
				v->state = err ? SAVE_FAILED : SAVED;
				v->notice = err == -ENOSPC        ? NOTICE_PHOTO_FULL
				            : card_lost(dir, err) ? NOTICE_CARD_NONE
				            : !err && fallback    ? NOTICE_DEFAULT
				                                  : NOTICE_NONE;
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

/* The UI thread's checks while recording: the battery and the card (D140). */
static void watch(struct viewfinder *v) {
	struct fw89_status status;
	fw89_status_get(&status);
	enum notice n = NOTICE_NONE;
	if (status.battery_mv && !status.charging && status.battery <= LOW_BATTERY)
		n = NOTICE_BATTERY;
	else if (v->rec_card && status.card != FW89_CARD_MOUNTED)
		n = NOTICE_CARD_REMOVED;
	if (n && !v->halt)
		v->halt = n;
}

/* Under the lock. */
static void clean_card(struct viewfinder *v) {
	struct fw89_status status;
	struct stat st;
	fw89_status_get(&status);
	bool in = status.card == FW89_CARD_MOUNTED;
	if (in && !v->card_in && v->leftover[0]) {
		if (stat(v->leftover, &st) == 0 && st.st_size == 0)
			unlink(v->leftover);
		v->leftover[0] = '\0';
	}
	v->card_in = in;
}

static void update(void *ctx) {
	struct viewfinder *v = ctx;
	pthread_mutex_lock(&v->lock);
	bool fresh = v->fresh;
	if (fresh) {
		memcpy(v->display, v->preview, v->width * v->height * sizeof(*v->display));
		v->fresh = false;
	}
	if (v->state == RECORDING)
		watch(v);
	clean_card(v);
	bool changed = v->shown != v->state || strcmp(v->path, v->shown_path) ||
	               v->shown_s != v->rec_s || v->shown_notice != v->notice ||
	               v->shown_video != v->video || v->shown_mute != v->mute;
	/* What the screen shows from now on, for tests: the keys act on it. */
	if (v->shown == OPENING && v->state == READY)
		printf("camera: viewfinder ready\n");
	else if (v->shown != SAVED && v->state == SAVED && v->path[0] && !v->video)
		printf("camera: saved %s\n", v->path);
	v->shown = v->state;
	v->shown_s = v->rec_s;
	v->shown_notice = v->notice;
	v->shown_video = v->video;
	v->shown_mute = v->mute;
	strcpy(v->shown_path, v->path);
	pthread_mutex_unlock(&v->lock);
	if (changed) {
		fw89_app_keep_screen_on(fw89_screen_app(v->screen), v->shown != FAILED);
		fw89_screen_rebuild(v->screen);
	} else if (fresh)
		fw89_el_refresh(v->screen, v->image);
}

/* Under the picture, inside the padding that the picture itself has no room for. */
static fw89_el caption_box(fw89_screen *s, fw89_el parent, unsigned flags) {
	fw89_el el = fw89_el_box(s, parent, flags | FW89_EL_CENTER, FW89_GAP_XS);
	fw89_el_set_width(s, el, fw89_ui_size(FW89_SIZE_SCREEN_W) - 2 * fw89_ui_size(FW89_SIZE_PAD));
	return el;
}

static void build(fw89_screen *s) {
	struct viewfinder *v = fw89_screen_ctx(s);
	bool recording = v->shown == RECORDING;
	fw89_title(s, fw89_tr(v->shown_video ? "camera.video" : "camera.photo"));
	if (v->shown == OPENING || v->shown == FAILED) {
		fw89_empty(s, v->shown == OPENING ? FW89_ICON_FILE_IMAGE : FW89_ICON_WARNING,
		        fw89_tr(labels[v->shown]), "");
	} else {
		fw89_screen_style(s, FW89_SCREEN_NO_PAD);
		fw89_el root = fw89_panel(s, FW89_GAP_S);
		fw89_el box = fw89_el_box(s, root, FW89_EL_CENTER | FW89_EL_FILL, FW89_GAP_S);
		v->image = fw89_el_image(s, box, 0, v->display, v->width, v->height, v->width);
		char path[PHOTO_PATH_SIZE + 32], line[sizeof(path) + 64];
		const char *text = NULL;
		fw89_folder_display(path, sizeof(path), v->shown_path);
		if (recording) {
			snprintf(line, sizeof(line), "%u:%02u%s%s", (unsigned)(v->shown_s / 60),
			        (unsigned)(v->shown_s % 60), v->shown_mute ? "  " : "",
			        v->shown_mute ? fw89_tr("camera.no_sound") : "");
			fw89_el row = caption_box(s, box, FW89_EL_ROW);
			fw89_el_icon(s, row, 0, FW89_ICON_CIRCLE | FW89_ICON_FILL, FW89_ICONSIZE_SMALL,
			        FW89_C_DANGER);
			fw89_el_text(s, row, 0, FW89_TEXT_CAPTION, FW89_C_DANGER, line);
		} else if (v->shown == SAVED && v->shown_notice) {
			snprintf(line, sizeof(line), "%s: %s", fw89_tr(notices[v->shown_notice]), path);
			text = line;
		} else if (v->shown == SAVED) {
			text = path;
		} else if (v->shown == SAVE_FAILED && v->shown_notice) {
			text = fw89_tr(notices[v->shown_notice]);
		} else if (v->shown != READY) {
			text = fw89_tr(labels[v->shown]);
		} else if (v->shown_video) {
			text = fw89_tr("camera.ready_video");
		}
		if (text)
			fw89_el_text(s, caption_box(s, box, 0), FW89_EL_WRAP | FW89_EL_CENTER,
			        FW89_TEXT_CAPTION, FW89_C_TEXT, text);
	}
	bool ready = idle(v->shown);
	fw89_softkeys(s, v->shown == SAVING || recording ? NULL : fw89_tr("camera.settings"),
	        recording ? FW89_ICON_CHECK_CIRCLE
	        : ready   ? FW89_ICON_CIRCLE
	                  : FW89_ICON_NONE,
	        fw89_tr(recording ? "camera.stop" : "ui.back"));
}

static void settings_closed(void *ctx) {
	struct viewfinder *v = ctx;
	pthread_mutex_lock(&v->lock);
	v->parked = false;
	pthread_cond_signal(&v->wake);
	pthread_mutex_unlock(&v->lock);
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct viewfinder *v = fw89_screen_ctx(s);
	if (k->type != FW89_KEY_PRESS)
		return k->role == FW89_ROLE_SOFT_LEFT || k->role == FW89_ROLE_CAMERA ||
		       k->role == FW89_ROLE_CENTER || k->role == FW89_ROLE_LEFT ||
		       k->role == FW89_ROLE_RIGHT ||
		       (v->shown == RECORDING && k->role == FW89_ROLE_SOFT_RIGHT);
	pthread_mutex_lock(&v->lock);
	bool handled = true, rebuild = false;
	bool can = idle(v->shown) && idle(v->state);
	switch (k->role) {
		case FW89_ROLE_SOFT_LEFT:
			if (v->shown != SAVING && v->shown != RECORDING && v->state != RECORDING &&
			        !v->record) {
				v->parked = true;
				pthread_mutex_unlock(&v->lock);
				camera_prefs_push(fw89_screen_app(s), v->settings, settings_closed, v);
				return true;
			}
			break;
		case FW89_ROLE_LEFT:
		case FW89_ROLE_RIGHT:
			/* Photo and video: the joystick switches, kept for the next start. */
			if (can || v->state == FAILED) {
				v->video = !v->video;
				camera_prefs_set_video(v->settings, v->video);
				if (v->state != FAILED)
					v->state = READY;
				v->notice = NOTICE_NONE;
				v->path[0] = '\0';
				rebuild = true;
			}
			break;
		case FW89_ROLE_SOFT_RIGHT:
			if (v->state == RECORDING)
				v->finish = true;
			else
				handled = false;
			break;
		case FW89_ROLE_CAMERA:
		case FW89_ROLE_CENTER:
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
				camera_prefs_get(v->settings, &v->shot);
				v->card = status.card == FW89_CARD_MOUNTED;
				/* Shown at once: the worker opens the file and starts meanwhile. */
				if (v->video) {
					v->record = true;
					/* Left by the last recording, or by a stop while one failed to start. */
					v->finish = v->rec_card = false;
					v->halt = NOTICE_NONE;
					v->notice = NOTICE_NONE;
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
			handled = false;
	}
	pthread_mutex_unlock(&v->lock);
	if (rebuild)
		update(v);
	return handled;
}

/* A call ends the recording before it rings: the ring needs the microphone's audio path. */
static void on_event(const struct fw89_event *ev, void *ctx) {
	struct viewfinder *v = ctx;
	if (ev->u.call.state == FW89_CALL_NONE || ev->u.call.state == FW89_CALL_ENDED)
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
	v->stop = v->shutter = v->fresh = v->record = v->finish = v->parked = false;
	v->halt = NOTICE_NONE;
	v->timer = fw89_timer_start(app, 80, true, update, v);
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
	fw89_app_keep_screen_on(app, false);
	struct viewfinder *v = fw89_app_data(app);
	if (v->timer) {
		fw89_timer_stop(v->timer);
		v->timer = NULL;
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

static int create(fw89_app *app) {
	static const struct fw89_screen_def screen = {.id = "viewfinder", .build = build, .key = key};
	int width = fw89_ui_size(FW89_SIZE_SCREEN_W) < 208 ? 128 : 208;
	int height = width * 3 / 4;
	struct viewfinder *v = calloc(1, sizeof(*v) + 2 * width * height * sizeof(uint16_t));
	if (!v)
		return -ENOMEM;
	v->width = width;
	v->height = height;
	v->display = v->preview + width * height;
	pthread_mutex_init(&v->lock, NULL);
	pthread_cond_init(&v->wake, NULL);
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&v->ended, &attr);
	pthread_condattr_destroy(&attr);
	v->settings = camera_prefs_open();
	struct camera_prefs p;
	camera_prefs_get(v->settings, &p);
	v->video = v->shown_video = p.video;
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
	fw89_subscribe(app, FW89_EV_MASK(FW89_EV_CALL), on_event, v);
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
		pthread_cond_destroy(&v->wake);
		pthread_cond_destroy(&v->ended);
		pthread_mutex_destroy(&v->lock);
		free(v);
	}
}

const struct fw89_app_def fw89_app_camera = {
        .id = "camera",
        .name = "camera.name",
        .icon = FW89_ICON_CAMERA,
        .create = create,
        .pause = pause_camera,
        .resume = start,
        .destroy = destroy,
};
