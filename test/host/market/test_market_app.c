/* SPDX-License-Identifier: MIT */
/*
 * The Store's transfers (apps/market/market.c, included, over the real sdk/src/download.c): keys
 * under a transfer's progress, a second transfer, cancelling, why one failed, and its list while a
 * store job runs. The fetches end when the test says so.
 *
 *   test_market_app
 */
#include <assert.h>
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include <fw89/system/ui.h>
#include "sdk_stand_in.h"

#include <fw89/fs.h>
#include <sys/stat.h>
#undef FW89_FOLDER_CARD
#undef FW89_FOLDER_PHONE
#define FW89_FOLDER_CARD  "card"
#define FW89_FOLDER_PHONE "data"

static bool progress_open, card_there = true;
static char progress_line[64];
static void (*progress_cancelled)(fw89_screen *s);
void fw89_progress_dialog_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancelled)(fw89_screen *s)) {
	(void)s;
	(void)icon;
	(void)title;
	progress_open = true;
	progress_cancelled = cancelled;
}
void fw89_progress_update(
        fw89_screen *s, const char *item, const char *counts, unsigned percent, const char *bytes) {
	(void)s;
	(void)item;
	(void)percent;
	(void)bytes;
	snprintf(progress_line, sizeof(progress_line), "%s", counts);
}
void fw89_progress_dialog_close(fw89_screen *s) {
	(void)s;
	progress_open = false;
}

static fw89_app *closed;
void fw89_app_close(fw89_app *app) {
	closed = app;
}

static struct fw89_dialog asked;
static char asked_text[800];
void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d) {
	(void)s;
	asked = *d;
	snprintf(asked_text, sizeof(asked_text), "%s", d->text ? d->text : "");
}

void fw89_status_get(struct fw89_status *out) {
	memset(out, 0, sizeof(*out));
	out->card = card_there ? FW89_CARD_MOUNTED : FW89_CARD_NONE;
}
bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	(void)dir;
	(void)unit;
	*avail = *total = 1 << 20;
	return true;
}

#include "../../../sdk/src/download.c"
#undef start
#define start  market_start
#define begin  market_begin
#define active market_active
#include "../../../apps/market/market.c"

/* --- The fetch client ------------------------------------------------------------------------- */

struct fetch {
	struct fetch_sink sink;
	struct fetch_progress p;
	struct fetch_result res;
};
static fetch *last;
static unsigned fetches;

fetch *fetch_stream(const struct url *u, int prio, int *err, const struct fetch_sink *sink) {
	(void)u;
	(void)prio;
	*err = 0;
	last = calloc(1, sizeof(*last));
	if (!last)
		abort();
	if (sink)
		last->sink = *sink;
	fetches++;
	return last;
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
	assert(f && signal > 0);
	post(signal);
}
void fetch_get(fetch *f, struct fetch_progress *out) {
	*out = f->p;
}
void fetch_drop(fetch *f) {
	if (f->sink.discard)
		f->sink.discard(f->sink.ctx);
	free(f);
}
int fetch_finish(fetch *f, struct fetch_result *res) {
	*res = f->res;
	free(f);
	return res->err;
}

static void ends(int err, const char *data) {
	last->res.err = err;
	last->res.status = 200;
	if (data && !err) {
		CHECK(!last->sink.write(last->sink.ctx, data, strlen(data)));
		last->res.len = strlen(data);
	}
	last->p.finished = true;
	last_error[0] = 0;
	fire_timers();
}

/* --- What else the Store asks for ------------------------------------------------------------- */

static bool job;
static unsigned relinks;
static const char *versions[2];
static int npackages = 1, asks;
bool fw89_store_running(void) {
	return job;
}
int fw89_store_packages(struct fw89_store_package **out) {
	asks++;
	if (out)
		*out = NULL;
	if (job || !npackages)
		return 0;
	if (out) {
		*out = calloc((size_t)npackages, sizeof(**out));
		if (!*out)
			abort();
		for (int i = 0; i < npackages; i++) {
			snprintf((*out)[i].name, sizeof((*out)[i].name), "local%d", i);
			if (versions[i])
				strcpy((*out)[i].version, versions[i]);
		}
	}
	return npackages;
}
static char ready_app[32];
int fw89_store_package(const char *name, struct fw89_store_package *out) {
	*out = (struct fw89_store_package){.kind = FW89_MODULE_UI, .state = FW89_STORE_READY};
	snprintf(out->name, sizeof(out->name), "%s", name);
	strcpy(out->app, ready_app);
	return 0;
}
bool fw89_store_available(void) {
	return true;
}
unsigned fw89_store_close_note(char *text, size_t len) {
	snprintf(text, len, "note");
	return 0;
}
int fw89_store_run(fw89_screen *s, int kind, const char *arg,
        void (*done)(fw89_screen *s, int ret, const char *why)) {
	(void)s;
	(void)arg;
	(void)done;
	relinks += kind == FW89_STORE_JOB_RELINK;
	return -EBUSY;
}
static unsigned installs;
static void (*installed_cb)(fw89_screen *, int, const char *);
int fw89_store_install_ram(fw89_screen *s, const struct fw89_download_buffer *ram,
        const char *title, bool upgrade, void (*done)(fw89_screen *, int, const char *)) {
	(void)s;
	(void)title;
	(void)upgrade;
	installed_cb = done;
	CHECK(ram->size == 3 && !memcmp(ram->data, "abc", 3));
	free(ram->data);
	installs++;
	return 0;
}
int fw89_store_install_temporary(fw89_screen *s, const char *path, bool upgrade,
        void (*done)(fw89_screen *, int, const char *)) {
	(void)s;
	(void)path;
	(void)upgrade;
	(void)done;
	return -EBUSY;
}
unsigned fw89_store_uninstall_text(const char *what, char *text, size_t len) {
	(void)what;
	snprintf(text, len, "text");
	return 0;
}
const char *fw89_store_titled(
        const char *title, const char *name, const char *said, char *buf, size_t len) {
	(void)title;
	(void)name;
	(void)said;
	(void)len;
	return buf;
}
static uint32_t uptime;
uint32_t fw89_uptime_ms(void) {
	return uptime;
}
void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "<%llu>", (unsigned long long)bytes);
}
void fw89_folder_display(char *buf, size_t len, const char *path) {
	snprintf(buf, len, "%s", path);
}
const char *fw89_device_model(void) {
	return "EL71";
}
const char *fw89_build_commit(void) {
	return "0000000";
}
int fw89_theme_size(enum fw89_size what) {
	return what == FW89_SIZE_SCREEN_W ? 240 : 10;
}
int fw89_text_part_width(enum fw89_text_style style, const char *text, size_t n) {
	(void)style;
	(void)text;
	return (int)n;
}
const char *fw89_language_current_code(void) {
	return "en";
}
unsigned fw89_sdk_version(void) {
	return 0;
}
static char launched[64];
int fw89_app_start_from_file(const char *path, const char *arg, char *why, size_t len) {
	(void)arg;
	(void)why;
	(void)len;
	snprintf(launched, sizeof(launched), "%s", path);
	return 0;
}
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return 0;
}
int fw89_app_start(const char *id, const char *arg) {
	(void)id;
	(void)arg;
	return 0;
}
void fw89_textview(fw89_screen *s, const char *text) {
	(void)s;
	(void)text;
}
void fw89_textview_gallery(fw89_screen *s, const struct fw89_gallery *gallery, bool reveal) {
	(void)s;
	(void)gallery;
	(void)reveal;
}
void fw89_title_tabs(fw89_screen *s, const char *left, const char *right, bool second) {
	(void)s;
	(void)left;
	(void)right;
	(void)second;
}
void fw89_screen_set_title_badge(fw89_screen *s, const char *text) {
	(void)s;
	(void)text;
}
void fw89_list_set_path_line(fw89_screen *s, const char *path) {
	(void)s;
	(void)path;
}
void fw89_list_set_focused_row(fw89_screen *s, unsigned index) {
	(void)s;
	(void)index;
}
void fw89_market_search(fw89_app *app, const struct fw89_editor_definition *def) {
	(void)app;
	(void)def;
}
fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	(void)app;
	(void)def;
	(void)ctx;
	return NULL;
}
static char saved_channel[8];
static bool settings_there, settings_fail;
int fw89_settings_open(const struct fw89_settings_definition *def, fw89_settings **out) {
	(void)def;
	*out = settings_there ? (fw89_settings *)saved_channel : NULL;
	return *out ? 0 : -1;
}
void fw89_settings_close(fw89_settings *st) {
	(void)st;
}
int fw89_settings_get_string(fw89_settings *st, uint16_t id, char *buf, size_t len) {
	(void)st;
	if (id == UPDATE_CHANNEL)
		snprintf(buf, len, "%s", saved_channel);
	return 0;
}
int fw89_settings_set_string(fw89_settings *st, uint16_t id, const char *value) {
	(void)st;
	if (settings_fail || id != UPDATE_CHANNEL)
		return -EIO;
	snprintf(saved_channel, sizeof(saved_channel), "%s", value);
	return 0;
}
int fw89_picture_open_from_memory(const void *data, size_t len,
        const struct fw89_picture_options *opts, struct fw89_picture **out) {
	(void)data;
	(void)len;
	(void)opts;
	(void)out;
	return -EINVAL;
}
void fw89_picture_close(struct fw89_picture *p) {
	(void)p;
}
int fw89_update_read(const char *path, struct fw89_update_info *info, const char **why) {
	(void)path;
	(void)info;
	*why = "";
	return -EIO;
}
static unsigned firmware_installs;
int fw89_update_read_ram(
        const struct fw89_download_buffer *ram, struct fw89_update_info *info, const char **why) {
	(void)why;
	CHECK(ram->size == 3 && !memcmp(ram->data, "abc", 3));
	*info = (struct fw89_update_info){.name = "FW89", .version = "test", .note = "Restart"};
	return 0;
}
int fw89_update_install(const char *path, const char **why) {
	(void)path;
	*why = "";
	return -EIO;
}
int fw89_update_install_ram(const struct fw89_download_buffer *ram, const char **why) {
	(void)why;
	firmware_installs++;
	free(ram->data);
	return 0;
}

/* The catalog: two apps, of which "local0" is installed. */
static struct catalog_item items[2];
int fw89_catalog_read(struct catalog *out, char *data, size_t len, const char *platform,
        const char *model, bool updates) {
	(void)data;
	(void)len;
	(void)platform;
	(void)model;
	(void)updates;
	*out = (struct catalog){.items = malloc(sizeof(items)), .count = 2, .total = 2};
	if (!out->items)
		abort();
	memcpy(out->items, items, sizeof(items));
	return 0;
}
static struct catalog_build names[] = {{"0000000", "0.2.0", false}, {"5c1e9ab", "0.3.0", false}};
static bool named;
int fw89_catalog_channels(struct catalog_channels *out, char *data, size_t len, const char *model) {
	(void)data;
	(void)len;
	(void)model;
	*out = (struct catalog_channels){.mask = CATALOG_STABLE | CATALOG_TESTING | CATALOG_ONE_OFF};
	if (named) {
		out->count = 2;
		out->builds = malloc(sizeof(names));
		if (!out->builds)
			abort();
		memcpy(out->builds, names, sizeof(names));
	}
	return 0;
}

/* The updates: what a check says in each mode, and what became of the approval. */
static struct fw89_offer offered;
static int check_ret[3], prepare_ret, run_ret, open_ret = -EIO;
static bool pending, cached, prepared_disk;
static unsigned cancels, runs, prepares;
static void (*update_done)(fw89_screen *, int, const char *);
static const char *pending_channel = "testing";
int fw89_release_open(struct fw89_release **out, char *json, size_t len, const struct url *endpoint,
        const char *platform, const char *channel, const char *commit) {
	(void)len;
	(void)endpoint;
	(void)platform;
	(void)channel;
	(void)commit;
	free(json);
	*out = (struct fw89_release *)&offered;
	return open_ret;
}
const char *fw89_release_commit(const struct fw89_release *r) {
	(void)r;
	return "5c1e9ab";
}
int fw89_release_check(struct fw89_release *r, unsigned mode, struct fw89_offer *out) {
	(void)r;
	if (check_ret[mode])
		return check_ret[mode];
	*out = offered;
	if (mode == FW89_UPDATE_CORE)
		out->changes = out->apps = 0;
	if (mode == FW89_UPDATE_APPS)
		out->core_bytes = 0;
	return 0;
}
int fw89_release_prepare(struct fw89_release *r, bool disk, bool card, bool *on_card) {
	(void)r;
	(void)card;
	*on_card = false;
	prepared_disk = disk;
	prepares++;
	return prepare_ret;
}
const char *fw89_release_exports(const struct fw89_release *r) {
	(void)r;
	return "";
}
int fw89_release_load_exports(struct fw89_release *r, char *json, size_t len) {
	(void)r;
	(void)json;
	(void)len;
	return -EIO;
}
void fw89_release_free(struct fw89_release *r) {
	(void)r;
}
static char running[80];
int fw89_release_run(fw89_screen *s, struct fw89_release *update, const char *title,
        void (*done)(fw89_screen *, int, const char *)) {
	(void)s;
	(void)update;
	update_done = done;
	snprintf(running, sizeof(running), "%s", title);
	runs++;
	return run_ret;
}
const char *fw89_release_running(void) {
	return job && *running ? running : NULL;
}
int fw89_release_show(fw89_screen *s, void (*done)(fw89_screen *, int, const char *)) {
	(void)s;
	if (!fw89_release_running())
		return -ENOENT;
	update_done = done;
	progress_open = true;
	return 0;
}
bool fw89_release_enabled(void) {
	return true;
}
bool fw89_release_pending(char digest[65], char channel[8], unsigned *mode) {
	if (!pending)
		return false;
	strcpy(digest, "d");
	strcpy(channel, pending_channel);
	*mode = FW89_UPDATE_SYSTEM;
	return true;
}
int fw89_release_cached(char **body, size_t *len) {
	*body = NULL;
	*len = 0;
	return cached ? 0 : -ENOENT;
}
int fw89_release_cancel(void) {
	cancels++;
	pending = false;
	return 0;
}
void fw89_release_schedule(void) {
}

/* --- The tests -------------------------------------------------------------------------------- */

#define SHA "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"

static struct market *m;

static void press(enum fw89_key_role role) {
	the_app.top->def->key(the_app.top, &(struct fw89_key){.type = FW89_KEY_PRESS, .role = role});
}

static void open_store(void) {
	CHECK(!fw89_app_market.create(&the_app));
	m = fw89_app_data(&the_app);
	the_app.top->def->row_chosen(the_app.top, 0);
	ends(0, NULL);
}

static void open_details(void) {
	open_store();
	CHECK(the_app.top == m->list && m->count == 1);
	m->list->def->row_chosen(m->list, 0);
	CHECK(the_app.top == m->details);
}

static void close_store(void) {
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_market.destroy(&the_app);
	for (unsigned i = 0; i < sizeof(timers) / sizeof(timers[0]); i++)
		fw89_timer_stop((int)i + 1); /* the app manager stops a closed app's */
}

static void choose(int index) {
	press(FW89_KEY_ROLE_CENTER);
	CHECK(sheet_chosen);
	if (sheet_chosen)
		sheet_chosen(the_app.top, index);
}

static bool can_download(void) {
	void *d = fw89_download_begin_ram(false, 3, SHA);
	if (d)
		fw89_download_abort(d);
	return d != NULL;
}

static void test_catalog_navigation(void) {
	open_store();
	unsigned before = fetches;
	press(FW89_KEY_ROLE_RIGHT);
	m->list->def->row_chosen(m->list, 0);
	strcpy(m->local->app, "installed");
	choose(0);
	CHECK(!strcmp(launched, "/app/bin/installed"));
	fw89_screen_pop(m->details);
	struct market_page *original = m->pages;
	browse(m, m->list, 1, "find");
	ends(0, NULL);
	CHECK(m->cached == original && *m->query);
	press(FW89_KEY_ROLE_SOFT_RIGHT);
	CHECK(m->pages == original && !*m->query && m->installed && !m->request);
	fw89_screen_pop(m->list);
	home_select(m->home, 0);
	CHECK(m->pages == original && fetches == before + 1);
	press(FW89_KEY_ROLE_SOFT_LEFT);
	sheet_chosen(m->list, 1);
	CHECK(fetches == before + 2);
	ends(-EIO, NULL);
	CHECK(m->pages == original);
	close_store();
}

static void test_direct_firmware(void) {
	open_details();
	m->builds = true;
	asked.answered = NULL;
	choose(0);
	ends(0, "bad");
	CHECK(!firmware_installs && !strcmp(last_error, "market.verify"));
	choose(0);
	ends(0, "abc");
	CHECK(firmware_installs == 1 && !asked.answered && !m->pending_install);
	close_store();
}

/* Keys under the progress do nothing, and a second transfer can't take the first one's place. */
static void test_busy(void) {
	open_details();
	choose(0);
	CHECK(progress_open && m->request && !can_download());
	void *download = m->download;
	sheet_chosen = NULL;
	press(FW89_KEY_ROLE_CENTER);
	press(FW89_KEY_ROLE_SOFT_LEFT);
	press(FW89_KEY_ROLE_LEFT);
	CHECK(!sheet_chosen);
	unsigned before = fetches;
	last_error[0] = 0;
	transfer(m->details, INSTALL, 0);
	CHECK(!strcmp(last_error, "market.busy"));
	last_error[0] = 0;
	browse(m, m->details, 1, "");
	CHECK(!strcmp(last_error, "market.busy") && fetches == before);
	CHECK(m->download == download && m->action == INSTALL_RAM);
	asked.answered = NULL;
	installs = 0;
	ends(0, "abc");
	CHECK(!progress_open && !asked.answered && !m->request && !m->download);
	CHECK(installs == 1 && can_download());
	close_store();
}

/* The speed and the time left take the stage's place once they are known, and go when nothing
 * arrives. */
static void test_rate(void) {
	open_details();
	choose(0);
	last->p = (struct fetch_progress){.state = FETCH_RECEIVING, .total = 20000};
	for (int i = 0; i < 4; i++, uptime += 1000) {
		last->p.bytes += 1000;
		tick(m);
		CHECK(!strcmp(
		        progress_line, i < 2 ? "market.receiving" : "<1000>market.per_second, ~0:20"));
	}
	for (int i = 0; i < 9; i++, uptime += 1000)
		tick(m);
	CHECK(!strcmp(progress_line, "market.receiving"));
	progress_cancelled(the_app.top);
	close_store();
}

static void test_cancel(void) {
	open_details();
	for (int action = 0; action < 3; action++) {
		choose(action);
		CHECK(progress_open && m->request);
		progress_open = false;
		progress_cancelled(the_app.top);
		CHECK(!m->request && !m->download && can_download());
	}
	choose(0);
	CHECK(m->request);
	close_store(); /* in the middle */
	CHECK(can_download());
}

static void test_why(void) {
	open_details();
	choose(1);
	ends(-ECONNRESET, NULL);
	CHECK(!strcmp(last_error, "market.lost"));
	choose(1);
	ends(-EIO, NULL);
	CHECK(!strcmp(last_error, "market.failed"));
	choose(1);
	card_there = false;
	ends(-EIO, NULL);
	CHECK(!strcmp(last_error, "files.err_removed"));
	/* The file isn't on the card: the card isn't why. */
	choose(0);
	ends(-ECONNRESET, NULL);
	CHECK(!strcmp(last_error, "market.lost"));
	choose(1);
	ends(-ETIMEDOUT, NULL);
	CHECK(!strcmp(last_error, "market.timeout"));
	card_there = true;
	CHECK(can_download());
	close_store();
}

/* A job refuses to list the packages: what was listed stays until it has ended. */
static void test_job(void) {
	open_store();
	job = true;
	press(FW89_KEY_ROLE_RIGHT);
	CHECK(m->installed && m->count == 1 && !m->list->empty);
	npackages = 0;
	job = false;
	fire_timers();
	CHECK(!m->count && m->list->empty && !strcmp(empty_line, "market.no_apps"));
	npackages = 1;
	close_store();

	job = true; /* from the start: nothing is known, and it says so */
	open_store();
	press(FW89_KEY_ROLE_RIGHT);
	CHECK(m->list->empty && !strcmp(empty_line, "store.busy"));
	fire_timers();
	CHECK(!strcmp(empty_line, "store.busy"));
	job = false;
	fire_timers();
	CHECK(m->count == 1 && !m->list->empty && !m->job_wait);
	close_store();
}

static void test_update_all(void) {
	npackages = 2;
	items[1].file.name = "local1";
	versions[0] = "1.0";
	versions[1] = "0.9";
	open_store();
	press(FW89_KEY_ROLE_RIGHT);
	CHECK(m->upgrades == 1 && m->count == 2 && !strcmp(m->rows[0].remote->file.name, "local1"));
	versions[0] = "0.8";
	first_row(m->list);
	CHECK(m->upgrades == 2);
	press(FW89_KEY_ROLE_SOFT_LEFT);
	sheet_chosen(m->list, 2);
	CHECK(m->request && !strcmp(m->item->file.name, "local0"));
	ends(0, "abc");
	versions[0] = "1.0";
	installed_cb(m->list, 0, "ok");
	CHECK(m->request && !strcmp(m->item->file.name, "local1"));
	ends(0, "abc");
	versions[1] = "1.0";
	installed_cb(m->list, 0, "ok");
	CHECK(!m->upgrades && !m->request && the_app.top == m->list);
	close_store();
	npackages = 1;
	items[1].file.name = "remote";
	versions[0] = versions[1] = NULL;
}

static void test_completion(void) {
	open_details();
	m->bundle = true;
	installed(m->details, 0, "ok");
	CHECK(!closed && asked.answered && !strcmp(asked_text, "market.apps_updated"));
	asked.answered(m->details, false);
	CHECK(closed == &the_app);
	closed = NULL;
	updated(m->home, 0, "ok");
	CHECK(!closed && asked.answered && !strcmp(asked_text, "market.apps_updated"));
	asked.answered(m->home, false);
	CHECK(closed == &the_app);
	close_store();
}

/* Applications and Games are two views of one catalog, Installed too; a search has both. */
static void test_categories(void) {
	items[1].game = true;
	open_store();
	CHECK(!m->count && !strcmp(empty_text(m, false), "market.all_installed"));
	press(FW89_KEY_ROLE_RIGHT);
	CHECK(m->installed && m->count == 1);
	fw89_screen_pop(m->list);
	unsigned before = fetches;
	home_select(m->home, 1);
	CHECK(fetches == before && !m->installed && m->count == 1);
	CHECK(!strcmp(m->rows[0].remote->file.name, "remote"));
	press(FW89_KEY_ROLE_RIGHT);
	CHECK(m->installed && !m->count && !strcmp(empty_line, "market.no_games"));
	items[1].file.name = m->pages->catalog.items[1].file.name = "local1";
	npackages = 2;
	first_row(m->list);
	CHECK(m->count == 1 && !strcmp(m->rows[0].remote->file.name, "local1"));
	/* One the store doesn't list isn't shown. */
	m->pages->catalog.items[1].file.name = "gone";
	first_row(m->list);
	CHECK(!m->count);
	m->games = false;
	first_row(m->list);
	CHECK(m->count == 1 && !strcmp(m->rows[0].remote->file.name, "local0"));
	m->games = true;
	items[1].file.name = m->pages->catalog.items[1].file.name = "remote";
	npackages = 1;
	press(FW89_KEY_ROLE_LEFT);
	CHECK(!m->installed && m->count == 1);
	browse(m, m->list, 1, "find");
	ends(0, NULL);
	CHECK(m->count == 1);
	press(FW89_KEY_ROLE_SOFT_RIGHT);
	CHECK(m->games && m->count == 1);
	fw89_screen_pop(m->list);
	home_select(m->home, 0);
	CHECK(!m->count);
	/* The rest of the catalog comes when the view isn't full. */
	fw89_screen_pop(m->list);
	m->cached_next = 2;
	home_select(m->home, 1);
	CHECK(m->request && m->extending);
	close_store();
	items[1].game = false;
}

static void test_run_offer(void) {
	open_details();
	*launched = 0;
	strcpy(ready_app, "remote");
	installed(m->details, 0, "ok");
	CHECK(m->details && asked.answered && !strcmp(asked_text, "market.run_ask"));
	asked.answered(m->details, true);
	CHECK(the_app.top == m->list && !strcmp(launched, "/app/bin/remote"));
	*launched = 0;
	m->list->def->row_chosen(m->list, 0);
	installed(m->details, 0, "ok");
	asked.answered(m->details, false);
	CHECK(the_app.top == m->list && !*launched);
	/* A font or a dictionary has nothing to run. */
	*ready_app = 0;
	asked.answered = NULL;
	m->list->def->row_chosen(m->list, 0);
	installed(m->details, 0, "ok");
	CHECK(!asked.answered && the_app.top == m->list);
	close_store();
}

static char shown_row[1300];
static const char *row_text(unsigned n) {
	struct fw89_row row = {0};
	the_app.top->row(the_app.top, n, &row);
	snprintf(shown_row, sizeof(shown_row), "%s|%s|%s", row.label,
	        row.second_line ? row.second_line : "", row.value ? row.value : "");
	return shown_row;
}

static void select_row(unsigned n) {
	the_app.top->def->row_chosen(the_app.top, n);
}

static bool on(const char *id) {
	return the_app.top && !strcmp(the_app.top->def->id, id);
}

/* The Updates screen with nothing unfinished: the installed build is above. */
enum {
	CHECK_ROW = 1,
	CHANNEL_ROW,
	BUILDS_ROW
};

static void open_updates(void) {
	CHECK(!fw89_app_market.create(&the_app));
	m = fw89_app_data(&the_app);
	home_select(m->home, 3);
	CHECK(on("market-updates") && m->background == last);
	last->res.body = strdup("{}");
	ends(0, NULL);
	CHECK(!m->background);
}

static void open_found(void) {
	open_updates();
	open_ret = 0;
	offered = (struct fw89_offer){
	        .bytes = 900, .core_bytes = 600, .changes = 4, .apps = 3, .commit = "5c1e9ab"};
	select_row(CHECK_ROW);
	ends(0, NULL);
	CHECK(on("market-release") && the_app.top->rows == 4);
}

static void close_updates(void) {
	close_store();
	pending = cached = named = false;
	memset(check_ret, 0, sizeof(check_ret));
	prepare_ret = run_ret = 0;
	open_ret = -EIO;
	asked.answered = NULL;
}

static void test_found(void) {
	named = true;
	open_found();
	CHECK(!strcmp(row_text(0), "0.3.0 · 5c1e9ab\nmarket.have 0.2.0 · 0000000\nmarket.restart||"));
	CHECK(!strcmp(row_text(1), "market.install_now|market.to_download <900>|"));
	CHECK(!strcmp(row_text(2), "market.both||"));
	CHECK(!strcmp(row_text(3), "market.direct||"));
	select_row(3);
	CHECK(on("market-choice") && the_app.top->rows == 2);
	select_row(1);
	CHECK(on("market-release") && !strcmp(row_text(3), "market.first||"));
	select_row(2);
	CHECK(the_app.top->rows == 3);
	select_row(FW89_UPDATE_APPS);
	CHECK(on("market-release") && strstr(row_text(0), "market.closing"));
	/* A choice that can't be had leaves the one shown. */
	check_ret[FW89_UPDATE_SYSTEM] = -EPROTO;
	offered.core_bytes = 0;
	select_row(2);
	last_error[0] = 0;
	select_row(FW89_UPDATE_SYSTEM);
	CHECK(!strcmp(last_error, "market.incompatible") && m->shown_mode == FW89_UPDATE_APPS);
	prepares = runs = 0;
	select_row(1);
	CHECK(prepares == 1 && prepared_disk && runs == 1);
	/* It failed after its approval: the Updates screen has what is left. */
	pending = true;
	last_error[0] = 0;
	update_done(m->found, -EIO, "why");
	CHECK(on("market-updates") && !strcmp(last_error, "market.retrying") && *m->left.digest);
	close_updates();

	/* With one kind of change there is nothing to choose. */
	open_found();
	fw89_screen_pop(the_app.top);
	CHECK(!m->found && !m->release);
	offered.changes = 0;
	select_row(CHECK_ROW);
	ends(0, NULL);
	CHECK(the_app.top->rows == 3 && !strncmp(row_text(2), "market.direct", 13));
	CHECK(!strncmp(row_text(0), "5c1e9ab\nmarket.have 0000000", 27));
	/* A server without names is asked once. */
	unsigned before = fetches;
	fw89_screen_rebuild(the_app.top);
	CHECK(fetches == before && !m->background);
	close_updates();
}

static void test_no_space(void) {
	open_updates();
	open_ret = 0;
	offered = (struct fw89_offer){
	        .bytes = 900, .core_bytes = 600, .changes = 4, .apps = 3, .commit = "5c1e9ab"};
	check_ret[FW89_UPDATE_SYSTEM] = -ENOSPC;
	select_row(CHECK_ROW);
	ends(0, NULL);
	CHECK(on("market-release") && m->shown_mode == FW89_UPDATE_CORE);
	CHECK(strstr(row_text(0), "market.deferred_space") &&
	        strstr(row_text(2), "market.only_firmware"));
	check_ret[FW89_UPDATE_SYSTEM] = 0;
	select_row(2);
	select_row(FW89_UPDATE_SYSTEM);
	CHECK(m->shown_mode == FW89_UPDATE_SYSTEM && !strstr(row_text(0), "deferred"));
	select_row(3);
	select_row(1);
	prepare_ret = -ENOSPC;
	last_error[0] = 0;
	select_row(1);
	CHECK(on("market-release") && !strcmp(last_error, "market.no_stage") && m->release);
	select_row(3);
	select_row(0);
	prepare_ret = 0;
	select_row(1);
	CHECK(m->request && m->action == CORE && !prepared_disk);
	progress_cancelled(the_app.top);
	CHECK(!m->request && m->release && on("market-release"));
	/* Firmware too big for it is not offered without the apps. */
	fw89_screen_pop(the_app.top);
	check_ret[FW89_UPDATE_SYSTEM] = -ENOSPC;
	offered.core_bytes = 0;
	select_row(CHECK_ROW);
	last_error[0] = 0;
	ends(0, NULL);
	CHECK(on("market-updates") && !strcmp(last_error, "market.no_run"));
	close_updates();
}

static void test_unfinished(void) {
	pending = cached = named = true;
	open_ret = 0;
	offered = (struct fw89_offer){
	        .bytes = 300, .changes = 4, .apps = 3, .resume = true, .commit = "5c1e9ab"};
	open_updates();
	CHECK(the_app.top->rows == 4);
	CHECK(!strcmp(row_text(0), "0.3.0 · 5c1e9ab\nmarket.left 3||"));
	CHECK(!strncmp(row_text(1), "market.continue|", 16) &&
	        !strncmp(row_text(2), "market.cancel|", 14));
	CHECK(!strncmp(row_text(3), "market.all_builds|", 18));
	runs = 0;
	select_row(1);
	CHECK(runs == 1 && !prepared_disk && !strcmp(m->feed, "testing"));
	last_error[0] = 0;
	update_done(m->channels, -ENOSPC, "why");
	CHECK(!strcmp(last_error, "market.retry_space") && the_app.top->rows == 4);
	update_done(m->channels, -ENODEV, "why");
	CHECK(!strcmp(last_error, "market.retry_card"));
	/* While its job runs there is only its progress, and what is left once it ends. */
	select_row(1);
	job = true;
	fw89_screen_rebuild(the_app.top);
	CHECK(the_app.top->rows == 3 && !strcmp(row_text(0), "0.3.0 · 5c1e9ab||"));
	CHECK(!strncmp(row_text(1), "market.running|", 15));
	progress_open = false;
	select_row(1);
	CHECK(progress_open);
	job = false;
	offered.apps = 1;
	fire_timers();
	CHECK(the_app.top->rows == 4 && !m->job_end && strstr(row_text(0), "market.left 1"));
	cancels = relinks = 0;
	select_row(2);
	CHECK(asked.answered && !strcmp(asked.title, "market.cancel_ask"));
	asked.answered(the_app.top, false);
	CHECK(!cancels && pending);
	asked.answered(the_app.top, true);
	CHECK(cancels == 1 && relinks == 1 && the_app.top->rows == 4);
	CHECK(!strncmp(row_text(CHECK_ROW), "market.check|", 13));
	close_updates();

	/* Without its plan at hand it is fetched by its digest. */
	pending = true;
	open_updates();
	CHECK(the_app.top->rows == 3 && !strncmp(row_text(0), "market.continue|", 16));
	select_row(0);
	CHECK(m->request && m->action == PLAN);
	last_error[0] = 0;
	ends(-ENETUNREACH, NULL);
	CHECK(!strcmp(last_error, "market.no_net") && pending && on("market-updates"));
	/* Other firmware was installed since: the approval is void. */
	open_ret = 0;
	cached = true;
	check_ret[FW89_UPDATE_SYSTEM] = -ENODATA;
	cancels = relinks = 0;
	asked.answered = NULL;
	select_row(0);
	CHECK(cancels == 1 && !pending && asked.answered && !strcmp(asked_text, "market.outdated"));
	asked.answered(the_app.top, false);
	CHECK(relinks == 1 && the_app.top->rows == 4);
	CHECK(!strncmp(row_text(CHECK_ROW), "market.check|", 13));
	job = true;
	last_error[0] = 0;
	select_row(CHECK_ROW);
	CHECK(!strcmp(last_error, "market.busy") && !m->request);
	job = false;
	close_updates();
}

/* The firmware is there, its packages are downloaded ahead. */
static void staged(bool front) {
	open_found();
	select_row(3);
	select_row(1);
	m->front = front;
	select_row(1);
	runs = cancels = firmware_installs = 0;
	m->path[0] = 0;
	m->pending_install = true; /* firmware_received() */
	run_release(the_app.top);
	CHECK(runs == 1 && !strcmp(running, "5c1e9ab"));
}

static void test_staged(void) {
	staged(true);
	last_error[0] = 0;
	update_done(m->found, -EIO, "market.not_installed");
	CHECK(!strcmp(last_error, "market.not_installed") && cancels == 1 && !m->pending_install);
	CHECK(on("market-updates"));
	close_updates();
	/* The phone is used for something else: it asks before the restart. */
	staged(false);
	asked.answered = NULL;
	update_done(m->found, 0, "market.complete");
	CHECK(asked.answered && !strcmp(asked.title, "market.update_ready") && m->pending_install);
	asked.answered(the_app.top, false);
	CHECK(cancels == 1 && !m->pending_install && on("market-release"));
	close_updates();
	/* Closing the screen gives the update up. */
	staged(true);
	fw89_screen_pop(the_app.top);
	CHECK(cancels == 1 && !m->pending_install);
	close_updates();
}

static void test_offers(void) {
	named = true;
	open_found();
	offered.core_bytes = 0;
	fw89_screen_pop(the_app.top);
	select_row(CHECK_ROW);
	ends(0, NULL);
	CHECK(!strncmp(row_text(0), "market.app_count 3\nmarket.have 0.2.0", 36));
	fw89_screen_pop(the_app.top);
	check_ret[FW89_UPDATE_SYSTEM] = -ESTALE;
	select_row(CHECK_ROW);
	last_error[0] = 0;
	ends(0, NULL);
	CHECK(on("market-updates") && !strcmp(last_error, "market.newer"));
	close_updates();
	/* A build of the other channel may be the newer one. */
	named = true;
	open_found();
	CHECK(!other_channel(m) && !strstr(row_text(0), "other_channel"));
	for (unsigned i = 0; i < m->known.count; i++)
		((struct catalog_build *)m->known.builds)[i].testing = true;
	CHECK(other_channel(m) && strstr(row_text(0), "market.other_channel"));
	close_updates();
}

static void test_channel(void) {
	settings_there = true;
	open_updates();
	CHECK(!strcmp(row_text(CHANNEL_ROW), "market.channel|market.stable|"));
	select_row(CHANNEL_ROW);
	select_row(TESTING);
	CHECK(on("market-updates") && !strcmp(row_text(CHANNEL_ROW), "market.channel|market.testing|"));
	CHECK(!strcmp(saved_channel, "testing"));
	settings_fail = true;
	select_row(CHANNEL_ROW);
	last_error[0] = 0;
	select_row(STABLE);
	CHECK(!strcmp(last_error, "settings.save_failed") && m->testing);
	settings_fail = false;
	close_updates();
	open_updates();
	CHECK(m->testing);
	select_row(CHECK_ROW);
	CHECK(!strcmp(m->feed, "testing"));
	last->res.status = 404;
	last->p.finished = true;
	last_error[0] = 0;
	fire_timers();
	CHECK(!strcmp(last_error, "market.no_builds"));
	close_updates();
	settings_there = false;
	saved_channel[0] = 0;
}

/* Two channels, each loaded when it is first shown; the phone's build and newer ones are marked. */
static void test_builds(void) {
	struct catalog_item before[2];
	memcpy(before, items, sizeof(before));
	items[0].release = "0.3.0";
	items[0].file.version = "5c1e9ab";
	items[1].release = "0.2.0";
	items[1].file.version = "0000000";
	open_store();
	fw89_screen_pop(the_app.top);
	home_select(m->home, 1); /* Games first: their filter isn't for builds */
	fw89_screen_pop(the_app.top);
	home_select(m->home, 3);
	last->res.body = strdup("{}");
	ends(0, NULL);
	select_row(BUILDS_ROW);
	ends(0, NULL);
	CHECK(on("market-list") && m->channel == STABLE && m->count == 2);
	CHECK(!strcmp(row_text(0), "0.3.0|market.new|5c1e9ab"));
	CHECK(!strcmp(row_text(1), "0.2.0|market.installed_build|0000000"));
	unsigned n = fetches;
	press(FW89_KEY_ROLE_RIGHT);
	CHECK(fetches == n + 1 && m->channel == STABLE);
	last_error[0] = 0;
	ends(-ETIMEDOUT, NULL);
	CHECK(*last_error && m->channel == STABLE && m->count == 2);
	press(FW89_KEY_ROLE_RIGHT);
	ends(0, NULL); /* the history, then the one-off builds */
	CHECK(m->request && fetches == n + 3);
	ends(0, NULL);
	CHECK(m->channel == TESTING && m->count == 4);
	/* Failing one-off builds don't take the others away. */
	fw89_screen_pop(the_app.top);
	select_row(BUILDS_ROW);
	ends(0, NULL);
	press(FW89_KEY_ROLE_RIGHT);
	ends(0, NULL);
	ends(-ETIMEDOUT, NULL);
	CHECK(!strcmp(last_error, "market.timeout") && m->channel == TESTING && m->count == 2);
	/* A channel without builds is an empty tab. */
	fw89_screen_pop(the_app.top);
	select_row(BUILDS_ROW);
	last_error[0] = 0;
	last->res.status = 404;
	last->p.finished = true;
	fire_timers();
	CHECK(on("market-list") && m->channel == STABLE && !m->count && !*last_error);
	press(FW89_KEY_ROLE_RIGHT);
	ends(0, NULL);
	ends(0, NULL);
	CHECK(m->channel == TESTING && m->count == 4);
	press(FW89_KEY_ROLE_LEFT);
	CHECK(m->channel == STABLE && !m->count);
	fw89_screen_pop(the_app.top);
	select_row(BUILDS_ROW);
	ends(0, NULL);
	n = fetches - 3;
	press(FW89_KEY_ROLE_RIGHT);
	ends(0, NULL);
	ends(0, NULL);
	n = fetches - 3;
	press(FW89_KEY_ROLE_LEFT);
	CHECK(m->channel == STABLE && m->count == 2 && fetches == n + 3);
	select_row(0);
	CHECK(on("market-detail"));
	fw89_screen_pop(the_app.top);
	close_updates();
	memcpy(items, before, sizeof(before));
}

int main(void) {
	char root[] = "test-market-XXXXXX";
	if (!mkdtemp(root) || chdir(root) || mkdir("card", 0700) || mkdir("data", 0700))
		return 2;
	for (int i = 0; i < 2; i++)
		items[i].file = (struct catalog_file){.name = i ? "remote" : "local0",
		        .version = "1.0",
		        .title = "App",
		        .url = "/files/" SHA ".pkg89",
		        .sha256 = SHA,
		        .size = 3};
	for (int i = 0; i < 2; i++)
		items[i].description = items[i].release = "";
	test_catalog_navigation();
	test_direct_firmware();
	test_busy();
	test_rate();
	test_cancel();
	test_why();
	test_job();
	test_found();
	test_no_space();
	test_unfinished();
	test_staged();
	test_offers();
	test_channel();
	test_builds();
	test_update_all();
	test_completion();
	test_categories();
	test_run_offer();
	if (rmdir("card/Downloads") || rmdir("card") || (rmdir("data/Downloads") && errno != ENOENT) ||
	        rmdir("data") || chdir("..") || rmdir(root)) {
		perror("left behind");
		failures++;
	}
	return failures != 0;
}
