/* SPDX-License-Identifier: MIT */
/*
 * The Camera app's recording states (apps/camera/camera.c): its keys, its timer's update() and its
 * worker thread, with the SDK's camera and UI replaced. Usage: test_camera_app WORKDIR
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <sys/stat.h>

#include "../../../apps/camera/camera.c"

static int failures;
#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

static char work[512];
static void *app_data;
static struct fw89_status status = {.battery = 80, .battery_mv = 3900};
static atomic_bool hold_frame, in_frame, stop_in_start;
static atomic_int start_error, pictures, sound_error;
static atomic_int still_error;
static fw89_event_callback on_ev;
static char caption[1024], toast[1024];
static int fake;
#define FAKE(type) ((type *)(void *)&fake)

/* The UI. */
const char *fw89_tr(const char *key) {
	return key;
}
void *fw89_app_data(fw89_app *app) {
	(void)app;
	return app_data;
}
void fw89_app_set_data(fw89_app *app, void *data) {
	(void)app;
	app_data = data;
}
void fw89_app_set_keep_screen_on(fw89_app *app, bool on) {
	(void)app;
	(void)on;
}
fw89_screen *fw89_screen_push(fw89_app *app, const struct fw89_screen_definition *def, void *ctx) {
	(void)app;
	(void)def;
	(void)ctx;
	return FAKE(fw89_screen);
}
void *fw89_screen_data(fw89_screen *s) {
	(void)s;
	return app_data;
}
fw89_app *fw89_screen_app(fw89_screen *s) {
	(void)s;
	return FAKE(fw89_app);
}
void fw89_screen_rebuild(fw89_screen *s) {
	(void)s;
}
void fw89_screen_set_layout(fw89_screen *s, enum fw89_screen_layout style) {
	(void)s;
	(void)style;
}
void fw89_screen_set_title(fw89_screen *s, const char *text) {
	(void)s;
	(void)text;
}
void fw89_screen_set_empty_message(fw89_screen *s, uint16_t icon, const char *title, const char *text) {
	(void)s;
	(void)icon;
	(void)title;
	(void)text;
}
void fw89_toast_show(const char *text, uint16_t icon) {
	(void)icon;
	snprintf(toast, sizeof(toast), "%s", text);
}

/* view.c. */
void camera_layout(struct camera_layout *l, unsigned pic_w, unsigned pic_h) {
	*l = (struct camera_layout){.w = 120, .h = (int)(120 * pic_h / pic_w)};
}
void camera_view_build(fw89_screen *s, const struct camera_layout *l,
        const struct camera_look *look, struct camera_view *v) {
	(void)s;
	(void)l;
	(void)v;
	snprintf(caption, sizeof(caption), "%s", look->message ? look->message : "");
}
void camera_view_time(fw89_screen *s, const struct camera_view *v, uint32_t seconds) {
	(void)s;
	(void)v;
	(void)seconds;
}
void fw89_folder_display(char *buf, size_t len, const char *path) {
	snprintf(buf, len, "shown:%s", path);
}
int fw89_event_subscribe(fw89_app *app, unsigned mask, fw89_event_callback fn, void *ctx) {
	(void)app;
	(void)ctx;
	CHECK(mask == FW89_EVENT_CALL);
	on_ev = fn;
	return 1;
}
void fw89_element_redraw_image(fw89_screen *s, fw89_element e) {
	(void)s;
	(void)e;
}
void fw89_screen_set_softkeys(fw89_screen *s, const char *l, uint16_t icon, const char *r) {
	(void)s;
	(void)l;
	(void)icon;
	(void)r;
}
static int start_timer(
        fw89_app *app, uint32_t ms, bool repeat, void (*cb)(void *ctx), void *ctx) {
	(void)app;
	(void)ms;
	(void)repeat;
	(void)cb;
	(void)ctx;
	return 1;
}
int fw89_timer_start_once(fw89_app *app, unsigned ms, fw89_timer_callback fn, void *ctx) {
	return start_timer(app, ms, false, fn, ctx);
}

int fw89_timer_start_repeating(fw89_app *app, unsigned ms, fw89_timer_callback fn, void *ctx) {
	return start_timer(app, ms, true, fn, ctx);
}

void fw89_timer_stop(int t) {
	(void)t;
}
void fw89_status_get(struct fw89_status *st) {
	*st = status;
}
void fw89_settings_close(fw89_settings *st) {
	(void)st;
}

static unsigned preview_every = 2; /* the settings */
static int kept_exposure;

/* prefs.c and photo.c's folder. */
fw89_settings *camera_prefs_open(void) {
	return NULL;
}
void camera_prefs_get(fw89_settings *st, struct camera_prefs *p) {
	(void)st;
	*p = (struct camera_prefs){.video = true,
	        .video_preview = preview_every,
	        .flash = FW89_CAMERA_FLASH_ON,
	        .exposure = kept_exposure};
}
void camera_prefs_set_exposure(fw89_settings *st, int level) {
	(void)st;
	kept_exposure = level;
}
void camera_prefs_set_flash(fw89_settings *st, enum fw89_camera_flash flash) {
	(void)st;
	(void)flash;
}
void camera_prefs_set_video(fw89_settings *st, bool video) {
	(void)st;
	(void)video;
}
void camera_prefs_push(fw89_app *app, fw89_settings *st, bool video, bool flash,
        void (*pressed)(void *), void (*closed)(void *), void *ctx) {
	(void)app;
	(void)pressed;
	(void)st;
	(void)video;
	(void)flash;
	(void)closed;
	(void)ctx;
}
uint64_t camera_ms(void) {
	return 1000;
}
void fw89_app_close(fw89_app *app) {
	(void)app;
}
static bool on_card(const char *path) {
	return strstr(path, "/card") != NULL;
}
bool photo_on_card(const char *path) {
	return on_card(path);
}
int photo_folder(const char *location, bool card, const char *name, char *buf, size_t len) {
	(void)location;
	(void)name;
	snprintf(buf, len, "%s/%s", work, card ? "card" : "data");
	return 0;
}
int photo_create(const char *folder, const char *prefix, const char *ext, char *path) {
	snprintf(path, PHOTO_PATH_SIZE, "%s/%s_1.%s", folder, prefix, ext);
	return open(path, O_CREAT | O_RDWR | O_TRUNC, 0600);
}
int photo_finish(int fd, const char *path, int ret) {
	close(fd);
	if (ret)
		unlink(path);
	return ret;
}

/* The camera. */
int fw89_camera_open(void) {
	return 0;
}
int fw89_camera_close(void) {
	return 0;
}
void fw89_camera_abort(void) {
}
int fw89_camera_size(unsigned index, unsigned *width, unsigned *height) {
	*width = 1280;
	*height = 1024;
	return index ? -EINVAL : 0;
}
int fw89_camera_video_size(unsigned index, unsigned *width, unsigned *height) {
	*width = 320;
	*height = 240;
	return index ? -EINVAL : 0;
}
int fw89_camera_zoom(unsigned step) {
	return step < 3 ? 10 + (int)step : -EINVAL;
}
static atomic_int aimed_zoom, exposure_now, exposure_calls, shot_zoom, shot_flash;
static atomic_bool aimed_video, in_picture;
static atomic_int aims;
int fw89_camera_aim(bool video, unsigned size, unsigned zoom) {
	CHECK(!size && !in_picture);
	aims++;
	aimed_video = video;
	aimed_zoom = (int)zoom;
	return 0;
}
int fw89_camera_exposure(int level) {
	exposure_now = level;
	exposure_calls++;
	return 0;
}
bool fw89_camera_has_flash(void) {
	return true;
}
/* Every pixel says which shape the picture has. */
static void paint(uint16_t *rgb, unsigned width, unsigned height) {
	CHECK(width == 120 && height == (aimed_video ? 90 : 96));
	for (unsigned i = 0; i < width * height; i++)
		rgb[i] = (uint16_t)height;
}
int fw89_camera_view(uint16_t *rgb, unsigned width, unsigned height) {
	paint(rgb, width, height);
	in_frame = true;
	while (hold_frame)
		usleep(500);
	in_frame = false;
	return 0;
}
int fw89_camera_shoot(unsigned index, unsigned zoom, enum fw89_camera_flash flash,
        enum fw89_camera_format format, unsigned quality, int fd) {
	(void)index;
	(void)format;
	(void)quality;
	(void)fd;
	shot_zoom = (int)zoom;
	shot_flash = (int)flash;
	return still_error;
}
static bool press(enum fw89_key_role role) {
	struct fw89_key k = {.type = FW89_KEY_PRESS, .role = role};
	return key(FAKE(fw89_screen), &k);
}
static void press_code(enum fw89_key_code code) {
	struct fw89_key k = {.type = FW89_KEY_PRESS, .code = code};
	CHECK(key(FAKE(fw89_screen), &k));
}
int fw89_camera_record_start(unsigned size, int fd, unsigned flags) {
	(void)size;
	(void)fd;
	(void)flags;
	pictures = 0;
	if (atomic_exchange(&stop_in_start, false))
		press(FW89_KEY_ROLE_CENTER);
	return start_error;
}
static atomic_int previews;
static atomic_bool hold_picture, picture_held;
int fw89_camera_record_view(uint16_t *rgb, unsigned width, unsigned height) {
	CHECK(!rgb || pictures % (int)preview_every == 0);
	if (rgb) {
		paint(rgb, width, height);
		previews++;
	}
	in_picture = true;
	usleep(1000);
	while (hold_picture) {
		picture_held = true;
		usleep(500);
	}
	in_picture = picture_held = false;
	pictures++;
	return 0;
}
int fw89_camera_record_sound(void) {
	return sound_error;
}
void fw89_camera_record_progress(uint32_t *ms, uint64_t *bytes, uint32_t *n) {
	if (ms)
		*ms = (uint32_t)pictures;
	if (bytes)
		*bytes = 0;
	if (n)
		*n = (uint32_t)pictures;
}
int fw89_camera_record_stop(void) {
	return 0;
}

/* The worker without its real-time priority, which needs root. */
int __real_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
	(void)a;
	return __real_pthread_create(t, NULL, fn, arg);
}

static enum state state_now(void) {
	struct viewfinder *v = app_data;
	pthread_mutex_lock(&v->lock);
	enum state s = v->state;
	pthread_mutex_unlock(&v->lock);
	return s;
}

/* Turns of about 1 ms that a wait may take: creating a file can take seconds on a busy disk. */
#define WAITS 30000

/* The timer's updates until the app is idle, or for a recording to have n pictures. */
static void run_idle(void) {
	for (int i = 0; i < WAITS && !idle(state_now()); i++) {
		update(app_data);
		usleep(1000);
	}
	update(app_data);
	CHECK(idle(state_now()));
}
static void run_pictures(int n) {
	for (int i = 0; i < WAITS && state_now() == RECORDING && pictures < n; i++) {
		update(app_data);
		usleep(1000);
	}
}

static bool exists(const char *folder) {
	char path[600];
	snprintf(path, sizeof(path), "%s/%s/VID_1.mp4", work, folder);
	return access(path, F_OK) == 0;
}
static void clean(void) {
	char path[600];
	snprintf(path, sizeof(path), "%s/card/VID_1.mp4", work);
	unlink(path);
	snprintf(path, sizeof(path), "%s/data/VID_1.mp4", work);
	unlink(path);
}

static void record_and_stop(const char *folder) {
	pictures = 0;
	previews = 0;
	press(FW89_KEY_ROLE_CENTER);
	run_pictures(5);
	for (int i = 5; i < WAITS && !previews; i++)
		run_pictures(i + 1);
	CHECK(state_now() == RECORDING && pictures >= 5 && previews);
	press(FW89_KEY_ROLE_CENTER);
	run_idle();
	struct viewfinder *v = app_data;
	CHECK(v->state == SAVED && v->notice == NOTICE_NONE && v->path[0]);
	CHECK(exists(folder));
	clean();
}

static void call(uint8_t to) {
	struct fw89_event ev = {.type = FW89_EVENT_CALL};
	ev.data.call.state = to;
	on_ev(&ev, app_data);
}

/* The recording is over, and the microphone free, when the event's handler returns: the UI rings
   right after it. */
static void test_call(struct viewfinder *v) {
	pictures = 0;
	press(FW89_KEY_ROLE_CENTER);
	run_pictures(5);
	call(FW89_CALL_NONE);
	CHECK(state_now() == RECORDING);
	call(FW89_CALL_INCOMING);
	CHECK(state_now() == SAVED && v->notice == NOTICE_CALL && exists("data"));
	int had = pictures;
	usleep(5000);
	CHECK(pictures == had);
	update(v);
	clean();

	/* Before the worker takes it: no recording starts under the call. */
	hold_frame = true;
	for (int i = 0; i < WAITS && !in_frame; i++)
		usleep(1000);
	press(FW89_KEY_ROLE_CENTER);
	CHECK(state_now() == RECORDING);
	call(FW89_CALL_INCOMING);
	hold_frame = false;
	for (int i = 0; i < WAITS && state_now() != READY; i++)
		usleep(1000);
	CHECK(state_now() == READY && !exists("data"));
	update(v);
}

static void photo(void) {
	caption[0] = toast[0] = '\0';
	press(FW89_KEY_ROLE_CENTER);
	run_idle();
	build(FAKE(fw89_screen));
}

static void test_photo(struct viewfinder *v) {
	press(FW89_KEY_ROLE_LEFT);
	CHECK(!v->shot.video);
	photo();
	CHECK(v->state == SAVED && !strncmp(toast, "shown:", 6) && !caption[0]);
	CHECK(shot_flash == FW89_CAMERA_FLASH_ON);
	still_error = -ENOSPC;
	photo();
	CHECK(v->state == SAVE_FAILED && !strcmp(caption, "camera.photo_full") && !toast[0]);
	still_error = -EIO;
	photo();
	CHECK(v->state == SAVE_FAILED && !strcmp(caption, "camera.failed_save") && !toast[0]);
	still_error = 0;
	/* Any key puts the message away. */
	press_code(FW89_KEY_CODE_2);
	build(FAKE(fw89_screen));
	CHECK(v->state == READY && !caption[0]);
	press_code(FW89_KEY_CODE_8);

	/* Below the battery's limit the flash stays off, whatever the setting. */
	status.battery = LOW_BATTERY;
	update(v);
	photo();
	CHECK(v->state == SAVED && shot_flash == FW89_CAMERA_FLASH_OFF);
	press_code(FW89_KEY_CODE_STAR);
	CHECK(!strcmp(toast, "camera.flash_low") && v->shot.flash == FW89_CAMERA_FLASH_ON);
	status.charging = true;
	update(v);
	photo();
	CHECK(shot_flash == FW89_CAMERA_FLASH_ON);
	status.charging = false;
	status.battery = 80;
	update(v);
}

/* Frames until the camera is aimed as the app now wants. */
static void settle(struct viewfinder *v) {
	for (int i = 0; i < 2000; i++) {
		update(v);
		usleep(1000);
		if (aimed_zoom == (int)v->zoom && exposure_now == v->shot.exposure &&
		        aimed_video == v->shot.video)
			return;
	}
	CHECK(!"settled");
}

static void test_values(struct viewfinder *v) {
	for (int i = 0; i < 5; i++)
		press(FW89_KEY_ROLE_UP);
	settle(v);
	CHECK(v->zoom == 2);
	photo();
	CHECK(shot_zoom == 2);
	for (int i = 0; i < 5; i++)
		press(FW89_KEY_ROLE_DOWN);
	settle(v);
	CHECK(v->zoom == 0);
	for (int i = 0; i < 5; i++)
		press_code(FW89_KEY_CODE_8);
	settle(v);
	CHECK(exposure_now == -FW89_CAMERA_EXPOSURE_MAX && kept_exposure == exposure_now);
	/* Every session starts at 0: the level is set again. */
	exposure_now = 0;
	exposure_calls = 0;
	fw89_app_camera.pause(FAKE(fw89_app));
	fw89_app_camera.resume(FAKE(fw89_app));
	settle(v);
	run_idle();
	CHECK(exposure_calls == 1);
	/* While recording only the zoom changes. */
	press(FW89_KEY_ROLE_LEFT);
	settle(v);
	pictures = 0;
	press(FW89_KEY_ROLE_CENTER);
	run_pictures(5);
	press_code(FW89_KEY_CODE_2);
	press_code(FW89_KEY_CODE_STAR);
	press(FW89_KEY_ROLE_LEFT);
	press(FW89_KEY_ROLE_DOWN);
	CHECK(!v->zoom && v->shot.video && v->shot.exposure == -FW89_CAMERA_EXPOSURE_MAX);
	/* Several presses in a picture's time are one step to the last of them, and a held key steps on
	   to the end. */
	hold_picture = true;
	for (int i = 0; i < WAITS && !picture_held; i++)
		usleep(1000);
	CHECK(picture_held);
	int had = aims;
	struct fw89_key held = {.type = FW89_KEY_REPEAT, .role = FW89_KEY_ROLE_UP};
	press(FW89_KEY_ROLE_UP);
	for (int i = 0; i < 6; i++)
		CHECK(key(FAKE(fw89_screen), &held));
	CHECK(v->zoom == 2 && aims == had && state_now() == RECORDING && v->shown == RECORDING);
	hold_picture = false;
	run_pictures(pictures + 5);
	CHECK(aims == had + 1 && aimed_zoom == 2 && aimed_video);
	press(FW89_KEY_ROLE_UP);
	press(FW89_KEY_ROLE_DOWN);
	run_pictures(pictures + 5);
	CHECK(aimed_zoom == 1);
	press(FW89_KEY_ROLE_CENTER);
	run_idle();
	/* The viewfinder stays at the recording's last step, and the next recording starts there. */
	CHECK(v->state == SAVED && v->zoom == 1);
	settle(v);
	CHECK(aimed_zoom == 1);
	pictures = 0;
	press(FW89_KEY_ROLE_CENTER);
	run_pictures(5);
	CHECK(aimed_zoom == 1);
	press(FW89_KEY_ROLE_CENTER);
	run_idle();
	press(FW89_KEY_ROLE_DOWN);
	settle(v);
	clean();
}

/* A frame that was under way when the shape changed never reaches the screen. */
static void test_shape(struct viewfinder *v) {
	CHECK(v->shot.video);
	for (int turn = 0; turn < 6; turn++) {
		hold_frame = true;
		for (int i = 0; i < WAITS && !in_frame; i++) {
			update(v);
			usleep(1000);
		}
		CHECK(in_frame);
		press(FW89_KEY_ROLE_LEFT);
		hold_frame = false;
		bool drawn = false;
		for (int i = 0; i < 2000 && !drawn; i++) {
			update(v);
			CHECK(!v->display[0] || v->display[0] == v->layout.h);
			drawn = v->display[0] == v->layout.h;
			usleep(500);
		}
		CHECK(drawn);
	}
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	snprintf(work, sizeof(work), "%s", argv[1]);
	char dir[600];
	mkdir(work, 0700);
	snprintf(dir, sizeof(dir), "%s/card", work);
	mkdir(dir, 0700);
	snprintf(dir, sizeof(dir), "%s/data", work);
	mkdir(dir, 0700);
	clean();
	CHECK(!fw89_app_camera.create(FAKE(fw89_app)));
	run_idle();
	struct viewfinder *v = app_data;

	/* M6: a recording on the card, the card gone, the next one goes to the phone. The worker is
	   held in a viewfinder frame, so update() runs before it takes the new recording. */
	status.card = FW89_CARD_MOUNTED;
	record_and_stop("card");
	status.card = FW89_CARD_NONE;
	hold_frame = true;
	for (int i = 0; i < WAITS && !in_frame; i++)
		usleep(1000);
	pictures = 0;
	press(FW89_KEY_ROLE_CENTER);
	update(v);
	hold_frame = false;
	run_pictures(5);
	CHECK(state_now() == RECORDING && pictures >= 5);
	press(FW89_KEY_ROLE_CENTER);
	run_idle();
	CHECK(v->state == SAVED && v->notice == NOTICE_NONE && exists("data"));
	clean();

	for (preview_every = 1; preview_every <= 8; preview_every *= 2) {
		settings_closed(v);
		record_and_stop("data");
	}
	preview_every = 2;
	settings_closed(v);

	/* L9: stopped before the first picture: no file, nothing shown as saved. */
	stop_in_start = true;
	press(FW89_KEY_ROLE_CENTER);
	run_idle();
	CHECK(v->state == READY && !v->path[0] && !exists("data"));

	/* L10: stopped while the start fails: the next recording runs. */
	start_error = -ENOSPC;
	stop_in_start = true;
	press(FW89_KEY_ROLE_CENTER);
	run_idle();
	CHECK(v->state == SAVE_FAILED && v->notice == NOTICE_FULL && !exists("data"));
	start_error = 0;
	record_and_stop("data");

	/* The microphone fails during a recording: it goes on, and the screen says it has no sound. */
	pictures = 0;
	press(FW89_KEY_ROLE_CENTER);
	run_pictures(5);
	CHECK(state_now() == RECORDING && !v->shown_mute);
	sound_error = -EIO;
	int had = pictures;
	run_pictures(had + 5);
	CHECK(state_now() == RECORDING && pictures >= had + 5 && v->shown_mute);
	press(FW89_KEY_ROLE_CENTER);
	run_idle();
	CHECK(v->state == SAVED && v->notice == NOTICE_NONE && exists("data"));
	sound_error = 0;
	clean();

	/* A switch-off ends the sound, and the recording is saved then. */
	pictures = 0;
	press(FW89_KEY_ROLE_CENTER);
	run_pictures(5);
	sound_error = -ESHUTDOWN;
	run_idle();
	CHECK(v->state == SAVED && v->notice == NOTICE_NONE && exists("data"));
	sound_error = 0;
	clean();

	/* The card pulled out during a recording still ends it. */
	status.card = FW89_CARD_MOUNTED;
	pictures = 0;
	press(FW89_KEY_ROLE_CENTER);
	run_pictures(5);
	status.card = FW89_CARD_NONE;
	run_idle();
	CHECK(v->state == SAVED && v->notice == NOTICE_CARD_REMOVED);

	clean();
	test_call(v);
	test_photo(v);
	test_values(v);
	test_shape(v);

	fw89_app_camera.destroy(FAKE(fw89_app));
	if (!failures)
		puts("camera app: ok");
	return failures != 0;
}
