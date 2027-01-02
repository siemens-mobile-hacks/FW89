/* SPDX-License-Identifier: MIT */
/* The SDK's Java calls (fw89/java.h) on javad's bus endpoint and the buffers of java/java.h. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/input.h>
#include <fw89/system/java.h>
#include <fw89/settings.h>
#include <fw89/system/jars.h>
#include <fw89/system/store.h>
#include <fw89/ui.h>
#include <safefile/safefile.h>

#include "bus/bus.h"
#include "java/java.h"

#include "sdk_port.h"

#define TIMEOUT_MS 500

static int call(uint16_t type, const struct java_req *req, struct java_status *out) {
	struct bus *bus = sdk_port_bus();
	struct bus_msg reply;
	int n;

	if (!bus)
		return -ENOENT;
	n = bus_call(bus, BUS_EP_JAVA, type, req, req ? sizeof(*req) : 0, &reply, TIMEOUT_MS);
	if (n < 0)
		return n == -ETIMEDOUT ? -EBUSY : n;
	if (out) {
		memset(out, 0, sizeof(*out));
		if ((size_t)n >= sizeof(*out))
			memcpy(out, reply.data, sizeof(*out));
	}
	return reply.h.status;
}

#ifdef __NuttX__
static bool heap_there(void *ctx) {
	(void)ctx;
	return java_midp_heap_bytes() != 0;
}
#endif

/* An empty main class means a MIDlet suite (java/java.h). */
int fw89_java_start_program(const char *jar, const char *main_class) {
	struct java_req req;

	static_assert(FW89_JAVA_PATH_MAX == JAVA_PATH_MAX, "fw89/java.h follows java/java.h");
	if (!jar || !*jar || !main_class || strlen(main_class) > FW89_JAVA_MAIN_MAX)
		return -EINVAL;
	memset(&req, 0, sizeof(req));
	if (jar[0] == '/') {
		/* A jar anywhere: the path is longer than a bus message, javad takes it staged. */
		int ret = java_run_path_set(jar, &req);
		if (ret < 0)
			return ret;
	} else {
		if (strlen(jar) > FW89_JAVA_NAME_MAX || strchr(jar, '/'))
			return -EINVAL;
		strcpy(req.path, jar);
	}
	strcpy(req.main, main_class);
	int32_t language = 0, h24 = 1;
	(void)fw89_system_setting_get(FW89_SYSTEM_SETTING_LANGUAGE, &language);
	(void)fw89_system_setting_get(FW89_SYSTEM_SETTING_CLOCK_24H, &h24);
	java_locale_set((struct java_locale){
	        .russian = language != 0, .h12 = !h24, .russian_input = sdk_ui_russian_input(),
	        .browser = fw89_store_has("agave")});
#ifdef __NuttX__
	if (!java_midp_heap_bytes())
		sdk_store_make_room("j2me", heap_there, NULL);
#endif
	int ret = call(JAVA_REQ_RUN, &req, NULL);
	if (req.path[0] == '/')
		java_run_path_clear(req.path);
	return ret;
}

int fw89_java_start_midlet(const char *jar) {
	return fw89_java_start_program(jar, "");
}

int fw89_java_stop(void) {
	return call(JAVA_REQ_STOP, NULL, NULL);
}

int fw89_java_get_status(struct fw89_java_status *out) {
	struct java_status st;
	int ret = call(JAVA_REQ_STATUS, NULL, &st);

	static_assert((int)FW89_JAVA_STUCK == (int)JAVA_STUCK, "fw89/java.h follows java/java.h");
	if (ret < 0)
		return ret;
	out->state = st.state;
	out->code = st.code;
	out->ms = st.ms;
	return 0;
}

int fw89_java_read_output(char *buf, size_t len) {
	return (int)java_output_read(buf, len);
}

bool fw89_java_take_link(char *url, size_t len) {
	return java_link_take(url, len);
}

int fw89_java_send_key(const struct fw89_key *key) {
	struct bus *bus = sdk_port_bus();
	struct java_key k;

	if (!bus || !key)
		return -ENOENT;
	static_assert(FW89_KEY_PRESS == 1 && FW89_KEY_RELEASE == 2 && FW89_KEY_REPEAT == 3 &&
	        FW89_KEY_LONG_PRESS == 4, "java/java.h's event types follow enum fw89_key_type");
	memset(&k, 0, sizeof(k));
	/* The event's type is the MIDP launcher's (java/java.h): a long press is the phone's
	 * gesture, not a fourth kind of key event. */
	k.type = key->type == FW89_KEY_LONG_PRESS ? 0 : key->type;
	k.game = (uint8_t)fw89_key_game_action(key);
	/* 0-9, 100 for *, 101 for # (java/java.h); 255 when the key is none of them. */
	k.digit = key->code >= FW89_KEY_CODE_0 && key->code <= FW89_KEY_CODE_9 ?
	        (uint8_t)(key->code - FW89_KEY_CODE_0) : key->code == FW89_KEY_CODE_STAR ? 100 :
	        key->code == FW89_KEY_CODE_HASH ? 101 : 255;
	k.role = key->role;
	k.code = key->code;
	return bus_send(bus, BUS_EP_JAVA, JAVA_REQ_KEY, &k, sizeof(k));
}

int fw89_java_set_visible(bool shown) {
	struct bus *bus = sdk_port_bus();
	struct java_shown s = {.shown = shown};

	if (!bus)
		return -ENOENT;
	return bus_send(bus, BUS_EP_JAVA, JAVA_REQ_SHOWN, &s, sizeof(s));
}

void sdk_java_front(bool front) {
	struct bus *bus = sdk_port_bus();
	struct java_shown s = {.shown = front};

	if (bus)
		bus_send(bus, BUS_EP_JAVA, JAVA_REQ_FRONT, &s, sizeof(s));
}

int fw89_java_has_frame(int *w, int *h) {
	return java_frame_size(w, h);
}

static const struct sdk_frame_src frame_src = {
        .hold = java_frame_hold, .release = java_frame_release, .close = java_frame_close};

fw89_element fw89_panel_add_java_frame(fw89_screen *s, fw89_element parent, unsigned flags) {
	int w, h;
	const uint32_t *px = java_frame_open(&w, &h);
	if (!px)
		return -1;
	return sdk_ui_frame(s, parent, flags, px, w, h, &frame_src);
}

void sdk_java_event(uint16_t type) {
	if (type == JAVA_EVT_FRAME)
		java_frame_announced();
}

int fw89_java_show_new_frame(fw89_screen *s, fw89_element el) {
	int area[4];
	int ret = java_frame_take(area);
	if (ret <= 0 || area[2] <= 0)
		return ret;
	/* A window change marks the whole frame, including the old borders. */
	sdk_ui_frame_refresh(s, el, area[0], area[1], area[2], area[3]);
	return ret;
}

/* The words of enum fw89_java_scale in the options file, as fw89.midp.Centre reads them. */
static const char *const scale_names[] = {"fit", "smooth", "integer", "fill", "off"};

/* A scale= value up to its line's end; anything else is FW89_JAVA_SCALE_FIT, as in Centre. */
static uint8_t scale_parse(const char *v) {
	size_t n = strcspn(v, "\r\n");
	for (unsigned i = 0; i < sizeof(scale_names) / sizeof(scale_names[0]); i++)
		if (strlen(scale_names[i]) == n && !strncmp(v, scale_names[i], n))
			return (uint8_t)i;
	return FW89_JAVA_SCALE_FIT;
}

/* The suite's options file: JAVA_OPTIONS_DIR and the jar's file name without ".jar", as vm.c
   names its record stores' directory. */
static int options_path(const char *jar, char *path, size_t len) {
	if (!jar)
		return -EINVAL;
	const char *base = strrchr(jar, '/') ? strrchr(jar, '/') + 1 : jar;
	size_t n = java_suite_len(base);
	if (n == 0 || n > FW89_JAVA_NAME_MAX || memchr(base, '\n', n))
		return -EINVAL;
	snprintf(path, len, "%s/%.*s", JAVA_OPTIONS_DIR, (int)n, base);
	return 0;
}

/* A complete options file has its size line and ends with a newline. */
static bool options_valid(const char *tmp, void *ctx) {
	char text[96];
	(void)ctx;
	FILE *f = fopen(tmp, "r");
	size_t n = f ? fread(text, 1, sizeof(text) - 1, f) : 0;
	if (f)
		fclose(f);
	text[n] = 0;
	return n > 0 && text[n - 1] == '\n' && strstr(text, "size=") != NULL;
}

int fw89_java_get_options(const char *jar, struct fw89_java_options *out) {
	char path[sizeof(JAVA_OPTIONS_DIR) + FW89_JAVA_NAME_MAX + 2];
	int ret = options_path(jar, path, sizeof(path));
	if (ret != 0 || !out)
		return -EINVAL;
	out->centre = FW89_JAVA_CENTRE_AUTO;
	bool holds = fw89_theme_size(FW89_SIZE_SCREEN_W) >= 132 && fw89_theme_size(FW89_SIZE_SCREEN_H) >= 176;
	out->w = holds ? 132 : 128;
	out->h = holds ? 176 : 128;
	out->scale = FW89_JAVA_SCALE_FIT;
	out->platform = FW89_JAVA_PLATFORM_AUTO;
	(void)safefile_recover(path, options_valid, NULL);
	FILE *f = fopen(path, "r");
	char line[64];
	while (f && fgets(line, sizeof(line), f)) {
		unsigned w, h;
		if (strncmp(line, "centre=on", 9) == 0)
			out->centre = FW89_JAVA_CENTRE_ON;
		else if (strncmp(line, "centre=off", 10) == 0)
			out->centre = FW89_JAVA_CENTRE_OFF;
		else if (strncmp(line, "scale=", 6) == 0)
			out->scale = scale_parse(line + 6);
		else if (strncmp(line, "platform=fw89", 13) == 0)
			out->platform = FW89_JAVA_PLATFORM_FW89;
		else if (strncmp(line, "platform=siemens", 16) == 0)
			out->platform = FW89_JAVA_PLATFORM_SIEMENS;
		else if (sscanf(line, "size=%ux%u", &w, &h) == 2 && w > 0 && h > 0 && w <= 0xffff &&
		         h <= 0xffff) {
			out->w = (uint16_t)w;
			out->h = (uint16_t)h;
		}
	}
	if (f)
		fclose(f);
	return 0;
}

int fw89_java_background_get(const char *jar) {
	char path[sizeof(JAVA_OPTIONS_DIR) + FW89_JAVA_NAME_MAX + 2], line[64];
	if (options_path(jar, path, sizeof(path)))
		return FW89_JAVA_RUN;
	FILE *f = fopen(path, "r");
	int mode = FW89_JAVA_RUN;
	while (f && fgets(line, sizeof(line), f)) {
		if (!strcmp(line, "background=pause\n"))
			mode = FW89_JAVA_PAUSE;
		if (!strcmp(line, "background=delay\n"))
			mode = FW89_JAVA_DELAY;
	}
	if (f)
		fclose(f);
	return mode;
}
static int save_options(const char *jar, const struct fw89_java_options *o, int mode) {
	char path[sizeof(JAVA_OPTIONS_DIR) + FW89_JAVA_NAME_MAX + 2];
	int ret = options_path(jar, path, sizeof(path));
	if (ret != 0 || !o || o->centre > FW89_JAVA_CENTRE_OFF || o->w == 0 || o->h == 0 ||
	        o->scale > FW89_JAVA_SCALE_OFF || o->platform > FW89_JAVA_PLATFORM_SIEMENS)
		return -EINVAL;
	static const char *const names[] = {"auto", "on", "off"};
	static const char *const platforms[] = {"auto", "fw89", "siemens"};
	char text[96];
	int n = snprintf(text, sizeof(text), "centre=%s\nscale=%s\nsize=%ux%u\nplatform=%s\n%s",
	        names[o->centre], scale_names[o->scale], (unsigned)o->w, (unsigned)o->h,
	        platforms[o->platform],
	        mode == FW89_JAVA_PAUSE   ? "background=pause\n"
	        : mode == FW89_JAVA_DELAY ? "background=delay\n"
	                                  : "");
	safefile_mkdirs(JAVA_OPTIONS_DIR);
	return safefile_replace(path, text, (size_t)n);
}

int fw89_java_set_options(const char *jar, const struct fw89_java_options *o) {
	return save_options(jar, o, fw89_java_background_get(jar));
}
int fw89_java_background_set(const char *jar, int mode) {
	struct fw89_java_options o;
	if (mode < 0 || mode > FW89_JAVA_PAUSE || fw89_java_get_options(jar, &o))
		return -EINVAL;
	return save_options(jar, &o, mode);
}
int java_data_path(const char *path, unsigned i, char *out, size_t len) {
	const char *file = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	int n = (int)java_suite_len(file);
	/* midp_set_suite() still uses the folder of an ending in capitals ("GAME.JAR"). */
	bool old = file[n] && strcmp(file + n, ".jar") != 0;
	if (n == 0 || file[0] == '.') /* "..jar" would name the folder of all programs' data */
		return -ENOENT;
	if (i == 0)
		snprintf(out, len, "%s/%.*s", JAVA_RMS_DIR, n, file);
	else if (i == 1)
		snprintf(out, len, "%s/%.*s", JAVA_OPTIONS_DIR, n, file);
	else if (i == 2)
		snprintf(out, len, "%s/%.*s.tmp", JAVA_OPTIONS_DIR, n, file); /* safefile's */
	else if (i == 3 && old)
		snprintf(out, len, "%s/%s", JAVA_RMS_DIR, file);
	else
		return -ENOENT;
	return 0;
}

bool java_running(char *path, size_t len) {
	return java_run_jar_get(path, len);
}

void java_close(void) {
	sdk_ui_close_module("j2me");
}

int java_end(const char *path) {
	char runs[JAVA_PATH_MAX + 1];
	for (unsigned ms = 0; java_running(runs, sizeof(runs)) && !strcasecmp(runs, path); ms += 50) {
		if (ms >= 5000 || fw89_java_stop() == -ETIMEDOUT)
			return -ETIMEDOUT;
		usleep(50 * 1000);
	}
	return 0;
}
