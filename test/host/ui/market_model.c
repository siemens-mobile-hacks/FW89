/* SPDX-License-Identifier: MIT */
/*
 * The Store on the host for test/ui/updates.walk: a server that answers at once and an update
 * engine that says what the walk wants. The phone has build 4e59af1. The app "model" has the
 * walk's commands:
 *   names on|off     whether the server names the builds
 *   offer WHAT       both, core, apps or none: what the found update changes; retired: and removes
 *                    two apps; space, memory or deferred: why only its firmware can be had;
 *                    newer: the apps need the newer firmware
 *   pending N|none   N apps of an approved update are left
 *   plan gone|there  the approved update's plan is at hand
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/system/catalog.h>
#include <fw89/system/fetch.h>
#include <fw89/system/release.h>

#include "ui/core.h"

#define SHA "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"

static bool named = true, plan = true, running;
static char what[16] = "both", phone[16] = "4e59af1";
static int left = -1;

/* --- The server ------------------------------------------------------------------------------- */

struct fetch {
	char path[URL_PATH_MAX];
};

static const char *const channel_list =
        "{\"schema\":1,\"channels\":{\"%s\":[\"stable\",\"testing\",\"one-offs\"]}%s}";
static const char *const release_names =
        ",\"releases\":{\"stable\":{\"5c1e9ab\":\"0.2.1\",\"4e59af1\":\"0.2.0\"},"
        "\"testing\":{\"89abcde\":\"2026-12-30-01\",\"0123456\":\"2027-01-01-03\",\"4e59af1\":\"2026-12-31-01\"}}";

static void build(char *out, size_t len, const char *platform, const char *commit,
        const char *release, const char *file, const char *more) {
	size_t n = strlen(out);
	snprintf(out + n, len - n,
	        "%s{\"name\":\"FW89\",\"version\":\"%s\",\"description\":\"\",\"build\":\"%s\","
	        "\"models\":"
	        "[\"%s\"],\"size\":3565158,\"sha256\":\"" SHA "\",\"url\":\"/files/" SHA
	        ".upd89\",\"%s\":\"%s\"%s}",
	        out[n - 1] == '[' ? "" : ",", commit, platform, fw89_device_model(),
	        file ? "filename" : "release", file ? file : release, more);
}

static char *answer(const char *path) {
	static const char apps[] =
	        ",\"apps\":{\"name\":\"fw89-apps\",\"version\":\"1.0\",\"title\":\"FW89 apps\","
	        "\"size\":5138022,\"sha256\":\"" SHA "\",\"url\":\"/files/" SHA ".pkg89\"}";
	char *out = calloc(1, 8192);
	if (!out)
		abort();
	char p[32] = "";
	sscanf(path, "/v1/%31[^/]/", p);
	if (strstr(path, "/channels.json"))
		snprintf(out, 8192, channel_list, fw89_device_model(), named ? release_names : "");
	else if (strstr(path, "/release.json"))
		strcpy(out, "{}");
	else {
		strcpy(out, "{\"schema\":1,\"updates\":[");
		if (strstr(path, "/one-offs"))
			build(out, 8192, p, "7777777", NULL, "headset.upd89", "");
		else if (strstr(path, "/stable/")) {
			build(out, 8192, p, "5c1e9ab", "0.2.1", NULL, apps);
			build(out, 8192, p, "4e59af1", "0.2.0", NULL, apps);
			build(out, 8192, p, "23cb94b", "0.1.0", NULL, "");
		} else {
			build(out, 8192, p, "0123456", "2027-01-01-03", NULL, apps);
			build(out, 8192, p, "4e59af1", "2026-12-31-01", NULL, apps);
			build(out, 8192, p, "89abcde", "2026-12-30-01", NULL, "");
		}
		strcat(out, "]}");
	}
	return out;
}

fetch *fetch_stream(const struct url *u, int prio, int *err, const struct fetch_sink *sink) {
	(void)prio;
	(void)sink;
	struct fetch *f = calloc(1, sizeof(*f));
	if (!f)
		abort();
	*err = 0;
	snprintf(f->path, sizeof(f->path), "%s", u->path);
	return f;
}
fetch *fetch_start(const struct url *u, int prio, int *err) {
	return fetch_stream(u, prio, err, NULL);
}
fetch *fetch_transform(
        const struct url *u, int prio, int *err, int (*transform)(struct fetch_result *)) {
	(void)transform;
	return fetch_stream(u, prio, err, NULL);
}
fetch *fetch_upload_logs(const struct url *u, int prio, int *err, const char *description) {
	(void)description;
	return fetch_stream(u, prio, err, NULL);
}
void fetch_watch(fetch *f, void (*post)(int), int signal) {
	(void)f;
	post(signal);
}
void fetch_get(fetch *f, struct fetch_progress *out) {
	(void)f;
	*out = (struct fetch_progress){.state = FETCH_RECEIVING, .finished = true};
}
void fetch_cancel(fetch *f) {
	(void)f;
}
void fetch_drop(fetch *f) {
	free(f);
}
int fetch_finish(fetch *f, struct fetch_result *res) {
	*res = (struct fetch_result){.status = 200, .body = answer(f->path)};
	res->len = strlen(res->body);
	free(f);
	return 0;
}

/* --- The phone -------------------------------------------------------------------------------- */

const char *__wrap_fw89_build_commit(void);
const char *__wrap_fw89_build_commit(void) {
	return phone;
}
bool __wrap_fw89_store_running(void);
bool __wrap_fw89_store_running(void) {
	return running;
}
const char *__wrap_fw89_release_running(void);
const char *__wrap_fw89_release_running(void) {
	return running ? "2027-01-01-03 · 0123456" : NULL;
}
bool __wrap_fw89_release_enabled(void);
bool __wrap_fw89_release_enabled(void) {
	return true;
}
bool __wrap_fw89_release_pending(char digest[65], char channel[8], unsigned *mode);
bool __wrap_fw89_release_pending(char digest[65], char channel[8], unsigned *mode) {
	if (left < 0)
		return false;
	strcpy(digest, SHA);
	strcpy(channel, "testing");
	*mode = FW89_UPDATE_SYSTEM;
	return true;
}
int __wrap_fw89_release_cached(char **body, size_t *len);
int __wrap_fw89_release_cached(char **body, size_t *len) {
	*body = plan ? strdup("{}") : NULL;
	*len = 2;
	return plan ? 0 : -ENOENT;
}
int __wrap_fw89_release_cancel(void);
int __wrap_fw89_release_cancel(void) {
	left = -1;
	return 0;
}
static char release[1];
int __wrap_fw89_release_open(struct fw89_release **out, char *body, size_t len,
        const struct url *endpoint, const char *platform, const char *channel, const char *commit);
int __wrap_fw89_release_open(struct fw89_release **out, char *body, size_t len,
        const struct url *endpoint, const char *platform, const char *channel, const char *commit) {
	(void)len;
	(void)endpoint;
	(void)platform;
	(void)channel;
	(void)commit;
	free(body);
	*out = (struct fw89_release *)release;
	return 0;
}
void __wrap_fw89_release_free(struct fw89_release *u);
void __wrap_fw89_release_free(struct fw89_release *u) {
	(void)u;
}
const char *__wrap_fw89_release_commit(const struct fw89_release *u);
const char *__wrap_fw89_release_commit(const struct fw89_release *u) {
	(void)u;
	return "0123456";
}
int __wrap_fw89_release_check(struct fw89_release *u, unsigned mode, struct fw89_offer *o);
int __wrap_fw89_release_check(struct fw89_release *u, unsigned mode, struct fw89_offer *o) {
	(void)u;
	if (left >= 0) {
		*o = (struct fw89_offer){.bytes = 900000,
		        .changes = (unsigned)left,
		        .apps = (unsigned)left,
		        .resume = true,
		        .commit = "0123456"};
		return 0;
	}
	if (mode != FW89_UPDATE_CORE && !strcmp(what, "space"))
		return -ENOSPC;
	if (mode != FW89_UPDATE_CORE && !strcmp(what, "memory"))
		return -ENOMEM;
	if (mode != FW89_UPDATE_CORE && !strcmp(what, "deferred"))
		return -EPROTO;
	if (mode == FW89_UPDATE_APPS && !strcmp(what, "newer"))
		return -ENOSYS;
	if (!strcmp(what, "older"))
		return -ESTALE;
	bool core = mode != FW89_UPDATE_APPS && strcmp(what, "apps") && strcmp(what, "none");
	bool some = mode != FW89_UPDATE_CORE && strcmp(what, "core") && strcmp(what, "none");
	*o = (struct fw89_offer){.core_bytes = core ? 3460300 : 0,
	        .changes = some ? 5 : 0,
	        .apps = some ? 3 : 0,
	        .commit = "0123456"};
	o->bytes = o->core_bytes + (some ? 1887436 : 0);
	if (some && !strcmp(what, "retired"))
		strcpy(o->removed, "date_calc, countdown");
	return 0;
}

int __wrap_fw89_store_run(fw89_screen *s, int kind, const char *arg,
        void (*done)(fw89_screen *s, int ret, const char *why));
int __wrap_fw89_store_run(fw89_screen *s, int kind, const char *arg,
        void (*done)(fw89_screen *s, int ret, const char *why)) {
	(void)s;
	(void)kind;
	(void)arg;
	(void)done;
	return 0;
}

static int command(fw89_app *app, int argc, char *argv[]) {
	(void)app;
	if (argc != 2)
		return -1;
	if (!strcmp(argv[0], "names"))
		named = !strcmp(argv[1], "on");
	else if (!strcmp(argv[0], "offer"))
		snprintf(what, sizeof(what), "%s", argv[1]);
	else if (!strcmp(argv[0], "pending"))
		left = strcmp(argv[1], "none") ? atoi(argv[1]) : -1;
	else if (!strcmp(argv[0], "phone"))
		snprintf(phone, sizeof(phone), "%s", argv[1]);
	else if (!strcmp(argv[0], "running"))
		running = !strcmp(argv[1], "yes");
	else if (!strcmp(argv[0], "plan"))
		plan = !strcmp(argv[1], "there");
	else
		return -1;
	return 0;
}

static void home_build(fw89_screen *s) {
	fw89_screen_set_title(s, "model");
}

static int create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "home", .build = home_build};
	fw89_app_set_keep_running(app, true);
	return fw89_screen_push(app, &def, NULL) ? 0 : -ENOMEM;
}

const struct fw89_app_definition fw89_app_model = {
        .id = "model", .name = "apps.name", .create = create, .console_command = command};
