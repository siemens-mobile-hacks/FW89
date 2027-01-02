/* SPDX-License-Identifier: MIT */
/* The FW89 catalog, firmware feeds and their downloads (doc/market.md). */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fw89/fw89.h>
#include <fw89/system/catalog.h>
#include <fw89/system/market_ui.h>
#include <fw89/picture.h>
#include <fw89/system/download.h>
#include <fw89/system/store.h>
#include <fw89/system/program.h>
#include <fw89/system/rate.h>
#include <fw89/system/release.h>
#include <fw89/system/update.h>
#include <fw89/system/fetch.h>

#include "endpoint.h"

#define PAGE      25
#define LOGS_PATH "/v1/logs"

enum {
	STORE_URL = 1,
	UPDATE_CHANNEL
};
static const struct fw89_setting settings_keys[] = {
        {.id = STORE_URL, .type = FW89_SETTING_STRING, .name = "url", .string_size = URL_MAX + 1},
        {.id = UPDATE_CHANNEL, .type = FW89_SETTING_STRING, .name = "channel", .string_size = 8},
};
static const struct fw89_settings_definition settings_def = {"market", 1, settings_keys, 2};

enum action {
	BROWSE,
	SAVE,
	INSTALL,
	INSTALL_RAM,
	PREVIEW,
	UPLOAD,
	CHANNELS, /* to know the phone's own, for a check that follows */
	PLAN,
	EXPORTS,
	CORE
};
enum {
	STABLE,
	TESTING
};
static const char *const channels[] = {"market.stable", "market.testing"};
static const char *const feeds[] = {"stable", "testing"};
static const char *const modes[] = {"market.both", "market.only_firmware", "market.only_apps"};
static const char *const methods[] = {"market.direct", "market.first"};

/* Each parsed page borrows strings from its response. Keep the displayed result intact
 * while a new search is in progress. */
struct market_page {
	struct catalog catalog;
	char *body;
	unsigned channel; /* of a page of builds */
	struct market_page *next;
};

struct app_row {
	struct catalog_item *remote;
	struct fw89_store_package *local;
};

struct market {
	fw89_app *app;
	fw89_screen *owner, *list, *home, *details, *channels, *found;
	const char *platform;
	struct url endpoint;
	char address[URL_MAX + 1];
	struct market_page *pages, *loading, *cached;
	unsigned cached_page, cached_next, cached_row;
	bool cached_installed, cached_games, return_to_catalog;
	const char *description; /* borrowed only while starting the upload */
	struct catalog_item *item;
	struct fw89_store_package *packages, *local;
	int npackages;
	int job_wait; /* the list is built again after a store job */
	struct app_row rows[PAGE];
	unsigned count, total, upgrades;
	bool installed, games, reveal, removing_users;
	char run[32]; /* what was just installed, while it is offered to run */
	int run_kind;
	struct fw89_gallery gallery;
	unsigned thumb_index, thumb_tried;
	size_t png_size[8];
	fetch *background;
	int poll;
	uint8_t menu[4], choices[5];
	struct catalog_channels known; /* borrows from known_body */
	char *known_body;
	unsigned page, pending, next_page;
	unsigned wanted_page, matched;
	bool wanted_installed, extending;
	bool builds; /* the list has firmware builds, of channel */
	unsigned channel, wanted_channel, have;
	char query[MARKET_QUERY_BYTES + 1], requested[MARKET_QUERY_BYTES + 1];
	char path[DOWNLOAD_PATH], preview[DOWNLOAD_PATH];
	int timer;
	fetch *request;
	struct fw89_rate rate;
	void *download;
	struct fw89_download_buffer ram;
	enum action action;
	bool bundle, firmware, pending_install;
	bool streaming; /* the package is installed while it arrives, under its own progress */
	struct { /* an update's firmware, which waits for its packages or for the answer */
		struct fw89_download_buffer ram;
		char path[DOWNLOAD_PATH];
		bool held, due; /* due: only the answer is missing */
		int timer;      /* until another store job has ended */
	} core;
	bool front, preview_due, continuing, needs_core, choosing;
	enum {
		BY_USER,
		BY_PHONE,
		BY_PHONE_OFFLINE
	} attempt; /* who goes on with an unfinished update */
	struct fw89_release *release;
	struct fw89_offer offer, shown; /* shown: what the screen of the found update offers */
	unsigned mode, shown_mode;
	const char *note;
	bool disk, testing; /* the chosen method and channel */
	bool picked;        /* the channel, by the user */
	char feed[8];
	struct { /* the unfinished update; commit is empty when its plan isn't at hand */
		char digest[65], commit[16];
		unsigned apps;
		bool testing, stale;
	} left;
	int job_end;    /* a timer for the Updates screen */
	unsigned first; /* what its first row is */
};

static const struct fw89_screen_definition results, detail, updates, found;
static void clear_pages(struct market_page **pages);
static void browse(struct market *m, fw89_screen *s, unsigned page, const char *query);
static void transfer(fw89_screen *s, enum action action, unsigned shot);
static void load_shots(struct market *m);
static void name_builds(struct market *m);
static void keep_known(struct market *m, char *body, size_t len);
static void known_path(const struct market *m, char *path, size_t len);
static void stop_background(struct market *m);
static void ask_core(struct market *m);

static struct market *state(fw89_screen *s) {
	return fw89_app_data(fw89_screen_app(s));
}

/* Which channels list the phone's build: a bit for each. */
static unsigned own_channels(const struct market *m) {
	unsigned mask = 0;
	for (unsigned i = 0; i < m->known.count; i++)
		if (!strcmp(m->known.builds[i].commit, fw89_build_commit()))
			mask |= 1u << m->known.builds[i].testing;
	return mask;
}

static void guess_channel(struct market *m) {
	if (!m->picked)
		m->testing = own_channels(m) == 1u << TESTING;
}

static void load_endpoint(struct market *m) {
	char text[URL_MAX + 1] = "";
	fw89_settings *st;
	fw89_settings_open(&settings_def, &st);
	if (st) {
		char channel[8] = "";
		fw89_settings_get_string(st, STORE_URL, text, sizeof(text));
		fw89_settings_get_string(st, UPDATE_CHANNEL, channel, sizeof(channel));
		m->testing = !strcmp(channel, feeds[TESTING]);
		m->picked = *channel;
		fw89_settings_close(st);
	}
	if (market_endpoint_parse(&m->endpoint, text))
		market_endpoint_parse(&m->endpoint, MARKET_DEFAULT_URL);
	url_text(&m->endpoint, m->address, sizeof(m->address));
}

static void forget_known(struct market *m) {
	free(m->known.builds);
	free(m->known_body);
	m->known = (struct catalog_channels){0};
	m->known_body = NULL;
	guess_channel(m);
}

static const char *save_endpoint(struct market *m, const char *text) {
	struct url base;
	if (market_endpoint_parse(&base, text))
		return fw89_tr("market.url_invalid");
	char address[URL_MAX + 1];
	url_text(&base, address, sizeof(address));
	fw89_settings *st;
	fw89_settings_open(&settings_def, &st);
	if (!st)
		return fw89_tr("settings.save_failed");
	int err = fw89_settings_set_string(
	        st, STORE_URL, strcmp(address, MARKET_DEFAULT_URL) ? address : "");
	fw89_settings_close(st);
	if (err)
		return fw89_tr("settings.save_failed");
	clear_pages(&m->cached);
	stop_background(m);
	forget_known(m);
	m->endpoint = base;
	strcpy(m->address, address);
	return NULL;
}

static void clear_pages(struct market_page **pages) {
	while (*pages) {
		struct market_page *p = *pages;
		*pages = p->next;
		free(p->catalog.items);
		free(p->body);
		free(p);
	}
}

static void clear_list(struct market *m) {
	clear_pages(&m->pages);
	if (!fw89_store_running()) {
		free(m->packages);
		m->packages = NULL;
	}
	m->item = NULL;
	m->local = NULL;
}

static void stop_background(struct market *m) {
	if (m->background)
		fetch_drop(m->background);
	m->background = NULL;
	fw89_timer_stop(m->poll);
	m->poll = 0;
}

static void stop(struct market *m) {
	clear_pages(&m->loading);
	if (m->download && m->action == CORE)
		fw89_release_cancel(); /* the plan that was saved for it */
	if (m->request)
		fetch_drop(m->request);
	m->request = NULL;
	m->download = NULL;
	fw89_timer_stop(m->timer);
	m->timer = 0;
	m->owner = NULL;
}

static void attempt_over(struct market *m, int err) {
	m->attempt = BY_USER;
	fw89_release_ended(err);
}

static void cancel(fw89_screen *s) {
	struct market *m = state(s);
	stop(m);
	if (m->attempt)
		attempt_over(m, -ECANCELED);
	load_shots(m);
	name_builds(m);
	ask_core(m);
}

static void discard(struct fw89_download_buffer *ram, char *path) {
	if (ram->data)
		fw89_download_free(ram);
	else if (*path)
		unlink(path);
	*ram = (struct fw89_download_buffer){0};
	*path = 0;
}

/* Until confirmation the Store owns the verified archive. */
static void release_install(struct market *m, bool handed_off) {
	if (!handed_off)
		discard(&m->ram, m->path);
	m->ram = (struct fw89_download_buffer){0};
	m->path[0] = 0;
	m->pending_install = false;
}

/* While its firmware is held, Back from the Store's first screen leaves the Store open. */
static void hold_core(struct market *m, bool held) {
	fw89_timer_stop(m->core.timer);
	memset(&m->core, 0, sizeof(m->core));
	if (held) {
		m->core.ram = m->ram;
		strcpy(m->core.path, m->path);
		m->core.held = true;
		release_install(m, true);
	}
	fw89_app_set_keep_running(m->app, held);
}

/* The update isn't wanted, or can't go on: its firmware goes, and the packages that wait for it. */
static void give_up(struct market *m) {
	discard(&m->core.ram, m->core.path);
	hold_core(m, false);
	fw89_release_cancel();
	m->left.stale = true;
	if (!m->found) {
		fw89_release_free(m->release);
		m->release = NULL;
	}
}

static bool updating(const struct market *m) {
	return fw89_store_running() || m->core.held;
}

/* A system update, not another store job. */
static bool update_runs(const struct market *m) {
	return m->core.held || fw89_release_running();
}

/* Keep one unfiltered catalog. Search and firmware responses have their own lifetime. */
static void cache_catalog(struct market *m) {
	if (m->builds || *m->query || !m->pages)
		return;
	clear_pages(&m->cached);
	m->cached = m->pages;
	m->pages = NULL;
	m->cached_page = m->page;
	m->cached_next = m->next_page;
	m->cached_installed = m->installed;
	m->cached_games = m->games;
	m->cached_row = m->count ? fw89_list_focused_row(m->list) : 0;
}

static void leave(fw89_screen *s) {
	struct market *m = state(s);
	if (m->owner == s)
		stop(m);
	if (m->pending_install)
		release_install(m, false);
	if (s == m->channels || s == m->details)
		stop_background(m);
	if (s == m->channels) {
		m->channels = NULL;
		fw89_timer_stop(m->job_end);
		m->job_end = 0;
	}
	if (s == m->found) {
		m->found = NULL;
		if (!m->core.held) {
			fw89_release_free(m->release);
			m->release = NULL;
		}
	}
	if (s == m->details) {
		m->details = NULL;
		for (unsigned i = 0; i < m->gallery.count; i++)
			free((void *)m->gallery.pictures[i]);
		m->gallery = (struct fw89_gallery){0};
		m->thumb_tried = 0;
		memset(m->png_size, 0, sizeof(m->png_size));
		m->reveal = false;
	}
	if (s == m->list) {
		cache_catalog(m);
		m->list = NULL;
		m->return_to_catalog = false;
		clear_list(m);
		m->query[0] = 0;
	}
}

static void first_row(fw89_screen *s);
static int read_rows(struct market *m);

/* A store job refuses every question about the packages: meanwhile they are those of the last
 * list, if there was one. *OUT may be m->packages itself. */
static int local_packages(struct market *m, struct fw89_store_package **out) {
	if (fw89_store_running() && m->packages) {
		if (out)
			*out = m->packages;
		return m->npackages;
	}
	return fw89_store_packages(out);
}

static struct fw89_store_package *lookup(
        struct fw89_store_package *packages, int count, const char *name) {
	for (int j = 0; j < count; j++)
		if (!packages[j].memory && !strcmp(name, packages[j].name))
			return &packages[j];
	return NULL;
}

/* Whether the list shows it: a search has both categories. */
static bool listed(const struct market *m, const char *query, const struct catalog_item *item,
        bool local, bool installed) {
	return local == installed && (*query || item->game == m->games);
}

static unsigned count_listed(const struct market *m, const char *query, const struct market_page *p,
        struct fw89_store_package *packages, int n, bool installed) {
	unsigned count = 0;
	for (; p; p = p->next)
		for (unsigned i = 0; i < p->catalog.count; i++) {
			const struct catalog_item *item = &p->catalog.items[i];
			count +=
			        listed(m, query, item, lookup(packages, n, item->file.name) != NULL, installed);
		}
	return count;
}

static void add_page(struct market *m, struct market_page *p) {
	p->channel = m->wanted_channel;
	struct market_page **tail = &m->loading;
	while (*tail)
		tail = &(*tail)->next;
	*tail = p;
}

static void show_pages(struct market *m, bool more) {
	if (!m->extending) {
		if (m->list && *m->requested && !*m->query) {
			cache_catalog(m);
			m->return_to_catalog = true;
		}
		clear_list(m);
	}
	struct market_page **append = &m->pages;
	while (*append)
		append = &(*append)->next;
	*append = m->loading;
	m->loading = NULL;
	m->page = m->wanted_page;
	m->installed = m->wanted_installed;
	m->channel = m->wanted_channel;
	m->next_page = more ? m->pending + 1 : 0;
	strcpy(m->query, m->requested);
	if (m->list) {
		first_row(m->list);
	} else {
		m->list = fw89_screen_push(m->app, &results, NULL);
		if (!m->list) {
			clear_list(m);
			fw89_error_show(fw89_tr("ui.no_memory"));
		}
	}
}

/* The testing channel's list ends with the builds that are in no channel, if the server has any or
 * didn't say. */
static void channel_received(struct market *m) {
	if (m->pending == 1 && m->wanted_channel == TESTING &&
	        (!m->known_body || m->known.mask & CATALOG_ONE_OFF))
		browse(m, m->list ? m->list : m->channels, 2, m->requested);
	else
		show_pages(m, false);
}

/* Whether a list of builds can do without the answer that failed: a channel may have none yet. */
static bool none_here(struct market *m, int status) {
	if (m->action != BROWSE || !m->builds || (m->pending == 1 && status != 404))
		return false;
	struct market_page *none = m->pending == 1 ? calloc(1, sizeof(*none)) : NULL;
	if (m->pending == 1 && !none)
		return false;
	if (none)
		add_page(m, none);
	channel_received(m);
	return true;
}

static void receive(struct market *m, char *body, size_t len) {
	struct market_page *p = calloc(1, sizeof(*p));
	if (!p || fw89_catalog_read(
	                  &p->catalog, body, len, m->platform, fw89_device_model(), m->builds)) {
		free(body);
		clear_pages(&m->loading);
		fw89_error_show(fw89_tr(p ? "market.invalid" : "ui.no_memory"));
		free(p);
		return;
	}
	p->body = body;
	add_page(m, p);
	if (m->builds) {
		channel_received(m);
		return;
	}
	/* Installed needs every page to put updates first and include withdrawn apps.
	 * Keep the package inventory local. The other tab can stop once its page is full. */
	bool more = m->pending * PAGE < p->catalog.total;
	if (more) {
		if (p->catalog.count != PAGE) {
			clear_pages(&m->loading);
			fw89_error_show(fw89_tr("market.invalid"));
			return;
		}
		struct fw89_store_package *packages = NULL;
		int n = local_packages(m, &packages);
		m->matched += count_listed(m, m->requested, p, packages, n, m->wanted_installed);
		if (packages != m->packages)
			free(packages);
		if (m->wanted_installed ? n > 0 : m->matched < m->wanted_page * PAGE) {
			browse(m, m->list ? m->list : m->home, m->pending + 1, m->requested);
			return;
		}
	}
	show_pages(m, more);
}

static bool upgrade(const struct fw89_store_package *local, const struct catalog_item *remote) {
	if (!local || !remote || !remote->file.url || !*local->version)
		return false;
	const char *a = local->version, *b = remote->file.version;
	for (int part = 0; part < 3; part++) {
		char *end_a, *end_b;
		unsigned long have = strtoul(a, &end_a, 10), offered = strtoul(b, &end_b, 10);
		if (have != offered)
			return have < offered;
		a = end_a + (*end_a == '.');
		b = end_b + (*end_b == '.');
	}
	return false;
}

static bool app_update(const struct market *m) {
	return !m->builds && !m->bundle && upgrade(m->local, m->item);
}

static void close_after_update(fw89_screen *s, bool accepted) {
	(void)accepted;
	fw89_app_close(state(s)->app);
}

static void apps_updated(fw89_screen *s) {
	fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_CHECK_CIRCLE,
	                            .title = fw89_tr("market.complete"),
	                            .text = fw89_tr("market.apps_updated"),
	                            .dismiss_label = fw89_tr("ui.ok"),
	                            .answered = close_after_update});
}

/* Re-read installed versions between jobs, also for a list that isn't shown. Never offer a package
 * twice if its manifest failed to advance the installed version. */
static void update_next(fw89_screen *s, const struct catalog_item *previous) {
	struct market *m = state(s);
	m->page = 1;
	read_rows(m);
	first_row(s);
	if (!m->packages && m->npackages == 0) {
		fw89_error_show(fw89_tr("market.invalid"));
		return;
	}
	if (!m->upgrades) {
		fw89_toast_show(fw89_tr("market.complete"), FW89_ICON_CHECK);
		return;
	}
	if (previous == m->rows[0].remote) {
		fw89_error_show(fw89_tr("market.invalid"));
		return;
	}
	m->bundle = false;
	m->item = m->rows[0].remote;
	transfer(s, INSTALL_RAM, 0);
}

static void run_app(const char *app, int kind) {
	char path[64], why[FW89_STORE_TEXT_SIZE];
	if (kind == FW89_MODULE_CONSOLE) {
		snprintf(path, sizeof(path), "run:/app/bin/%s", app);
		if (fw89_app_start("terminal", path) < 0)
			fw89_error_show(fw89_tr("ui.unavailable"));
	} else {
		snprintf(path, sizeof(path), "/app/bin/%s", app);
		if (fw89_app_start_from_file(path, NULL, why, sizeof(why)) < 0)
			fw89_error_show(why);
	}
}

static void run_installed(fw89_screen *s, bool yes) {
	struct market *m = state(s);
	fw89_screen_pop(s); /* Back from the app leads to the list */
	if (yes)
		run_app(m->run, m->run_kind);
}

static const char *transfer_error(
        int err, const struct fetch_result *res, bool upload, char text[96]);

/* The old version may be gone. */
static void not_installed(fw89_screen *s, int ret, const char *why, bool streamed) {
	struct market *m = state(s);
	const struct fetch_result *res = streamed ? fw89_release_fault() : NULL;
	const bool broke = streamed && fw89_store_update_broke();
	char text[448], reason[96];
	if (res)
		snprintf(text, sizeof(text), "%s%s%s",
		        transfer_error(res->err ? res->err : ret, res, false, reason), broke ? "\n" : "",
		        broke ? why : "");
	if (ret != -ECANCELED || broke)
		fw89_error_show(res ? text : why);
	if (broke) {
		read_rows(m);
		m->local = NULL;
		for (unsigned i = 0; i < m->count; i++)
			if (m->rows[i].remote == m->item)
				m->local = m->rows[i].local;
		fw89_screen_rebuild(s);
	}
	load_shots(m);
}

static void installed(fw89_screen *s, int ret, const char *why) {
	struct market *m = state(s);
	const bool streamed = m->streaming;
	m->streaming = false;
	if (ret) {
		not_installed(s, ret, why, streamed);
		return;
	}
	if (s == m->list) {
		update_next(s, m->item);
		return;
	}
	if (m->bundle) {
		apps_updated(s);
		return;
	}
	struct fw89_store_package p;
	if (!m->builds && !m->local && !fw89_store_package(m->item->file.name, &p) && p.app[0] &&
	        p.state == FW89_STORE_READY) {
		strcpy(m->run, p.app);
		m->run_kind = p.kind;
		fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_CHECK_CIRCLE,
		                            .title = why,
		                            .text = fw89_tr("market.run_ask"),
		                            .accept_label = fw89_tr("alarm.yes"),
		                            .dismiss_label = fw89_tr("alarm.no"),
		                            .answered = run_installed});
		return;
	}
	fw89_toast_show(why, FW89_ICON_CHECK);
	if (!m->builds)
		fw89_screen_pop(s);
}

static int install_firmware(
        const struct fw89_download_buffer *ram, const char *path, const char **why) {
	return ram->data ? fw89_update_install_ram(ram, why) : fw89_update_install(path, why);
}

/* A call, the battery or another store job is in the way: what was downloaded can wait for that. */
static bool refused(int ret) {
	return ret == -EBUSY || ret == -EAGAIN;
}

static void ask_install(fw89_screen *s);

static void confirm(fw89_screen *s, bool yes) {
	struct market *m = state(s);
	int ret = -ECANCELED;
	if (yes && m->firmware) {
		const char *why;
		ret = install_firmware(&m->ram, m->path, &why);
		if (ret)
			fw89_error_show(why);
	} else if (yes && m->ram.data) {
		struct catalog_file *f = m->bundle ? &m->item->bundle : &m->item->file;
		ret = fw89_store_install_ram(s, &m->ram, f->title ? f->title : f->name,
		        s == m->list || app_update(m), installed);
	} else if (yes) {
		ret = fw89_store_install_temporary(s, m->path, app_update(m), installed);
	}
	if (refused(ret)) {
		ask_install(s);
		return;
	}
	release_install(m, !ret);
	if (ret)
		load_shots(m);
}

static void location(fw89_screen *s, struct market *m, bool exists) {
	char *name = strrchr(m->path, '/');
	*name++ = 0;
	char folder[DOWNLOAD_PATH];
	fw89_folder_display(folder, sizeof(folder), m->path);
	fw89_dialog_show(
	        s, &(struct fw89_dialog){.title = fw89_tr(exists ? "market.exists" : "market.saved"),
	                   .subject = folder,
	                   .text = name,
	                   .icon = exists ? FW89_ICON_INFO : FW89_ICON_CHECK,
	                   .accept_label = fw89_tr("ui.ok")});
	m->path[0] = 0;
}

/* The screenshot in Pictures: when the store is in front again, not over another app. */
static void show_preview(struct market *m) {
	m->preview_due = false;
	if (fw89_app_start("pictures", m->preview) < 0)
		fw89_error_show(fw89_tr("ui.unavailable"));
}

static void ask_install(fw89_screen *s) {
	struct market *m = state(s);
	char note[768], name[128];
	bool warn = false;
	if (m->firmware) {
		const char *why;
		struct fw89_update_info info;
		int ret = m->ram.data ? fw89_update_read_ram(&m->ram, &info, &why)
		                      : fw89_update_read(m->path, &info, &why);
		if (ret) {
			confirm(s, false);
			fw89_error_show(why);
			return;
		}
		snprintf(name, sizeof(name), "%s %s", info.name, info.version);
		snprintf(note, sizeof(note), "%s", info.note);
		warn = info.older;
	} else {
		struct catalog_file *f = m->bundle ? &m->item->bundle : &m->item->file;
		snprintf(name, sizeof(name), "%s %s", f->title ? f->title : f->name, f->version);
		fw89_store_close_note(note, sizeof(note));
	}
	m->pending_install = true;
	bool update = app_update(m);
	fw89_dialog_show(s, &(struct fw89_dialog){.icon = warn ? FW89_ICON_WARNING : FW89_ICON_CHECK_CIRCLE,
	                            .tone = FW89_DIALOG_WARNING,
	                            .title = fw89_tr(update ? "market.update_ready" : "market.ready"),
	                            .subject = name,
	                            .text = note,
	                            .accept_label = fw89_tr(update ? "market.update" : "files.install"),
	                            .dismiss_label = fw89_tr("ui.cancel"),
	                            .answered = confirm});
}

static bool older(const struct fw89_download_buffer *ram) {
	const char *why;
	struct fw89_update_info info;
	return !fw89_update_read_ram(ram, &info, &why) && info.older;
}

static void downloaded(fw89_screen *s) {
	struct market *m = state(s);
	if (m->action == SAVE) {
		location(s, m, false);
		load_shots(m);
		return;
	}
	if (m->action == PREVIEW) {
		strcpy(m->preview, m->path);
		m->path[0] = 0;
		m->preview_due = true;
		if (m->front)
			show_preview(m);
		return;
	}
	if (m->action == INSTALL_RAM && !(m->firmware && older(&m->ram))) {
		/* The firmware installer checks the archive and phone compatibility itself. */
		m->pending_install = true;
		confirm(s, true);
	} else
		ask_install(s);
}

static const char *error_text(int err) {
	return fw89_tr(err == -ENOSPC                    ? "market.space"
	               : err == -EDQUOT                  ? "market.disk_full"
	               : err == -EBUSY || err == -EEXIST ? "market.busy"
	               : err == -EBADMSG                 ? "market.verify"
	               : err == -ENOMEM                  ? "ui.no_memory"
	                                                 : "market.failed");
}

static void failed(int err) {
	fw89_error_show(error_text(err));
}

/* Why a transfer with the answer RES ended with ERR. */
static const char *transfer_error(
        int err, const struct fetch_result *res, bool upload, char text[96]) {
	if (res->status && res->status != 200) {
		snprintf(text, 96, "%s (HTTP %d)",
		        fw89_tr(upload ? "market.upload_failed" : "market.failed"), res->status);
		return text;
	}
	const int end = res->err;
	const bool lost = end == -ECONNRESET || end == -EPIPE || end == -ECONNABORTED ||
	                  end == -ENOTCONN || res->incomplete || (!end && !res->status && !res->len);
	const char *key = res->tls_error == FW89_TLS_ERROR_CLOCK_NOT_SET ? "market.tls_clock"
	                  : res->tls_error == FW89_TLS_ERROR_EXPIRED     ? "market.tls_expired"
	                  : res->tls_error == FW89_TLS_ERROR_UNTRUSTED   ? "market.tls_untrusted"
	                  : err == -ETIMEDOUT                            ? "market.timeout"
	                  : err == -ENOENT                               ? "market.no_host"
	                  : err == -ENETUNREACH || err == -ENETDOWN      ? "market.no_net"
	                  : upload && err == -ENODATA                    ? "market.no_logs"
	                  : upload && err == -EFBIG                      ? "market.logs_large"
	                  : upload && err != -ENOMEM && err != -ENOSPC   ? "market.upload_failed"
	                  : res->truncated                               ? "market.too_large"
	                  : lost                                         ? "market.lost"
	                                                                 : NULL;
	return key ? fw89_tr(key) : error_text(err);
}

static void redraw(struct market *m);

/* Over the idle screen or another app it says what it is about. */
static void update_failed(const struct market *m, const char *why) {
	char text[448];
	snprintf(text, sizeof(text), "%s%s%s", m->front ? "" : fw89_tr("market.updates"),
	        m->front ? "" : "\n", why);
	fw89_error_show(text);
}

/* Why the unfinished update can't go on, for the Updates screen, and hashes of the reasons shown
 * since the start. Both outlive the Store. */
static char stuck[256];
static uint32_t told[16];

/* An attempt to finish the approved update has failed. One that the phone makes by itself shows
 * each reason once, until the next start. */
static void not_continued(struct market *m, int err, const char *why) {
	const bool by_phone = m->attempt;
	char text[sizeof(stuck) + 96];
	uint32_t hash = 2166136261u;
	for (const char *p = why; *p; p++)
		hash = (hash ^ (uint8_t)*p) * 16777619u;
	unsigned i = 0;
	while (i < sizeof(told) / sizeof(told[0]) && told[i] && told[i] != hash)
		i++;
	const bool first = i < sizeof(told) / sizeof(told[0]) && !told[i];
	if (first)
		told[i] = hash;
	snprintf(stuck, sizeof(stuck), "%s", why);
	attempt_over(m, err);
	redraw(m);
	if (by_phone && !first)
		return;
	/* The other reasons say what to do. */
	const bool again = err != -ENODEV && err != -ENOSPC && err != -EDQUOT && err != -EROFS &&
	                   err != -EPROTO && err != -ESTALE;
	snprintf(text, sizeof(text), "%s%s%s", why, again ? "\n" : "",
	        again ? fw89_tr("market.retrying") : "");
	update_failed(m, text);
}

/* It couldn't even begin, which is no reason to tell when nobody asked for it. */
static void not_begun(struct market *m, int err) {
	if (m->attempt)
		attempt_over(m, err);
	else
		failed(err);
}

static void come_forward(struct market *m) {
	if (!m->front)
		fw89_app_start("market", NULL);
}

/* One request at a time: a second one would take the first one's answer, or its download. */
static bool busy(const struct market *m) {
	if (!m->request)
		return false;
	failed(-EBUSY);
	return true;
}

static void start(struct market *m, fw89_screen *s, const char *path, unsigned size);
static void drop_leftover(const char *name);

/* The screen of an update that stays longest while the user looks at other things. */
static fw89_screen *update_screen(const struct market *m) {
	return m->found ? m->found : m->channels ? m->channels : m->home;
}

static void redraw(struct market *m) {
	if (m->found || m->channels)
		fw89_screen_rebuild(m->found ? m->found : m->channels);
}

/* The Updates screen has what is left of an update, and retries start from it. */
static void show_left(struct market *m) {
	if (m->found)
		fw89_screen_pop_to(m->channels ? m->channels : m->home);
	else
		redraw(m);
}

static void core_answered(fw89_screen *s, bool yes) {
	struct market *m = state(s);
	const char *why = NULL;
	int ret = yes ? install_firmware(&m->core.ram, m->core.path, &why) : 0;
	if (why && ret)
		fw89_error_show(why);
	if (refused(ret)) {
		m->core.due = true;
		ask_core(m);
		return;
	}
	if (yes && !ret)
		hold_core(m, false);
	else
		give_up(m);
	redraw(m);
}

/* Not over the progress of a transfer, whose end asks. */
static void ask_core(struct market *m) {
	fw89_screen *s = update_screen(m);
	if (!m->core.due || m->owner == s)
		return;
	fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_CHECK_CIRCLE,
	                            .tone = FW89_DIALOG_WARNING,
	                            .title = fw89_tr("market.update_ready"),
	                            .text = fw89_tr("market.restart"),
	                            .accept_label = fw89_tr("files.install"),
	                            .dismiss_label = fw89_tr("ui.cancel"),
	                            .answered = core_answered});
	fw89_overlay_stay(s);
}

/* Whoever has hidden the progress and does something else is asked, as a restart would end that. */
static void core_ready(fw89_screen *s) {
	struct market *m = state(s);
	bool shown = m->front && !m->choosing && !m->list;
	if (shown && s == m->found) {
		core_answered(s, true);
		return;
	}
	m->core.due = true;
	if (!shown || !m->channels) /* the first screen may be covered by an editor or Settings */
		fw89_toast_show(fw89_tr("market.update_ready"), FW89_ICON_CHECK);
	ask_core(m);
}

static void updated(fw89_screen *s, int ret, const char *why) {
	struct market *m = state(s);
	m->left.stale = true;
	if (!ret && m->core.held) {
		core_ready(s);
		return;
	}
	if (ret) {
		char digest[65], channel[8], text[96];
		unsigned mode;
		const struct fetch_result *res = fw89_release_fault();
		const bool space = ret == -ENOSPC || ret == -EDQUOT || ret == -EROFS;
		if (ret != -EBUSY && !space) /* else the job has named the app that is in the way */
			why = res ? transfer_error(res->err ? res->err : ret, res, false, text)
			      : ret == -EBADMSG || ret == -ENOMEM ? error_text(ret)
			      : m->core.held                      ? fw89_tr("market.failed")
			                                          : fw89_tr("market.stopped");
		const bool approved = !m->core.held && fw89_release_pending(digest, channel, &mode);
		if (m->core.held)
			give_up(m);
		else if (!approved)
			fw89_release_cancel();
		show_left(m);
		if (approved) {
			not_continued(m, ret,
			        ret == -ENODEV ? fw89_tr("market.retry_card")
			        : space        ? fw89_tr("market.retry_space")
			                       : why);
			return;
		}
		attempt_over(m, 0);
		update_failed(m, ret == -ENODEV   ? fw89_tr("files.err_removed")
		                 : ret == -EDQUOT ? error_text(ret)
		                 : space          ? fw89_tr("market.no_stage")
		                                  : why);
		return;
	}
	*stuck = 0;
	attempt_over(m, 0);
	if (m->front) {
		if (s == m->channels)
			fw89_screen_rebuild(s);
		apps_updated(s);
	} else {
		show_left(m);
		fw89_toast_show(why, FW89_ICON_CHECK);
	}
}

/* A build as the user knows it: "0.2.0 · 4e59af1", or its commit alone. */
static const char *build_text(
        const struct market *m, const char *commit, bool testing, char buf[80]) {
	const char *name = NULL;
	for (unsigned i = 0; i < m->known.count; i++) {
		const struct catalog_build *b = &m->known.builds[i];
		if (!strcmp(b->commit, commit) && (!name || b->testing == testing))
			name = b->name;
	}
	snprintf(buf, 80, "%.50s%s%s", name ? name : "", name ? " · " : "", commit);
	return buf;
}

static bool wide(void) {
	return fw89_theme_size(FW89_SIZE_SCREEN_W) >= 200;
}

/* The build that is being checked or installed, for the progress: its one line has no room for the
 * commit beside a name on a narrow screen. */
static const char *progress_text(const struct market *m, const char *commit, char buf[80]) {
	build_text(m, commit, !strcmp(m->feed, feeds[TESTING]), buf);
	char *dot = wide() ? NULL : strstr(buf, " · ");
	if (dot)
		*dot = 0;
	return buf;
}

static int run_release(fw89_screen *s) {
	struct market *m = state(s);
	char build[80];
	int ret = fw89_release_run(
	        s, m->release, progress_text(m, fw89_release_commit(m->release), build), updated);
	if (!ret) {
		m->release = NULL;
		if (!m->core.held && !m->continuing)
			fw89_release_schedule();
		fw89_screen_rebuild(s);
	}
	return ret;
}

static void packages_due(void *ctx);

/* The packages of an update whose firmware is here. What is installed may have changed during its
 * download, and another store job may still be at it. */
static void run_packages(fw89_screen *s) {
	struct market *m = state(s);
	struct fw89_offer now = m->offer;
	int ret = 0;
	if (now.changes || now.removed[0])
		ret = m->request ? -EBUSY : fw89_release_check(m->release, m->mode, &now);
	if (!ret && !now.changes && !now.removed[0]) {
		core_ready(s);
		return;
	}
	if (!ret)
		ret = run_release(s);
	if (ret == -EBUSY) {
		m->core.timer = fw89_timer_start_once(m->app, 1000, packages_due, m);
		if (m->core.timer > 0)
			return;
	}
	if (ret) {
		give_up(m);
		redraw(m);
		failed(ret);
	}
}

static void packages_due(void *ctx) {
	struct market *m = ctx;
	m->core.timer = 0;
	run_packages(update_screen(m));
}

static void firmware_received(fw89_screen *s) {
	struct market *m = state(s);
	struct fw89_update_info info;
	const char *why = NULL;
	int ret = m->ram.data ? fw89_update_read_ram(&m->ram, &info, &why)
	                      : fw89_update_read(m->path, &info, &why);
	hold_core(m, true);
	if (ret || strcmp(info.version, m->offer.commit)) {
		give_up(m);
		update_failed(m, ret ? why : fw89_tr("market.verify"));
		return;
	}
	fw89_screen_rebuild(s);
	run_packages(s);
	if (m->core.timer > 0)
		fw89_toast_show(fw89_tr("store.busy"), FW89_ICON_CLOCK);
}

static void evaluate(fw89_screen *s);

/* What was planned just now, in m->offer. */
static void install_release(fw89_screen *s, bool disk) {
	struct market *m = state(s);
	const struct fw89_offer *offer = &m->offer;
	struct fw89_status st;
	fw89_status_get(&st);
	bool card = false;
	const char *why;
	if (offer->core_bytes && fw89_update_ready(&why)) {
		fw89_error_show(why);
		return;
	}
	if (m->attempt == BY_PHONE_OFFLINE) {
		if (!fw89_release_offline(m->release)) {
			attempt_over(m, -ENETUNREACH);
			return;
		}
		if (!*stuck)
			come_forward(m);
	}
	if (disk && offer->core_bytes)
		drop_leftover(STORE_UPDATE);
	int ret = fw89_release_prepare(m->release, disk, st.card == FW89_CARD_MOUNTED, &card);
	if (ret == -ENOSPC && disk) {
		fw89_error_show(fw89_tr("market.no_stage"));
		return;
	}
	if (ret) {
		not_begun(m, ret);
		return;
	}
	if (!offer->core_bytes) {
		ret = run_release(s);
		if (ret)
			not_begun(m, ret);
		return;
	}
	m->action = CORE;
	m->firmware = true;
	m->path[0] = 0;
	m->download =
	        disk ? fw89_download_begin(card, STORE_UPDATE, offer->core_bytes, offer->sha, m->path)
	             : fw89_download_begin_ram(true, offer->core_bytes, offer->sha);
	if (!m->download) {
		ret = -errno;
		fw89_release_cancel();
		if (!disk && (ret == -ENOMEM || ret == -EFBIG))
			fw89_error_show(fw89_tr("market.no_ram"));
		else
			failed(ret);
		return;
	}
	char path[96];
	snprintf(path, sizeof(path), "/files/%s.upd89", offer->sha);
	start(m, s, path, offer->core_bytes);
}

/* What the user accepted, if it's still that. */
static void install_shown(fw89_screen *s) {
	struct market *m = state(s);
	if (busy(m))
		return;
	struct fw89_offer again;
	int ret = fw89_release_check(m->release, m->mode, &again);
	if (ret)
		failed(ret);
	else if (!again.resume && (again.bytes != m->offer.bytes || again.changes != m->offer.changes ||
	                                  strcmp(again.removed, m->offer.removed)))
		evaluate(s); /* an app was installed or removed meanwhile */
	else {
		m->offer = again;
		install_release(s, m->disk);
	}
}

static void you_have(const struct market *m, char *buf, size_t len) {
	char build[80];
	snprintf(buf, len, "%s %s", fw89_tr("market.have"),
	        build_text(m, fw89_build_commit(), m->testing, build));
}

static void relinked(fw89_screen *s, int ret, const char *why) {
	(void)s;
	if (ret)
		fw89_error_show(why);
}

/* The apps that waited for their update are linked as they are. */
static void relink(fw89_screen *s, bool yes) {
	(void)yes;
	fw89_store_run(s, FW89_STORE_JOB_RELINK, "", relinked);
}

static void forget_update(struct market *m) {
	*stuck = 0;
	m->left.stale = true;
	attempt_over(m, 0);
}

/* The phone has other firmware than the update's: it was never written, or another build was
 * installed since. Its apps can't follow, so the approval is void. */
static void outdated(fw89_screen *s) {
	struct market *m = state(s);
	int ret = fw89_release_cancel();
	if (ret) {
		not_begun(m, ret);
		return;
	}
	forget_update(m);
	come_forward(m);
	fw89_release_free(m->release);
	m->release = NULL;
	fw89_screen_rebuild(s);
	fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_WARNING,
	                            .tone = FW89_DIALOG_WARNING,
	                            .title = fw89_tr("market.unfinished"),
	                            .text = fw89_tr("market.outdated"),
	                            .dismiss_label = fw89_tr("ui.ok"),
	                            .answered = relink});
}

static const char *blocked_text(const char *app, char text[256]) {
	const char *t = fw89_tr("market.blocked"), *at = strstr(t, "{name}");
	if (at)
		snprintf(text, 256, "%.*s%s%s", (int)(at - t), t, app, at + 6);
	return at ? text : t;
}

static void evaluate(fw89_screen *s) {
	struct market *m = state(s);
	int ret = fw89_release_check(m->release, m->mode, &m->offer);
	if (m->continuing && (ret == -ENODATA || ret == -ENOSYS)) {
		outdated(s);
		return;
	}
	if (ret == -ENOSYS && m->mode == FW89_UPDATE_APPS) {
		m->mode = FW89_UPDATE_SYSTEM;
		m->needs_core = true;
		ret = fw89_release_check(m->release, m->mode, &m->offer);
	}
	if (ret == -ENODATA && m->action != EXPORTS) {
		m->action = EXPORTS;
		char path[96];
		snprintf(path, sizeof(path), "/files/%s.exports.json", fw89_release_exports(m->release));
		start(m, s, path, 0);
		return;
	}
	m->note = m->needs_core ? "market.needs_core" : NULL;
	if (ret && ret != -EBUSY && ret != -ESTALE && m->mode == FW89_UPDATE_SYSTEM && !m->continuing) {
		int full = ret;
		ret = fw89_release_check(m->release, FW89_UPDATE_CORE, &m->offer);
		if (!ret && m->offer.core_bytes) {
			m->mode = FW89_UPDATE_CORE;
			m->note = full == -ENOSPC || full == -EROFS ? "market.deferred_space"
			          : full == -EDQUOT                 ? "market.disk_full"
			          : full == -ENOMEM                 ? "market.deferred_memory"
			                                            : "market.deferred";
		} else
			ret = full;
	}
	if (ret || (m->continuing && !m->offer.resume)) {
		char text[256];
		const char *why = ret == -EPROTO && *m->offer.blocked
		                          ? blocked_text(m->offer.blocked, text)
		                          : fw89_tr(ret == -ENOSPC || ret == -EROFS ? "market.no_run"
		                                    : ret == -EDQUOT                ? "market.disk_full"
		                                    : ret == -ENOMEM                ? "market.no_ram_apps"
		                                    : ret == -EBUSY                 ? "market.busy"
		                                    : ret == -ESTALE                ? "market.newer"
		                                                     : "market.incompatible");
		if (ret == -EBUSY)
			not_begun(m, ret);
		else if (m->continuing)
			not_continued(m, ret ? ret : -EPROTO, why);
		else if (ret == -ESTALE)
			fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_INFO,
			                            .title = fw89_tr("market.up_to_date"),
			                            .text = why,
			                            .accept_label = fw89_tr("ui.ok")});
		else
			fw89_error_show(why);
		return;
	}
	if (m->offer.resume) {
		install_release(s, false);
		return;
	}
	if (!m->offer.bytes && !m->offer.removed[0]) {
		fw89_toast_show(fw89_tr("market.up_to_date"), FW89_ICON_CHECK);
		return;
	}
	m->shown = m->offer;
	m->shown_mode = m->mode;
	if (m->found)
		fw89_screen_rebuild(m->found);
	else if (!(m->found = fw89_screen_push(m->app, &found, NULL)))
		fw89_error_show(fw89_tr("ui.no_memory"));
}

static void offer_release(fw89_screen *s, char *body, size_t len) {
	struct market *m = state(s);
	fw89_release_free(m->release);
	m->release = NULL;
	int ret = fw89_release_open(
	        &m->release, body, len, &m->endpoint, m->platform, m->feed, fw89_build_commit());
	if (ret) {
		if (m->continuing)
			not_continued(m, ret, fw89_tr("market.verify"));
		else
			fw89_error_show(fw89_tr("market.verify"));
		return;
	}
	evaluate(s);
}

/* FEED is NULL for the channel of the Updates screen. */
static void check_release(fw89_screen *s, unsigned mode, const char *feed) {
	struct market *m = state(s);
	char digest[65], path[128];
	if (busy(m))
		return;
	if (updating(m)) {
		failed(-EBUSY);
		return;
	}
	m->mode = mode;
	if (feed != m->feed)
		strcpy(m->feed, feed ? feed : feeds[m->testing]);
	m->continuing = fw89_release_pending(digest, m->feed, &m->mode);
	m->action = PLAN;
	m->needs_core = false;
	if (m->continuing) {
		char *body;
		size_t len;
		if (!fw89_release_cached(&body, &len)) {
			offer_release(s, body, len);
			return;
		}
		if (m->attempt == BY_PHONE_OFFLINE) {
			attempt_over(m, -ENETUNREACH);
			return;
		}
		snprintf(path, sizeof(path), "/files/%s.json", digest);
	} else if (!feed && !m->picked && !m->known_body) {
		m->action = CHANNELS;
		known_path(m, path, sizeof(path));
	} else
		snprintf(path, sizeof(path), "/v1/%s/%s/release.json", m->platform, m->feed);
	start(m, s, path, 0);
}

static void continue_release(fw89_app *app, const char *arg) {
	struct market *m = fw89_app_data(app);
	char digest[65], channel[8];
	unsigned mode;
	const bool offline = arg && !strcmp(arg, "offline");
	if ((!offline && (!arg || strcmp(arg, "continue"))) || m->request || m->pending_install ||
	        updating(m) || !fw89_release_pending(digest, channel, &mode))
		return;
	m->attempt = offline ? BY_PHONE_OFFLINE : BY_PHONE;
	if (!offline && !*stuck)
		come_forward(m);
	check_release(m->channels ? m->channels : m->home, FW89_UPDATE_SYSTEM, NULL);
}

static const char *item_name(const struct catalog_item *i) {
	return i->filename ? i->filename : *i->release ? i->release : i->file.version;
}

static void tick(void *ctx) {
	struct market *m = ctx;
	struct fetch_progress p;
	fetch_get(m->request, &p);
	fw89_screen *s = m->owner;
	if (!p.finished) {
		static const char *const stages[] = {"market.resolving", "market.connecting",
		        "market.securing", "market.sending", "market.receiving", "market.packing"};
		char bytes[24], total[24], progress[52] = "";
		if (p.bytes || p.total) {
			fw89_format_size(bytes, sizeof(bytes), p.bytes);
			fw89_format_size(total, sizeof(total), p.total);
			snprintf(progress, sizeof(progress), "%s%s%s", bytes, p.total ? " / " : "",
			        p.total ? total : "");
		}
		const char *stage = fw89_tr(stages[p.state]);
		char speed[64] = "";
		if (p.bytes && p.total) {
			fw89_rate_add(&m->rate, fw89_uptime_ms(), p.bytes);
			fw89_rate_text(&m->rate, p.total - p.bytes, speed, sizeof(speed));
		}
		char build[80];
		const char *label = !m->download           ? m->endpoint.host
		                    : m->action == CORE    ? progress_text(m, m->offer.commit, build)
		                    : m->action == PREVIEW ? fw89_tr("market.shots")
		                    : m->bundle            ? fw89_tr("market.bundle")
		                    : m->builds            ? item_name(m->item)
		                                           : m->item->file.title;
		fw89_progress_update(s, label, speed[0] ? speed : stage,
		        p.total ? (unsigned)((uint64_t)p.bytes * 100 / p.total) : 0, progress);
		return;
	}
	struct fetch_result res;
	int err = fetch_finish(m->request, &res);
	m->request = NULL;
	fw89_timer_stop(m->timer);
	m->timer = 0;
	m->owner = NULL;
	fw89_progress_dialog_close(s);
	if (!err && (res.status != 200 || res.incomplete || res.truncated ||
	                    (!res.gzip && res.content_length && res.content_length != res.len)))
		err = -EIO;
	if (m->download) {
		if (err)
			fw89_download_abort(m->download);
		else
			err = fw89_download_finish(m->download, &m->ram);
		m->download = NULL;
	}
	if (m->action == CHANNELS && (!err || res.status)) { /* without the list it's Stable */
		if (!err)
			keep_known(m, res.body, res.len);
		else
			free(res.body);
		check_release(s, m->mode, feeds[m->testing]);
		return;
	}
	if (err) {
		struct fw89_status st;
		fw89_status_get(&st);
		const bool no_card = !strncmp(m->path, FW89_FOLDER_CARD "/", sizeof(FW89_FOLDER_CARD)) &&
		                     st.card != FW89_CARD_MOUNTED;
		free(res.body);
		m->path[0] = 0;
		bool listed = none_here(m, res.status);
		if (!listed)
			clear_pages(&m->loading);
		char text[96];
		const char *why = transfer_error(err, &res, m->action == UPLOAD, text);
		if (m->action == CORE)
			fw89_release_cancel();
		if (m->action == PLAN && m->continuing)
			not_continued(m, err, why);
		else if (!listed || res.status != 404) {
			why = no_card                                  ? fw89_tr("files.err_removed")
			      : res.status == 404 && m->action == PLAN ? fw89_tr("market.no_builds")
			                                               : why;
			if (m->action == CORE)
				update_failed(m, why);
			else
				fw89_error_show(why);
		}
		load_shots(m);
	} else if (m->action == UPLOAD) {
		free(res.body);
		fw89_toast_show(fw89_tr("market.uploaded"), FW89_ICON_CHECK);
	} else if (m->action == PLAN)
		offer_release(s, res.body, res.len);
	else if (m->action == EXPORTS) {
		if (fw89_release_load_exports(m->release, res.body, res.len))
			fw89_error_show(fw89_tr("market.verify"));
		else
			evaluate(s);
	} else if (m->action == CORE)
		firmware_received(s);
	else if (m->action == BROWSE)
		receive(m, res.body, res.len);
	else
		downloaded(s);
	name_builds(m);
	ask_core(m);
}

static void start(struct market *m, fw89_screen *s, const char *path, unsigned size) {
	struct url url;
	int err = market_endpoint_request(&url, &m->endpoint, path);
	if (err) {
		if (m->download)
			fw89_download_abort(m->download);
		stop(m);
		if (m->attempt)
			attempt_over(m, err);
		else
			fw89_error_show(fw89_tr("market.request_long"));
		return;
	}
	struct fetch_sink sink = {.ctx = m->download,
	        .write = fw89_download_write,
	        .discard = fw89_download_abort,
	        .size = size};
	err = -ENOMEM;
	stop_background(m);
	m->owner = s;
	m->rate = (struct fw89_rate){0};
	/* Every second also without news from the request, for its speed. */
	m->timer = fw89_timer_start_repeating(m->app, 1000, tick, m);
	if (m->timer > 0)
		m->request = m->action == UPLOAD ? fetch_upload_logs(&url, 80, &err, m->description)
		                                 : fetch_stream(&url, 80, &err, m->download ? &sink : NULL);
	if (m->request)
		fetch_watch(m->request, fw89_app_post, m->timer);
	if (!m->request) {
		if (m->download)
			fw89_download_abort(m->download);
		stop(m);
		not_begun(m, err);
		return;
	}
	fw89_progress_dialog_show(s, FW89_ICON_GLOBE,
	        fw89_tr(m->action == UPLOAD ? "market.upload"
	                : m->download       ? "market.transfer"
	                                    : "market.loading"),
	        cancel);
	if (m->action == CORE)
		fw89_overlay_stay(s);
}

static void browse(struct market *m, fw89_screen *s, unsigned page, const char *query) {
	char path[MARKET_REQUEST_MAX];
	if (busy(m))
		return;
	if (page == 1) {
		clear_pages(&m->loading);
		m->extending = false;
		m->wanted_page = 1;
		m->wanted_installed = m->installed;
		m->matched = 0;
	}
	if (query != m->requested)
		snprintf(m->requested, sizeof(m->requested), "%s", query);
	if (m->builds && page == 1)
		snprintf(path, sizeof(path), "/v1/%s/%s/history.json", m->platform,
		        feeds[m->wanted_channel]);
	else if (m->builds)
		snprintf(path, sizeof(path), "/v1/%s/one-offs.json", m->platform);
	else {
		unsigned sdk = fw89_sdk_version();
		int n = snprintf(path, sizeof(path),
		        "/v1/apps?platform=%s&screen=%dx%d&sdk=%u.%u&page=%u&limit=%u&lang=%s&q=",
		        m->platform, fw89_theme_size(FW89_SIZE_SCREEN_W),
		        fw89_theme_size(FW89_SIZE_SCREEN_H), (unsigned)FW89_SDK_MAJOR(sdk),
		        (unsigned)FW89_SDK_MINOR(sdk), page, PAGE, fw89_language_current_code());
		if (n < 0 || (size_t)n + strlen(m->requested) * 3 >= sizeof(path)) {
			fw89_error_show(fw89_tr("market.request_long"));
			return;
		}
		for (const unsigned char *q = (const unsigned char *)m->requested; *q; q++)
			n += snprintf(path + n, sizeof(path) - n, "%%%02X", *q);
	}
	m->pending = page;
	m->action = BROWSE;
	start(m, s, path, 0);
}

/* A temporary file stays behind when its card is pulled before the store can delete it. */
static void drop_leftover(const char *name) {
	static const char *const bases[] = {FW89_FOLDER_CARD, FW89_FOLDER_PHONE};
	for (unsigned i = 0; i < sizeof(bases) / sizeof(bases[0]); i++) {
		char path[DOWNLOAD_PATH];
		snprintf(path, sizeof(path), "%s%s", bases[i], name);
		unlink(path);
	}
}

static void stream(fw89_screen *s, const struct catalog_file *f) {
	struct market *m = state(s);
	struct url url;
	char sha[65];
	if (market_endpoint_request(&url, &m->endpoint, f->url)) {
		fw89_error_show(fw89_tr("market.request_long"));
		return;
	}
	snprintf(sha, sizeof(sha), "%.64s", f->url + 7);
	stop_background(m);
	m->streaming = true;
	int ret = fw89_store_install_stream(s, &url, sha, f->size, f->title ? f->title : f->name,
	        s == m->list || app_update(m), installed);
	if (!ret)
		return;
	m->streaming = false;
	if (ret == -ENOMEM)
		fw89_error_show(fw89_tr("market.no_ram"));
	load_shots(m);
}

static void transfer(fw89_screen *s, enum action action, unsigned shot) {
	struct market *m = state(s);
	if (busy(m))
		return;
	struct catalog_file *f = m->bundle ? &m->item->bundle : &m->item->file;
	m->path[0] = 0;
	m->action = action;
	m->firmware = m->builds && !m->bundle;
	if (m->firmware && m->core.held && action != SAVE) { /* one firmware at a time */
		fw89_error_show(fw89_tr("update.busy"));
		return;
	}
	if (action == INSTALL_RAM && !m->firmware && !m->bundle) {
		stream(s, f);
		return;
	}
	const char *name = m->firmware ? STORE_UPDATE : STORE_PACKAGE;
	const char *url = f->url;
	char filename[112], sha[65];
	unsigned size = f->size;
	if (action == INSTALL_RAM) {
		m->download = fw89_download_begin_ram(m->firmware, size, f->sha256);
		if (!m->download) {
			if (errno == ENOMEM || errno == EFBIG)
				fw89_error_show(fw89_tr("market.no_ram"));
			else
				failed(-errno);
			return;
		}
		start(m, s, url, size);
		return;
	}
	if (action == SAVE) {
		char stem[48];
		snprintf(stem, sizeof(stem), "%.24s-%.20s", f->name, f->version);
		for (char *p = stem; *p; p++)
			if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.", *p))
				*p = '_';
		snprintf(filename, sizeof(filename), "/Downloads/%s-%.8s.%s", stem, f->sha256,
		        m->firmware ? "upd89" : "pkg89");
		name = filename;
	} else if (action == PREVIEW) {
		m->preview[0] = 0;
		m->preview_due = false;
		name = STORE_SHOT;
		url = m->item->shots[shot];
		size = 0;
	}
	bool installing = !m->firmware && action == INSTALL && fw89_store_running();
	if (action != SAVE && !installing)
		drop_leftover(name);
	snprintf(sha, sizeof(sha), "%.64s", url + 7);
	struct fw89_status st;
	fw89_status_get(&st);
	m->download = fw89_download_begin(st.card == FW89_CARD_MOUNTED, name, size, sha, m->path);
	if (!m->download) {
		if (errno == EEXIST && action == SAVE)
			location(s, m, true);
		else
			failed(-errno);
		return;
	}
	if (action == PREVIEW && m->png_size[shot]) {
		const struct fw89_thumbnail *thumb = m->gallery.pictures[shot];
		const char *png = (const char *)(thumb->pixels + thumb->w * thumb->h);
		int err = fw89_download_write(m->download, png, m->png_size[shot]);
		if (err)
			fw89_download_abort(m->download);
		else
			err = fw89_download_finish(m->download, NULL);
		m->download = NULL;
		if (err)
			failed(err);
		else
			downloaded(s);
		return;
	}
	start(m, s, url, size);
}

static void removed(fw89_screen *s, int ret, const char *why) {
	if (ret) {
		fw89_error_show(why);
		return;
	}
	struct fw89_store_package *p = state(s)->local;
	char line[200];
	fw89_toast_show(
	        fw89_store_titled(p->title, p->target, why, line, sizeof(line)), FW89_ICON_TRASH);
	fw89_screen_pop(s);
}

static void remove_confirm(fw89_screen *s, bool yes) {
	struct market *m = state(s);
	if (yes)
		fw89_store_run(s,
		        m->removing_users ? FW89_STORE_JOB_UNINSTALL_USERS : FW89_STORE_JOB_UNINSTALL,
		        m->local->target, removed);
}

static void uninstall(fw89_screen *s) {
	struct market *m = state(s);
	struct fw89_store_package *p = m->local;
	char text[600];
	m->removing_users = fw89_store_uninstall_text(p->target, text, sizeof(text)) != 0;
	fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_TRASH,
	                            .tone = FW89_DIALOG_DANGER,
	                            .title = fw89_tr("files.uninstall_title"),
	                            .subject = p->title,
	                            .text = text,
	                            .accept_label = fw89_tr(m->removing_users ? "store.uninstall_all"
	                                                                      : "apps.uninstall"),
	                            .dismiss_label = fw89_tr("ui.cancel"),
	                            .answered = remove_confirm});
}

static void chosen(fw89_screen *s, int index);

enum {
	RUN_APP,
	REMOVE_APP,
	OPEN_BUNDLE,
	DIRECT,
	STAGE,
	DOWNLOAD
};

static bool runnable(const struct market *m) {
	return m->local && m->local->app[0] && m->local->state == FW89_STORE_READY;
}

static void options(fw89_screen *s) {
	struct market *m = state(s);
	bool update = app_update(m);
	const char *items[5];
	unsigned n = 0;
	if (runnable(m)) {
		m->choices[n] = RUN_APP;
		items[n++] = fw89_tr("files.run");
	}
	if (m->item->file.url) {
		m->choices[n] = DIRECT;
		items[n++] = fw89_tr(update ? "market.update_direct" : "market.direct");
		m->choices[n] = STAGE;
		items[n++] = fw89_tr(update ? "market.update_stage" : "market.stage");
		m->choices[n] = DOWNLOAD;
		items[n++] = fw89_tr("market.download");
	}
	if (m->local && !m->local->flasher_only) {
		m->choices[n] = REMOVE_APP;
		items[n++] = fw89_tr("apps.uninstall");
	} else if (!m->bundle && m->item->bundle.url) {
		m->choices[n] = OPEN_BUNDLE;
		items[n++] = fw89_tr("market.bundle");
	}
	if (n)
		fw89_sheet(s, fw89_tr(m->bundle ? "market.bundle" : "ui.options"), items, n, 0, chosen);
}

static void chosen(fw89_screen *s, int index) {
	struct market *m = state(s);
	if (index < 0)
		return;
	unsigned choice = m->choices[index];
	if (choice == RUN_APP) {
		run_app(m->local->app, m->local->kind);
	} else if (choice == REMOVE_APP)
		uninstall(s);
	else if (choice == OPEN_BUNDLE) {
		m->bundle = true;
		options(s);
	} else {
		const enum action actions[] = {INSTALL_RAM, INSTALL, SAVE};
		if (choice != DOWNLOAD && (!m->builds || m->bundle) && !fw89_store_available()) {
			fw89_error_show(fw89_tr("store.no_area"));
			return;
		}
		transfer(s, actions[choice - DIRECT], 0);
	}
}

/* Decode on the fetch worker. Keep a single allocation so a dropped request can free it. */
static int thumbnail(struct fetch_result *res) {
	struct fw89_picture *p;
	struct fw89_picture_options opts = {.max_width = 48, .max_height = 64};
	int ret = fw89_picture_open_from_memory(res->body, res->len, &opts, &p);
	if (ret)
		return ret;
	size_t bytes = p->width * p->height * sizeof(uint16_t);
	/* Keep small originals with the thumbnail for the full-screen viewer. */
	size_t keep = res->len <= 24 * 1024 ? res->len : 0;
	struct fw89_thumbnail *thumb = malloc(sizeof(*thumb) + bytes + keep);
	if (thumb) {
		thumb->w = p->width;
		thumb->h = p->height;
		memcpy(thumb->pixels, p->pixels, bytes);
		memcpy((char *)thumb->pixels + bytes, res->body, keep);
	}
	fw89_picture_close(p);
	free(res->body);
	res->body = (char *)thumb;
	res->len = thumb ? sizeof(*thumb) + bytes + keep : 0;
	return thumb ? 0 : -ENOMEM;
}

static void shot_tick(void *ctx) {
	struct market *m = ctx;
	struct fetch_progress p;
	fetch_get(m->background, &p);
	if (!p.finished)
		return;
	struct fetch_result res;
	int err = fetch_finish(m->background, &res);
	m->background = NULL;
	stop_background(m);
	m->thumb_tried |= 1u << m->thumb_index;
	if (err)
		free(res.body);
	else {
		const struct fw89_thumbnail *thumb = (void *)res.body;
		m->gallery.pictures[m->thumb_index] = thumb;
		m->png_size[m->thumb_index] =
		        res.len - sizeof(*thumb) - thumb->w * thumb->h * sizeof(uint16_t);
		fw89_screen_rebuild(m->details);
	}
	load_shots(m);
}

static void load_shots(struct market *m) {
	if (!m->details || m->background || !m->front || m->request)
		return;
	unsigned slots = fw89_theme_size(FW89_SIZE_SCREEN_W) < 200 ? 2 : 3;
	unsigned first = m->gallery.selected / slots * slots;
	for (unsigned i = first; i < first + slots && i < m->gallery.count; i++) {
		if (m->thumb_tried & (1u << i))
			continue;
		struct url url;
		if (market_endpoint_request(&url, &m->endpoint, m->item->shots[i]))
			continue;
		int err;
		m->thumb_index = i;
		m->background = fetch_transform(&url, 80, &err, thumbnail);
		if (m->background)
			m->poll = fw89_app_listen(m->app, shot_tick, m);
		if (m->background && m->poll > 0)
			fetch_watch(m->background, fw89_app_post, m->poll);
		if (m->poll <= 0)
			stop_background(m);
		break;
	}
}

static bool detail_key(fw89_screen *s, const struct fw89_key *k) {
	struct market *m = state(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (m->owner == s || m->streaming) /* its progress is open: only Cancel and END */
		return true;
	unsigned n = m->gallery.count;
	if (n && (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT)) {
		m->gallery.selected =
		        (m->gallery.selected + (k->role == FW89_KEY_ROLE_RIGHT ? 1 : n - 1)) % n;
		m->reveal = true;
		fw89_screen_rebuild(s);
		load_shots(m);
		return true;
	}
	if (k->role != FW89_KEY_ROLE_SOFT_LEFT && k->role != FW89_KEY_ROLE_CENTER)
		return false;
	m->bundle = false;
	if (n && k->role == FW89_KEY_ROLE_CENTER) {
		stop_background(m);
		transfer(s, PREVIEW, m->gallery.selected);
	} else
		options(s);
	return true;
}

static const char *channel_text(const struct market *m, const struct catalog_item *i) {
	return fw89_tr(i->filename ? "market.one_off" : channels[m->channel]);
}

static void build_detail(fw89_screen *s) {
	struct market *m = state(s);
	const struct catalog_item *i = m->item;
	const char *name = item_name(i);
	char text[1200], have[112], size[24], apps[64] = "";
	bool fits =
	        fw89_text_part_width(FW89_TEXT_TITLE, name, strlen(name)) <=
	        (fw89_theme_size(FW89_SIZE_SCREEN_W) - 2 * fw89_theme_size(FW89_SIZE_SIDE_PADDING)) *
	                (wide() ? 2 : 3) / 3;
	if (strcmp(i->file.version, fw89_build_commit()))
		you_have(m, have, sizeof(have));
	else
		snprintf(have, sizeof(have), "%s", fw89_tr("market.current"));
	if (i->bundle.url) {
		fw89_format_size(size, sizeof(size), i->bundle.size);
		snprintf(apps, sizeof(apps), "%s · %s\n", fw89_tr("market.bundle"), size);
	}
	fw89_format_size(size, sizeof(size), i->file.size);
	bool above = fits && wide();
	snprintf(text, sizeof(text), "%.200s%s%s%s%s\n%s\n\n%s · %s\n%s%s%s", fits ? "" : name,
	        fits ? "" : "\n", above ? "" : i->file.version, above ? "" : " · ", channel_text(m, i),
	        have, fw89_tr("market.firmware"), size, apps, *i->description ? "\n" : "",
	        i->description);
	fw89_title_data(s, fits ? name : i->file.version);
	if (above)
		fw89_screen_set_title_badge(s, i->file.version);
	fw89_textview(s, text);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void detail_build(fw89_screen *s) {
	struct market *m = state(s);
	if (m->builds) {
		build_detail(s);
		return;
	}
	struct catalog_item *i = m->item;
	char size[24], bundle[128] = "", shots[96] = "", version[112];
	fw89_format_size(size, sizeof(size), i->file.size);
	bool long_title =
	        fw89_text_part_width(FW89_TEXT_TITLE, i->file.title, strlen(i->file.title)) >
	        fw89_theme_size(FW89_SIZE_SCREEN_W) - 2 * fw89_theme_size(FW89_SIZE_SIDE_PADDING);
	fw89_title_data(s, i->file.title);
	const char *heading = long_title ? i->file.title : "";
	if (m->local && *m->local->version && strcmp(m->local->version, i->file.version))
		snprintf(version, sizeof(version), "%s → %s", m->local->version, i->file.version);
	else
		snprintf(version, sizeof(version), "%s", i->file.version);
	if (i->nshots)
		snprintf(shots, sizeof(shots), "\n\n%s   %s%u/%u%s", fw89_tr("market.shots"),
		        i->nshots > 1 ? "< " : "", m->gallery.selected + 1, i->nshots,
		        i->nshots > 1 ? " >" : "");
	if (i->bundle.url) {
		char bytes[24];
		fw89_format_size(bytes, sizeof(bytes), i->bundle.size);
		snprintf(bundle, sizeof(bundle), "%s · %s\n", fw89_tr("market.bundle"), bytes);
	}
	if (i->newer_sdk)
		snprintf(bundle, sizeof(bundle), "%s SDK %.11s\n", fw89_tr("market.needs_core"),
		        i->newer_sdk);
	size_t len = strlen(heading) + strlen(version) + strlen(shots) + strlen(size) +
	             strlen(i->release) + strlen(bundle) + strlen(i->description) + 16;
	char *text = malloc(len);
	if (text) {
		snprintf(text, len, "%s%s%s · %s\n%s%s%s\n%s%s", heading, long_title ? "\n" : "", version,
		        size, i->release, *i->release ? "\n" : "", bundle, i->description, shots);
		fw89_textview(s, text);
		if (i->nshots)
			fw89_textview_gallery(s, &m->gallery, m->reveal);
		m->reveal = false;
		free(text);
	} else
		fw89_textview(s, fw89_tr("ui.no_memory"));
	bool locked = !i->file.url && m->local && m->local->flasher_only && !runnable(m);
	fw89_screen_set_softkeys(s, locked ? NULL : fw89_tr("ui.options"),
	        locked      ? FW89_ICON_NONE
	        : i->nshots ? FW89_ICON_IMAGES
	                    : FW89_ICON_CHECK,
	        fw89_tr("ui.back"));
}

static const struct fw89_screen_definition detail = {
        .id = "market-detail", .key = detail_key, .build = detail_build, .destroy = leave};

static void add_row(
        struct market *m, struct catalog_item *remote, struct fw89_store_package *local) {
	unsigned index = m->total++;
	if (index / PAGE == m->page - 1)
		m->rows[m->count++] = (struct app_row){remote, local};
}

/* The builds of one channel, newest first. have: how many are newer than the phone's. */
static void collect_builds(struct market *m) {
	m->have = 0;
	for (struct market_page *p = m->pages; p; p = p->next)
		for (unsigned i = 0; p->channel == m->channel && i < p->catalog.count; i++) {
			struct catalog_item *item = &p->catalog.items[i];
			if (!m->have && !item->filename && !strcmp(item->file.version, fw89_build_commit()))
				m->have = m->total;
			add_row(m, item, NULL);
		}
}

static void collect_rows(struct market *m, int n) {
	m->count = m->total = m->upgrades = 0;
	if (m->builds) {
		collect_builds(m);
		return;
	}
	/* Partition before paging, preserving catalog order within each group. */
	for (unsigned pass = m->installed ? 0 : 1; pass < 2; pass++) {
		for (struct market_page *p = m->pages; p; p = p->next)
			for (unsigned i = 0; i < p->catalog.count; i++) {
				struct catalog_item *item = &p->catalog.items[i];
				struct fw89_store_package *local = lookup(m->packages, n, item->file.name);
				if (listed(m, m->query, item, local != NULL, m->installed) &&
				        upgrade(local, item) == (pass == 0))
					add_row(m, item, local);
			}
		if (!pass)
			m->upgrades = m->total;
	}
}

static void build_row(const struct market *m, unsigned n, struct fw89_row *r) {
	const struct catalog_item *i = m->rows[n].remote;
	const char *mark = i->filename                                     ? "market.one_off"
	                   : !strcmp(i->file.version, fw89_build_commit()) ? "market.installed_build"
	                   : (m->page - 1) * PAGE + n < m->have            ? "market.new"
	                                                                   : NULL;
	r->label = i->filename ? i->filename : *i->release ? i->release : i->file.version;
	r->label_scrolls = true;
	r->kind = FW89_ROW_DOUBLE;
	if (wide()) {
		r->tail = FW89_ROW_TAIL_VALUE;
		r->value = i->file.version;
		if (mark)
			r->second_line = fw89_tr(mark);
		else
			r->kind = FW89_ROW_SINGLE;
		return;
	}
	static char line[80];
	snprintf(line, sizeof(line), "%s%s%s", i->file.version, mark ? " · " : "",
	        mark ? fw89_tr(mark) : "");
	r->second_line = line;
	r->second_line_scrolls = true;
}

static void list_row(fw89_screen *s, unsigned n, struct fw89_row *r) {
	struct market *m = state(s);
	if (n >= m->count) {
		bool previous = m->page > 1 && n == m->count;
		r->label = fw89_tr(previous ? "market.previous" : "market.next");
		r->icon = previous ? FW89_ICON_CARET_LEFT : FW89_ICON_CARET_RIGHT;
		static char page[32];
		snprintf(page, sizeof(page), "%u/%u", previous ? m->page - 1 : m->page + 1,
		        (m->total + PAGE - 1) / PAGE);
		if (!m->next_page) {
			r->tail = FW89_ROW_TAIL_VALUE;
			r->value = page;
		}
		return;
	}
	if (m->builds) {
		build_row(m, n, r);
		return;
	}
	struct catalog_item *i = m->rows[n].remote;
	struct fw89_store_package *p = m->rows[n].local;
	r->label_scrolls = true;
	r->label = i->file.title;
	r->icon = i->icon;
	if (wide()) {
		r->tail = FW89_ROW_TAIL_VALUE;
		r->value = p ? p->version : i->file.version;
	}
	if (upgrade(p, i))
		r->tail = FW89_TAIL_UPDATE;
}

/* Why the list has no rows. */
static const char *empty_text(const struct market *m, bool unknown) {
	if (unknown && m->installed)
		return "store.busy";
	if (m->builds)
		return "market.no_builds";
	if (*m->query)
		return "market.empty";
	if (m->installed)
		return m->games ? "market.no_games" : "market.no_apps";
	for (const struct market_page *p = m->pages; p; p = p->next)
		for (unsigned i = 0; i < p->catalog.count; i++)
			if (p->catalog.items[i].game == m->games)
				return m->games ? "market.all_games_installed" : "market.all_installed";
	return "market.empty";
}

static void job_over(void *ctx) {
	struct market *m = ctx;
	if (fw89_store_running())
		return;
	fw89_timer_stop(m->job_wait);
	m->job_wait = 0;
	if (m->list)
		fw89_screen_rebuild(m->list);
}

/* The rows, from what is installed now. How many packages that is, or a negative errno. */
static int read_rows(struct market *m) {
	int n = 0;
	if (!m->builds) {
		struct fw89_store_package *packages = NULL;
		n = local_packages(m, &packages);
		if (packages != m->packages) {
			free(m->packages);
			m->packages = packages;
		}
		m->npackages = n > 0 ? n : 0;
	}
	collect_rows(m, n);
	if (!m->count && m->page > 1) {
		m->page = m->total ? (m->total - 1) / PAGE + 1 : 1;
		collect_rows(m, n);
	}
	return n;
}

static void list_build(fw89_screen *s) {
	struct market *m = state(s);
	int n = read_rows(m);
	bool unknown = false;
	if (!m->builds) {
		if (fw89_store_running()) {
			unknown = !m->packages;
			if (m->job_wait <= 0)
				m->job_wait = fw89_timer_start_repeating(m->app, 300, job_over, m);
		}
		fw89_title_tabs(s,
		        fw89_tr(*m->query  ? "market.available"
		                : m->games ? "market.games"
		                           : "market.applications"),
		        fw89_tr("market.installed"), m->installed);
		if (*m->query)
			fw89_list_set_path_line(s, m->query);
	} else
		fw89_title_tabs(
		        s, fw89_tr(channels[STABLE]), fw89_tr(channels[TESTING]), m->channel == TESTING);
	if (n < 0)
		fw89_screen_set_empty_message(s, FW89_ICON_WARNING, fw89_tr("ui.no_memory"), NULL);
	else if (m->count)
		fw89_screen_set_list(s,
		        m->count + (m->page > 1) + (m->page * PAGE < m->total || m->next_page),
		        m->builds ? FW89_ROW_MIXED : FW89_ROW_DENSE, list_row, 0);
	else
		fw89_screen_set_empty_message(s,
		        !m->builds && *m->query ? FW89_ICON_MAGNIFYING_GLASS_MINUS : FW89_ICON_GLOBE,
		        fw89_tr(empty_text(m, unknown)), NULL);
	fw89_screen_set_softkeys(s, m->builds ? NULL : fw89_tr("ui.options"),
	        m->count ? FW89_ICON_CHECK : FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void first_row(fw89_screen *s) {
	fw89_screen_rebuild(s);
	if (state(s)->count)
		fw89_list_set_focused_row(s, 0);
}

static void extend(fw89_screen *s, bool installed, unsigned page) {
	struct market *m = state(s);
	clear_pages(&m->loading);
	m->extending = true;
	m->wanted_installed = installed;
	m->wanted_page = page;
	struct fw89_store_package *packages = NULL;
	int n = local_packages(m, &packages);
	m->matched = count_listed(m, m->query, m->pages, packages, n, installed);
	if (packages != m->packages)
		free(packages);
	browse(m, s, m->next_page, m->query);
}

static void list_select(fw89_screen *s, unsigned row) {
	struct market *m = state(s);
	if (row >= m->count) {
		if (m->page > 1 && row == m->count)
			m->page--;
		else if (m->next_page && m->total < (m->page + 1) * PAGE) {
			extend(s, m->installed, m->page + 1);
			return;
		} else
			m->page++;
		first_row(s);
		return;
	}
	m->local = m->rows[row].local;
	m->item = m->rows[row].remote;
	m->gallery.count = m->item->nshots;
	m->details = fw89_screen_push(m->app, &detail, NULL);
	if (!m->details)
		fw89_error_show(fw89_tr("ui.no_memory"));
	else
		load_shots(m);
}

static void edit(struct market *m);

static void restore_catalog(struct market *m) {
	clear_list(m);
	m->pages = m->cached;
	m->cached = NULL;
	m->query[0] = 0;
	m->return_to_catalog = false;
	m->installed = m->cached_installed;
	m->page = m->cached_page;
	m->next_page = m->cached_next;
	if (m->list)
		fw89_screen_rebuild(m->list);
	else
		m->list = fw89_screen_push(m->app, &results, NULL);
	if (!m->list) {
		m->cached = m->pages;
		m->pages = NULL;
		fw89_error_show(fw89_tr("ui.no_memory"));
	} else if (m->count)
		fw89_list_set_focused_row(m->list, m->cached_row < m->count ? m->cached_row : 0);
}

static void list_option(fw89_screen *s, int index) {
	struct market *m = state(s);
	if (index == 0)
		edit(m);
	else if (index == 1)
		browse(m, s, 1, m->query);
	else if (index == 2 && m->installed && m->upgrades && !*m->query) {
		if (fw89_store_running())
			failed(-EBUSY);
		else if (!fw89_store_available())
			fw89_error_show(fw89_tr("store.no_area"));
		else
			update_next(s, NULL);
	}
}

static void open_builds(struct market *m, fw89_screen *s, unsigned channel) {
	m->wanted_channel = channel;
	for (struct market_page *p = m->pages; m->list && p; p = p->next)
		if (p->channel == channel) {
			m->channel = channel;
			m->page = 1;
			first_row(m->list);
			return;
		}
	browse(m, s, 1, "");
	m->extending = m->list != NULL; /* keep the other channel's */
}

static bool list_key(fw89_screen *s, const struct fw89_key *k) {
	struct market *m = state(s);
	if (m->builds && k->type == FW89_KEY_PRESS && !m->request &&
	        (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT)) {
		open_builds(m, s, m->channel == STABLE ? TESTING : STABLE);
		return true;
	}
	if (m->builds || k->type != FW89_KEY_PRESS || m->timer > 0 || m->request)
		return false;
	if (*m->query && (k->code == FW89_KEY_CODE_HASH ||
	                         (m->return_to_catalog && k->role == FW89_KEY_ROLE_SOFT_RIGHT))) {
		if (m->cached)
			restore_catalog(m);
		else
			browse(m, s, 1, "");
		return true;
	}
	if (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT) {
		if (m->next_page && local_packages(m, NULL) > 0) {
			extend(s, !m->installed, 1);
			return true;
		}
		m->installed = !m->installed;
		m->page = 1;
		first_row(s);
		return true;
	}
	if (k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	const char *items[] = {
	        fw89_tr("market.search"), fw89_tr("files.refresh"), fw89_tr("market.update_all")};
	bool all = m->installed && m->upgrades && !*m->query && !m->next_page;
	fw89_sheet(s, fw89_tr("ui.options"), items, all ? 3 : 2, 0, list_option);
	return true;
}

static const struct fw89_screen_definition results = {.key = list_key,
        .id = "market-list",
        .build = list_build,
        .row_chosen = list_select,
        .destroy = leave};

static void keep_known(struct market *m, char *body, size_t len) {
	struct catalog_channels known;
	if (!body || fw89_catalog_channels(&known, body, len, fw89_device_model())) {
		free(body);
		return;
	}
	forget_known(m);
	m->known = known;
	m->known_body = body;
	guess_channel(m);
	if (m->channels)
		fw89_screen_rebuild(m->channels);
	if (m->found)
		fw89_screen_rebuild(m->found);
}

static void known_path(const struct market *m, char *path, size_t len) {
	snprintf(path, len, "/v1/%s/channels.json", m->platform);
}

static void channel_tick(void *ctx) {
	struct market *m = ctx;
	struct fetch_progress p;
	fetch_get(m->background, &p);
	if (!p.finished)
		return;
	struct fetch_result res;
	int err = fetch_finish(m->background, &res);
	m->background = NULL;
	stop_background(m);
	if (!err && res.status == 200 && !res.truncated && !res.incomplete)
		keep_known(m, res.body, res.len);
	else
		free(res.body);
}

/* The names of the builds. Without them a build goes by its commit. */
static void load_known(struct market *m) {
	char path[80];
	struct url url;
	int err;
	if (m->background || m->request)
		return;
	known_path(m, path, sizeof(path));
	if (!market_endpoint_request(&url, &m->endpoint, path))
		m->background = fetch_start(&url, 80, &err);
	if (m->background)
		m->poll = fw89_app_listen(m->app, channel_tick, m);
	if (m->background && m->poll > 0)
		fetch_watch(m->background, fw89_app_post, m->poll);
	if (m->poll <= 0)
		stop_background(m);
}

/* A request of the user's ends this one. */
static void name_builds(struct market *m) {
	if (!m->known_body && (m->channels || m->found))
		load_known(m);
}

static void open_channels(struct market *m) {
	m->left.stale = true;
	load_known(m);
	if (!fw89_screen_push(m->app, &updates, NULL)) {
		stop_background(m);
		fw89_error_show(fw89_tr("ui.no_memory"));
	}
}

/* Whether an approved update waits for its apps, with what is left of it in m->left. */
static bool unfinished(struct market *m) {
	char digest[65], channel[8];
	unsigned mode;
	if (updating(m)) {
		m->left.stale = true;
		return false;
	}
	if (!fw89_release_pending(digest, channel, &mode)) {
		*m->left.digest = 0;
		return false;
	}
	if (!m->left.stale && !strcmp(digest, m->left.digest))
		return true;
	m->left.stale = false;
	strcpy(m->left.digest, digest);
	*m->left.commit = 0;
	m->left.apps = 0;
	m->left.testing = !strcmp(channel, feeds[TESTING]);
	char *body;
	size_t len;
	struct fw89_release *update;
	struct fw89_offer offer;
	if (fw89_release_cached(&body, &len) || fw89_release_open(&update, body, len, &m->endpoint,
	                                                m->platform, channel, fw89_build_commit()))
		return true;
	snprintf(m->left.commit, sizeof(m->left.commit), "%s", fw89_release_commit(update));
	if (!fw89_release_check(update, mode, &offer))
		m->left.apps = offer.apps;
	fw89_release_free(update);
	return true;
}

enum {
	CAPTION,
	CHECK_UPDATE,
	CHANNEL,
	BUILDS,
	CONTINUE,
	CANCEL_UPDATE,
	RUNNING
};

static void updates_row(fw89_screen *s, unsigned row, struct fw89_row *r) {
	struct market *m = state(s);
	static char line[512];
	char build[80];
	r->kind = FW89_ROW_DOUBLE;
	r->second_line = line;
	r->second_line_scrolls = r->label_scrolls = true;
	switch (m->menu[row]) {
		case CAPTION:
			r->kind = FW89_ROW_NOTE;
			r->label = line;
			r->second_line = NULL;
			const char *name = fw89_release_running();
			if (m->menu[1] == RUNNING && (name || m->core.held)) {
				snprintf(line, sizeof(line), "%s",
				        name ? name
				             : build_text(m, m->offer.commit, !strcmp(m->feed, feeds[TESTING]),
				                       build));
				break;
			}
			if (m->menu[1] != CONTINUE) {
				you_have(m, line, sizeof(line));
				break;
			}
			snprintf(line, sizeof(line), "%s",
			        *m->left.commit ? build_text(m, m->left.commit, m->left.testing, build) : "");
			if (m->left.apps) {
				size_t n = strlen(line);
				snprintf(line + n, sizeof(line) - n, "\n%s %u", fw89_tr("market.left"),
				        m->left.apps);
			}
			if (*stuck) {
				size_t n = strlen(line);
				snprintf(line + n, sizeof(line) - n, "%s%s", n ? "\n" : "", stuck);
			}
			break;
		case CHECK_UPDATE:
			r->kind = FW89_ROW_SINGLE;
			r->icon = FW89_ICON_ARROWS_CLOCKWISE;
			r->label = fw89_tr("market.check");
			r->second_line = NULL;
			break;
		case CHANNEL:
			r->icon = FW89_ICON_TAG;
			r->label = fw89_tr("market.channel");
			r->second_line = fw89_tr(channels[m->testing]);
			r->tail = FW89_ROW_TAIL_ARROW;
			break;
		case CONTINUE:
			r->icon = FW89_ICON_ARROWS_CLOCKWISE;
			r->label = fw89_tr("market.continue");
			r->second_line = fw89_tr("market.continue_hint");
			break;
		case CANCEL_UPDATE:
			r->icon = FW89_ICON_X;
			r->label = fw89_tr("market.cancel");
			r->second_line = fw89_tr("market.cancel_hint");
			break;
		case RUNNING:
			r->icon = FW89_ICON_CLOCK;
			r->label = fw89_tr("market.running");
			r->second_line = fw89_tr("market.running_hint");
			break;
		default:
			r->icon = FW89_ICON_CLOCK;
			r->label = fw89_tr("market.all_builds");
			r->second_line = fw89_tr("market.all_builds_hint");
			r->tail = FW89_ROW_TAIL_ARROW;
	}
	if (!wide()) /* the whole text instead */
		r->icon = FW89_ICON_NONE;
}

static void job_ended(void *ctx) {
	struct market *m = ctx;
	if (updating(m))
		return;
	fw89_timer_stop(m->job_end);
	m->job_end = 0;
	fw89_screen_rebuild(m->channels);
}

static void updates_build(fw89_screen *s) {
	struct market *m = state(s);
	m->channels = s;
	bool pending = unfinished(m), running = update_runs(m);
	unsigned n = 0;
	if (updating(m) && m->job_end <= 0)
		m->job_end = fw89_timer_start_repeating(m->app, 1000, job_ended, m);
	if (!pending || *m->left.commit || *stuck)
		m->menu[n++] = CAPTION;
	if (running)
		m->menu[n++] = RUNNING;
	else if (pending) {
		m->menu[n++] = CONTINUE;
		m->menu[n++] = CANCEL_UPDATE;
	} else if (fw89_release_enabled()) {
		m->menu[n++] = CHECK_UPDATE;
		m->menu[n++] = CHANNEL;
	}
	m->menu[n++] = BUILDS;
	fw89_screen_set_title(s, fw89_tr(pending ? "market.unfinished" : "market.channels"));
	unsigned first = m->menu[0] == CAPTION;
	fw89_screen_set_list(s, n, FW89_ROW_MIXED, updates_row, first);
	if (m->menu[first] != m->first || fw89_list_focused_row(s) < first)
		fw89_list_set_focused_row(s, first);
	m->first = m->menu[first];
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void cancelled(fw89_screen *s, int ret, const char *why) {
	relinked(s, ret, why);
	fw89_toast_show(fw89_tr("market.cancelled"), FW89_ICON_CHECK);
}

static void cancel_update(fw89_screen *s, bool yes) {
	struct market *m = state(s);
	if (!yes)
		return;
	int ret = fw89_release_cancel();
	if (ret) {
		failed(ret);
		return;
	}
	forget_update(m);
	fw89_screen_rebuild(s);
	if (fw89_store_run(s, FW89_STORE_JOB_RELINK, "", cancelled))
		cancelled(s, 0, NULL);
}

/* One of a few, chosen on a screen of its own: the channel, what to install, or how. */
enum choice {
	CHOOSE_CHANNEL,
	CHOOSE_WHAT,
	CHOOSE_HOW
};
static const struct {
	const char *title, *const *names, *hints[3];
	unsigned count;
} choices[] = {
        [CHOOSE_CHANNEL] = {"market.channel", channels,
                {"market.stable_hint", "market.testing_hint"}, 2},
        [CHOOSE_WHAT] = {"market.what_title", modes,
                {"market.both_hint", "market.only_firmware_hint", "market.only_apps_hint"}, 3},
        [CHOOSE_HOW] = {"market.how_title", methods, {"market.direct_hint", "market.stage_hint"},
                2},
};

static unsigned choice_now(fw89_screen *s) {
	struct market *m = state(s);
	enum choice c = (uintptr_t)fw89_screen_data(s);
	return c == CHOOSE_CHANNEL ? m->testing : c == CHOOSE_WHAT ? m->shown_mode : m->disk;
}

static void choice_row(fw89_screen *s, unsigned row, struct fw89_row *r) {
	enum choice c = (uintptr_t)fw89_screen_data(s);
	r->label = fw89_tr(choices[c].names[row]);
	r->second_line = fw89_tr(choices[c].hints[row]);
	r->label_scrolls = r->second_line_scrolls = true;
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = row == choice_now(s);
}

static void choice_build(fw89_screen *s) {
	enum choice c = (uintptr_t)fw89_screen_data(s);
	fw89_screen_set_title(s, fw89_tr(choices[c].title));
	fw89_screen_set_list(s, choices[c].count, FW89_ROW_DOUBLE, choice_row, choice_now(s));
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void save_channel(struct market *m, bool testing) {
	fw89_settings *st;
	fw89_settings_open(&settings_def, &st);
	int err = st ? fw89_settings_set_string(st, UPDATE_CHANNEL, feeds[testing]) : -EIO;
	if (st)
		fw89_settings_close(st);
	if (err)
		fw89_error_show(fw89_tr("settings.save_failed"));
	else {
		m->testing = testing;
		m->picked = true;
	}
}

static void choice_select(fw89_screen *s, unsigned row) {
	struct market *m = state(s);
	enum choice c = (uintptr_t)fw89_screen_data(s);
	bool same = row == choice_now(s);
	if (c == CHOOSE_CHANNEL && !(same && m->picked))
		save_channel(m, row == TESTING);
	if (c == CHOOSE_HOW)
		m->disk = row;
	fw89_screen_pop(s);
	if (same || c != CHOOSE_WHAT)
		return;
	if (updating(m))
		failed(-EBUSY);
	else if (m->release) {
		m->mode = row;
		m->action = PLAN;
		m->needs_core = false;
		evaluate(m->found);
		/* What was chosen can't be had: the caption with the reason may be out of sight. */
		if (m->found && m->shown_mode != row && m->note) {
			fw89_list_set_focused_row(m->found, 1);
			fw89_error_show(fw89_tr(m->note));
		}
	} else
		check_release(m->found, row, m->feed);
}

static void choice_closed(fw89_screen *s) {
	state(s)->choosing = false;
}

static const struct fw89_screen_definition choice = {.id = "market-choice",
        .build = choice_build,
        .row_chosen = choice_select,
        .destroy = choice_closed};

static void open_choice(struct market *m, enum choice c) {
	m->choosing = fw89_screen_push(m->app, &choice, (void *)(uintptr_t)c) != NULL;
	if (!m->choosing)
		fw89_error_show(fw89_tr("ui.no_memory"));
}

static void show_running(fw89_screen *s) {
	struct market *m = state(s);
	if (!fw89_release_show(s, updated))
		return;
	if (m->core.timer > 0)
		fw89_error_show(fw89_tr("store.busy"));
	else if (m->core.due)
		ask_core(m);
	else
		fw89_screen_rebuild(s);
}

static void updates_select(fw89_screen *s, unsigned row) {
	struct market *m = state(s);
	switch (m->menu[row]) {
		case CHECK_UPDATE:
			check_release(s, FW89_UPDATE_SYSTEM, NULL);
			break;
		case CHANNEL:
			open_choice(m, CHOOSE_CHANNEL);
			break;
		case CONTINUE:
			fw89_release_schedule();
			check_release(s, FW89_UPDATE_SYSTEM, NULL);
			break;
		case RUNNING:
			show_running(s);
			break;
		case CANCEL_UPDATE:
			if (fw89_store_running()) {
				failed(-EBUSY);
				break;
			}
			fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_WARNING,
			                            .tone = FW89_DIALOG_WARNING,
			                            .title = fw89_tr("market.cancel_ask"),
			                            .text = fw89_tr("market.cancel_warning"),
			                            .accept_label = fw89_tr("alarm.yes"),
			                            .dismiss_label = fw89_tr("alarm.no"),
			                            .answered = cancel_update});
			break;
		case BUILDS:
			m->builds = true;
			open_builds(m, s, m->testing);
			break;
		default:
			break;
	}
}

static const struct fw89_screen_definition updates = {.id = "market-updates",
        .build = updates_build,
        .row_chosen = updates_select,
        .destroy = leave};

/* An update that was found: what it is, and the two choices there are. */
enum {
	FOUND_CAPTION,
	INSTALL_NOW,
	WHAT,
	HOW
};

/* Whether the phone's build is one of the other channel only: nothing says which of the two is newer. */
static bool other_channel(const struct market *m) {
	return own_channels(m) == 1u << !!strcmp(m->feed, feeds[TESTING]);
}

static void found_caption(struct market *m, char *buf, size_t len) {
	char build[80], have[112];
	const struct fw89_offer *o = &m->shown;
	you_have(m, have, sizeof(have));
	if (o->core_bytes)
		build_text(m, o->commit, !strcmp(m->feed, feeds[TESTING]), build);
	else
		snprintf(build, sizeof(build), "%s %u", fw89_tr("market.app_count"), o->apps);
	int n = snprintf(buf, len, "%s\n%s\n", build, have);
	if (o->core_bytes && other_channel(m))
		n += snprintf(buf + n, len - n, "%s\n", fw89_tr("market.other_channel"));
	if (m->note)
		n += snprintf(buf + n, len - n, "%s\n", fw89_tr(m->note));
	if (*o->removed)
		n += snprintf(buf + n, len - n, "%s %s\n", fw89_tr("market.removing"), o->removed);
	snprintf(buf + n, len - n, "%s", fw89_tr(o->core_bytes ? "market.restart" : "market.closing"));
}

static void found_row(fw89_screen *s, unsigned row, struct fw89_row *r) {
	struct market *m = state(s);
	static char text[1024];
	r->kind = FW89_ROW_DOUBLE;
	r->label_scrolls = r->second_line_scrolls = true;
	switch (m->menu[row]) {
		case FOUND_CAPTION:
			r->kind = FW89_ROW_NOTE;
			found_caption(m, text, sizeof(text));
			r->label = text;
			break;
		case INSTALL_NOW: {
			char size[24];
			fw89_format_size(size, sizeof(size), m->shown.bytes);
			snprintf(text, sizeof(text), "%s %s", fw89_tr("market.to_download"), size);
			r->icon = FW89_ICON_ARROWS_CLOCKWISE;
			r->label = fw89_tr("market.install_now");
			r->second_line = text;
			break;
		}
		case WHAT:
			r->kind = FW89_ROW_SINGLE;
			r->icon = FW89_ICON_SQUARES_FOUR;
			r->label = fw89_tr(modes[m->shown_mode]);
			r->tail = FW89_ROW_TAIL_ARROW;
			break;
		default:
			r->kind = FW89_ROW_SINGLE;
			r->icon = FW89_ICON_GEAR_SIX;
			r->label = fw89_tr(methods[m->disk]);
			r->tail = FW89_ROW_TAIL_ARROW;
	}
	if (!wide())
		r->icon = FW89_ICON_NONE;
}

static void found_build(fw89_screen *s) {
	struct market *m = state(s);
	const struct fw89_offer *o = &m->shown;
	fw89_screen_set_title(
	        s, fw89_tr(o->core_bytes && other_channel(m) ? "market.newest" : "market.found"));
	if (wide())
		fw89_screen_set_title_badge(s, fw89_tr(channels[!strcmp(m->feed, feeds[TESTING])]));
	unsigned n = 0;
	m->menu[n++] = FOUND_CAPTION;
	m->menu[n++] = INSTALL_NOW;
	/* Nothing to choose between when only the one or the other has changed. */
	if (m->shown_mode != FW89_UPDATE_SYSTEM || (o->core_bytes && (o->changes || *o->removed)))
		m->menu[n++] = WHAT;
	m->menu[n++] = HOW;
	fw89_screen_set_list(s, n, FW89_ROW_MIXED, found_row, 1);
	fw89_screen_set_softkeys(
	        s, NULL, FW89_ICON_CHECK, fw89_tr(update_runs(m) ? "ui.back" : "ui.cancel"));
	if (!m->known_body)
		load_known(m);
}

static void found_select(fw89_screen *s, unsigned row) {
	struct market *m = state(s);
	if (m->menu[row] == WHAT)
		open_choice(m, CHOOSE_WHAT);
	else if (m->menu[row] == HOW)
		open_choice(m, CHOOSE_HOW);
	else if (m->menu[row] == INSTALL_NOW) {
		if (update_runs(m))
			show_running(s);
		else if (updating(m))
			failed(-EBUSY);
		else if (!m->release) /* the last attempt used it up */
			check_release(s, m->shown_mode, m->feed);
		else {
			m->mode = m->shown_mode;
			m->offer = m->shown;
			m->continuing = false;
			install_shown(s);
		}
	}
}

static const struct fw89_screen_definition found = {
        .id = "market-release", .build = found_build, .row_chosen = found_select, .destroy = leave};

static void search(void *ctx) {
	struct market *m = ctx;
	m->timer = 0;
	if (!*m->requested && m->cached)
		restore_catalog(m);
	else if (!m->list || strcmp(m->query, m->requested))
		browse(m, m->list ? m->list : m->home, 1, m->requested);
}

static bool search_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct market *m = state(s);
	if (m->request) {
		*why = fw89_tr("market.busy");
		return false;
	}
	m->timer = fw89_timer_start_once(m->app, 1, search, m);
	if (m->timer <= 0) {
		*why = fw89_tr("ui.no_memory");
		return false;
	}
	snprintf(m->requested, sizeof(m->requested), "%s", text);
	return true;
}

static void edit(struct market *m) {
	struct fw89_editor_definition ed = {.title = fw89_tr("market.search"),
	        .text = m->query,
	        .extension = "",
	        .max_characters = MARKET_QUERY_MAX,
	        .done = search_done};
	fw89_market_search(m->app, &ed);
}

static bool endpoint_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	*why = save_endpoint(state(s), text);
	return !*why;
}

static void settings_row(fw89_screen *s, unsigned row, struct fw89_row *r) {
	r->label = fw89_tr(row ? "market.url_reset" : "market.url");
	r->second_line = row ? MARKET_DEFAULT_URL : state(s)->address;
	r->second_line_scrolls = true;
	r->icon = row ? FW89_ICON_ARROWS_CLOCKWISE : FW89_ICON_GLOBE;
}

static void settings_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("settings.name"));
	fw89_screen_set_list(s, 2, FW89_ROW_DOUBLE, settings_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void settings_select(fw89_screen *s, unsigned row) {
	struct market *m = state(s);
	if (row) {
		const char *why = save_endpoint(m, MARKET_DEFAULT_URL);
		if (why)
			fw89_error_show(why);
		else {
			fw89_screen_rebuild(s);
			fw89_list_set_focused_row(s, 0);
		}
		return;
	}
	struct fw89_editor_definition ed = {.title = fw89_tr("market.url"),
	        .text = m->address,
	        .extension = "",
	        .max_characters = URL_MAX,
	        .done = endpoint_done};
	if (!fw89_editor_push(m->app, &ed, NULL))
		fw89_error_show(fw89_tr("ui.no_memory"));
}

static const struct fw89_screen_definition settings = {
        .id = "market-settings", .build = settings_build, .row_chosen = settings_select};

static bool upload_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct market *m = state(s);
	if (m->request) {
		*why = fw89_tr("market.busy");
		return false;
	}
	text += strspn(text, " \r\n\t");
	m->description = text;
	m->path[0] = 0;
	m->action = UPLOAD;
	start(m, m->home, LOGS_PATH, 0);
	m->description = NULL;
	return true;
}

static void upload_confirmed(fw89_screen *s, bool yes) {
	struct market *m = state(s);
	struct fw89_editor_definition ed = {.title = fw89_tr("market.description"),
	        .kind = FW89_EDITOR_PROSE | FW89_EDITOR_OPTIONAL,
	        .max_characters = 256,
	        .done = upload_done};
	if (yes && !fw89_editor_push(m->app, &ed, NULL))
		fw89_error_show(fw89_tr("ui.no_memory"));
}

static void home_row(fw89_screen *s, unsigned n, struct fw89_row *r) {
	static const char *const keys[] = {"market.applications", "market.games", "market.search",
	        "market.updates", "market.upload", "settings.name"};
	static const unsigned icons[] = {FW89_ICON_SQUARES_FOUR, FW89_ICON_GAME_CONTROLLER,
	        FW89_ICON_MAGNIFYING_GLASS_PLUS, FW89_ICON_DEVICE_MOBILE, FW89_ICON_ARROW_UP,
	        FW89_ICON_GEAR_SIX};
	r->label_scrolls = true;
	r->label = fw89_tr(keys[n]);
	r->icon = icons[n];
	if (!strcmp(state(s)->platform, "sgold2-240x320"))
		r->tail = FW89_ROW_TAIL_ARROW;
}

static void home_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("market.name"));
	fw89_screen_set_list(s, 6, FW89_ROW_SINGLE, home_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

/* One catalog serves both categories. */
static void open_category(struct market *m, fw89_screen *s, bool games) {
	m->games = games;
	if (!m->cached) {
		browse(m, s, 1, "");
		return;
	}
	if (m->cached_games != games) {
		m->cached_page = 1;
		m->cached_row = 0;
		m->cached_installed = false;
	}
	restore_catalog(m);
	if (m->list && !m->installed && m->next_page && m->total < PAGE)
		extend(m->list, false, 1);
}

static void home_select(fw89_screen *s, unsigned row) {
	struct market *m = state(s);
	m->builds = m->installed = false;
	if (row < 2) {
		open_category(m, s, row == 1);
	} else if (row == 2) {
		edit(m);
	} else if (row == 3) {
		open_channels(m);
	} else if (row == 4) {
		char message[URL_MAX + 256];
		snprintf(message, sizeof(message), "%s\n\n%s%s", fw89_tr("market.upload_confirm"),
		        m->address, LOGS_PATH);
		fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_WARNING,
		                            .tone = FW89_DIALOG_WARNING,
		                            .title = fw89_tr("market.upload"),
		                            .subject = m->endpoint.host,
		                            .text = message,
		                            .accept_label = fw89_tr("market.upload"),
		                            .dismiss_label = fw89_tr("ui.cancel"),
		                            .answered = upload_confirmed});
	} else if (!fw89_screen_push(m->app, &settings, NULL)) {
		fw89_error_show(fw89_tr("ui.no_memory"));
	}
}

static const struct fw89_screen_definition home = {
        .id = "market", .build = home_build, .row_chosen = home_select, .destroy = leave};

static int create(fw89_app *app) {
	struct market *m = calloc(1, sizeof(*m));
	if (!m)
		return -ENOMEM;
	m->app = app;
	m->front = true;
	load_endpoint(m);
#ifdef FW89_SGOLD_FULL
	m->platform = "sgold";
#else
	const char *model = fw89_device_model();
	m->platform =
	        !strcmp(model, "E71") || !strcmp(model, "EL71") ? "sgold2-240x320" : "sgold2-132x176";
#endif
	fw89_app_set_data(app, m);
	m->home = fw89_screen_push(app, &home, NULL);
	if (!m->home) {
		fw89_app_set_data(app, NULL);
		free(m);
		return -ENOMEM;
	}
	return 0;
}

static void paused(fw89_app *app) {
	((struct market *)fw89_app_data(app))->front = false;
}

static void resumed(fw89_app *app) {
	struct market *m = fw89_app_data(app);
	m->front = true;
	if (m->preview_due)
		show_preview(m);
	else if (m->details)
		load_shots(m);
}

static void destroy(fw89_app *app) {
	struct market *m = fw89_app_data(app);
	if (!m)
		return;
	stop(m);
	if (m->pending_install)
		release_install(m, false);
	if (m->core.held)
		give_up(m);
	stop_background(m);
	forget_known(m);
	fw89_release_free(m->release);
	clear_pages(&m->cached);
	clear_list(m);
	free(m->packages);
	fw89_timer_stop(m->job_wait);
	fw89_timer_stop(m->job_end);
	if (m->preview[0])
		unlink(m->preview);
	free(m);
}

const struct fw89_app_definition fw89_app_market = {.id = "market",
        .name = "market.name",
        .status_line = "market.status",
        .icon = FW89_ICON_TAG,
        .open = continue_release,
        .create = create,
        .pause = paused,
        .resume = resumed,
        .destroy = destroy};
