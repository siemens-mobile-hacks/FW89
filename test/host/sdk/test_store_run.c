/* SPDX-License-Identifier: MIT */
/*
 * Who hears how a store job ended, after its progress was hidden or its screen closed. store.c is
 * included: a host build starts no job, so the test fills in the one that runs.
 */
#undef NDEBUG
#include <assert.h>

#include "../../../sdk/src/store.c"

static const int screens[3];
#define HOME     ((fw89_screen *)&screens[0])
#define CHANNELS ((fw89_screen *)&screens[1])
#define FOUND    ((fw89_screen *)&screens[2])

static fw89_screen *told;
static unsigned toasts, errors, progress, closed;

const char *fw89_tr(const char *key) {
	return key;
}
void fw89_toast_show(const char *text, uint16_t icon) {
	(void)icon;
	toasts += !strcmp(text, "market.cancelled");
}
void fw89_error_show(const char *text) {
	(void)text;
	errors++;
}
void fw89_progress_dialog_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancelled)(fw89_screen *)) {
	(void)s, (void)icon, (void)title, (void)cancelled;
}
void fw89_progress_update(fw89_screen *s, const char *item, const char *counts, unsigned percent,
        const char *bytes) {
	(void)s, (void)item, (void)counts, (void)percent, (void)bytes;
	progress++;
}
void fw89_progress_dialog_close(fw89_screen *s) {
	(void)s;
	closed++;
}
int fw89_timer_start_repeating(fw89_app *app, uint32_t ms, void (*fn)(void *), void *ctx) {
	(void)app, (void)ms, (void)fn, (void)ctx;
	return 1;
}
void fw89_timer_stop(int timer) {
	(void)timer;
}
fw89_app *fw89_screen_app(fw89_screen *s) {
	(void)s;
	return NULL;
}
const struct fw89_app_definition *fw89_app_get_definition(fw89_app *app) {
	(void)app;
	return NULL;
}
const char *fw89_path_file_name(const char *path) {
	return path;
}
void module_say(char *why, size_t len, const char *key, const char *name, long n,
        const char *detail) {
	(void)why, (void)len, (void)key, (void)name, (void)n, (void)detail;
}
int fw89_release_cancel(void) {
	return 0;
}

static void done(fw89_screen *s, int ret, const char *why) {
	(void)why;
	assert(ret == -EIO); /* what a job that was never there gives */
	told = s;
}

static void start(int kind, bool stage, fw89_screen *s) {
	assert(!g_run.poll);
	told = NULL;
	toasts = errors = progress = closed = 0;
	atomic_store(&g_stop, false);
	g_run.s = s;
	g_run.poll = 1;
	g_run.kind = kind;
	g_run.stage = stage;
	g_run.given_up = g_run.hidden = false;
	g_run.done = done;
}

int main(void) {
	/* An update is handed down when its screen closes, and never touches what the next one shows. */
	start(FW89_STORE_JOB_UPDATE, true, FOUND);
	sdk_store_progress_hidden(FOUND);
	sdk_store_screen_closed(FOUND, CHANNELS);
	sdk_store_screen_closed(FOUND, HOME); /* not its screen any more */
	sdk_store_screen_closed(CHANNELS, HOME);
	assert(!atomic_load(&g_stop));
	run_poll(NULL);
	assert(told == HOME && !closed && !toasts && !errors && !g_run.poll);

	/* The app's last screen gives up one whose firmware goes with it, and stops the job. */
	start(FW89_STORE_JOB_UPDATE, true, FOUND);
	sdk_store_screen_closed(FOUND, HOME);
	sdk_store_screen_closed(HOME, NULL);
	assert(atomic_load(&g_stop));
	run_poll(NULL);
	assert(!told && toasts == 1 && !errors && !g_run.poll);

	/* Apps alone need nobody: they are updated, and a message says so. */
	start(FW89_STORE_JOB_UPDATE, false, HOME);
	sdk_store_screen_closed(HOME, NULL);
	assert(!atomic_load(&g_stop));
	run_poll(NULL);
	assert(!told && !toasts && errors == 1);

	/* Update all goes on with the next app after Hide. */
	start(JOB_APP_UPDATE, false, HOME);
	sdk_store_progress_hidden(CHANNELS); /* another screen's */
	assert(!g_run.hidden);
	sdk_store_progress_hidden(HOME);
	run_poll(NULL);
	assert(told == HOME && !closed);
	start(JOB_APP_UPDATE, false, CHANNELS);
	sdk_store_screen_closed(CHANNELS, HOME);
	run_poll(NULL);
	assert(!told && errors == 1);

	/* Cancelling an update ends with a relink, which says something else. */
	start(FW89_STORE_JOB_RELINK, false, HOME);
	sdk_store_progress_hidden(HOME);
	run_poll(NULL);
	assert(told == HOME && !closed && !errors);

	/* A single job that was hidden has only its message. */
	start(FW89_STORE_JOB_INSTALL, false, HOME);
	sdk_store_progress_hidden(HOME);
	run_poll(NULL);
	assert(!told && errors == 1);
	start(FW89_STORE_JOB_INSTALL, false, HOME);
	run_poll(NULL);
	assert(told == HOME && closed == 1 && !errors);

	/* The phone goes off: an update stops early. */
	atomic_store(&g_stop, false);
	sdk_store_going_off();
	assert(atomic_load(&g_stop));
	return 0;
}
