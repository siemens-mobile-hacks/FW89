/* SPDX-License-Identifier: MIT */
/* The FW89 catalog, firmware feeds and their downloads (doc/market.md). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fw89/fw89.h>
#include <fw89/system/catalog.h>
#include <fw89/system/download.h>
#include <fw89/system/store.h>
#include <fw89/system/release.h>
#include <fw89/system/update.h>
#include <fw89/system/fetch.h>

#include "endpoint.h"

#define PAGE      10
#define LOGS_PATH "/v1/logs"

enum {
	STORE_URL = 1
};
static const struct fw89_setting settings_keys[] = {
        {.id = STORE_URL, .type = FW89_SETTING_STR, .name = "url", .max = URL_MAX + 1},
};
static const struct fw89_settings_def settings_def = {"market", 1, settings_keys, 1};

enum action {
	BROWSE,
	SAVE,
	INSTALL,
	INSTALL_RAM,
	PREVIEW,
	UPLOAD,
	PLAN,
	EXPORTS,
	CORE
};
static const char *const channels[] = {"market.stable", "market.history", "market.testing",
        "market.test_history", "market.one_off"};
static const char *const feeds[] = {
        "stable/latest", "stable/history", "testing/latest", "testing/history", "one-offs"};

struct market {
	fw89_app *app;
	fw89_screen *owner, *list, *home, *details, *channels;
	struct fw89_device device;
	const char *platform;
	struct url endpoint;
	char address[URL_MAX + 1];
	struct catalog catalog;
	struct catalog_item *item;
	char *body;
	unsigned page, pending;
	int channel;
	char query[60], requested[60], path[DOWNLOAD_PATH], preview[DOWNLOAD_PATH];
	fw89_timer *timer;
	fetch *request;
	void *download;
	struct fw89_download_buffer ram;
	enum action action;
	bool bundle, firmware, pending_install;
	bool front, preview_due, continuing, needs_core;
	struct fw89_release *release;
	struct fw89_offer offer;
	unsigned mode;
	char feed[8];
};

static const struct fw89_screen_def results, detail, updates;
static void browse(struct market *m, fw89_screen *s, unsigned page, const char *query);
static void transfer(fw89_screen *s, enum action action, unsigned shot);

static struct market *state(fw89_screen *s) {
	return fw89_app_data(fw89_screen_app(s));
}

static void load_endpoint(struct market *m) {
	char text[URL_MAX + 1] = "";
	fw89_settings *st = fw89_settings_open(&settings_def);
	if (st) {
		fw89_settings_get_str(st, STORE_URL, text, sizeof(text));
		fw89_settings_close(st);
	}
	if (market_endpoint_parse(&m->endpoint, text))
		market_endpoint_parse(&m->endpoint, MARKET_DEFAULT_URL);
	url_text(&m->endpoint, m->address, sizeof(m->address));
}

static const char *save_endpoint(struct market *m, const char *text) {
	struct url base;
	if (market_endpoint_parse(&base, text))
		return fw89_tr("market.url_invalid");
	char address[URL_MAX + 1];
	url_text(&base, address, sizeof(address));
	fw89_settings *st = fw89_settings_open(&settings_def);
	if (!st)
		return fw89_tr("settings.save_failed");
	int err = fw89_settings_set_str(
	        st, STORE_URL, strcmp(address, MARKET_DEFAULT_URL) ? address : "");
	fw89_settings_close(st);
	if (err)
		return fw89_tr("settings.save_failed");
	m->endpoint = base;
	strcpy(m->address, address);
	return NULL;
}

static void clear_list(struct market *m) {
	free(m->body);
	free(m->catalog.items);
	m->catalog = (struct catalog){0};
	m->body = NULL;
	m->item = NULL;
}

static void stop(struct market *m) {
	if (m->request)
		fetch_drop(m->request);
	m->request = NULL;
	m->download = NULL;
	fw89_timer_stop(m->timer);
	m->timer = NULL;
	m->owner = NULL;
}

static void cancel(fw89_screen *s) {
	stop(state(s));
}

/* Until confirmation the Store owns the verified archive. */
static void release_install(struct market *m, bool handed_off) {
	if (!handed_off) {
		if (m->ram.data)
			free(m->ram.data);
		else if (m->path[0])
			unlink(m->path);
	}
	m->ram = (struct fw89_download_buffer){0};
	m->path[0] = 0;
	m->pending_install = false;
}

static void leave(fw89_screen *s) {
	struct market *m = state(s);
	if (m->owner == s)
		stop(m);
	if (m->pending_install)
		release_install(m, false);
	if (s == m->channels)
		m->channels = NULL;
	if (s == m->details)
		m->details = NULL;
	if (s == m->list) {
		m->list = NULL;
		clear_list(m);
	}
}

static void receive(struct market *m, char *body, size_t len) {
	struct catalog next;
	if (fw89_catalog_read(&next, body, len, m->platform, m->device.model, m->channel >= 0)) {
		free(body);
		fw89_error(fw89_tr("market.invalid"));
		return;
	}
	clear_list(m);
	m->body = body;
	m->catalog = next;
	m->page = m->pending;
	strcpy(m->query, m->requested);
	if (m->list) {
		fw89_screen_rebuild(m->list);
		fw89_list_set_focus(m->list, 0);
	} else {
		m->list = fw89_screen_push(m->app, &results, NULL);
		if (!m->list) {
			clear_list(m);
			fw89_error(fw89_tr("ui.no_memory"));
		}
	}
}

static void confirm(fw89_screen *s, bool yes) {
	struct market *m = state(s);
	bool handed_off = false;
	if (yes && m->firmware) {
		const char *why;
		int ret = m->ram.data ? fw89_update_install_ram(&m->ram, &why)
		                      : fw89_update_install(m->path, &why);
		if (ret) {
			if (m->action == CORE && (m->offer.changes || m->offer.removed[0]))
				fw89_release_cancel();
			fw89_error(why);
		}
		handed_off = !ret;
	} else if (yes && m->ram.data) {
		struct catalog_file *f = m->bundle ? &m->item->bundle : &m->item->file;
		handed_off = !fw89_store_install_ram(s, &m->ram, f->title ? f->title : f->name);
	} else if (yes) {
		handed_off = !fw89_store_install_temporary(s, m->path);
	}
	release_install(m, handed_off);
}

static void location(fw89_screen *s, struct market *m, bool exists) {
	char *name = strrchr(m->path, '/');
	*name++ = 0;
	char folder[DOWNLOAD_PATH];
	fw89_folder_display(folder, sizeof(folder), m->path);
	fw89_dialog_show(
	        s, &(struct fw89_dialog){.title = fw89_tr(exists ? "market.exists" : "market.saved"),
	                   .name = folder,
	                   .text = name,
	                   .icon = exists ? FW89_ICON_INFO : FW89_ICON_CHECK,
	                   .left = fw89_tr("ui.ok")});
	m->path[0] = 0;
}

/* The screenshot in Pictures: when the store is in front again, not over another app. */
static void show_preview(struct market *m) {
	m->preview_due = false;
	if (fw89_app_start("pictures", m->preview) < 0)
		fw89_error(fw89_tr("ui.unavailable"));
}

static void downloaded(fw89_screen *s) {
	struct market *m = state(s);
	if (m->action == SAVE) {
		location(s, m, false);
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
	char note[768], name[128];
	if (m->firmware) {
		const char *why;
		struct fw89_update_info info;
		int ret = m->ram.data ? fw89_update_read_ram(&m->ram, &info, &why)
		                      : fw89_update_read(m->path, &info, &why);
		if (ret) {
			confirm(s, false);
			fw89_error(why);
			return;
		}
		snprintf(name, sizeof(name), "%s %s", info.name, info.version);
		snprintf(note, sizeof(note), "%s", info.note);
	} else {
		struct catalog_file *f = m->bundle ? &m->item->bundle : &m->item->file;
		snprintf(name, sizeof(name), "%s %s", f->title ? f->title : f->name, f->version);
		fw89_store_close_note(note, sizeof(note));
	}
	m->pending_install = true;
	fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_CHECK_CIRCLE,
	                            .tone = FW89_TONE_WARN,
	                            .title = fw89_tr("market.ready"),
	                            .name = name,
	                            .text = note,
	                            .left = fw89_tr("files.install"),
	                            .right = fw89_tr("ui.cancel"),
	                            .done = confirm});
}

static void failed(int err) {
	fw89_error(fw89_tr(err == -ENOSPC                    ? "market.space"
	                   : err == -EBUSY || err == -EEXIST ? "market.busy"
	                   : err == -EBADMSG                 ? "market.verify"
	                   : err == -ENOMEM                  ? "ui.no_memory"
	                                                     : "market.failed"));
}

static void start(struct market *m, fw89_screen *s, const char *path, unsigned size);
static void drop_leftover(const char *name);

static void updated(fw89_screen *s, int ret, const char *why) {
	struct market *m = state(s);
	if (s == m->channels && !m->pending_install)
		fw89_screen_rebuild(s);
	if (ret) {
		char digest[65], channel[8];
		unsigned mode;
		if (m->pending_install)
			release_install(m, false);
		else if (fw89_release_pending(digest, channel, &mode))
			why = fw89_tr("market.retrying");
		fw89_error(why);
	} else if (m->pending_install)
		confirm(s, true);
	else
		fw89_toast(why, FW89_ICON_CHECK);
}

static void run_release(fw89_screen *s) {
	struct market *m = state(s);
	int ret = fw89_release_run(s, m->release, updated);
	if (!ret) {
		m->release = NULL;
		if (!m->pending_install && !m->continuing)
			fw89_release_schedule();
	} else {
		if (m->pending_install)
			release_install(m, false);
		failed(ret);
	}
}

static void firmware_received(fw89_screen *s) {
	struct market *m = state(s);
	struct fw89_update_info info;
	const char *why = NULL;
	int ret = m->ram.data ? fw89_update_read_ram(&m->ram, &info, &why)
	                      : fw89_update_read(m->path, &info, &why);
	if (ret || strcmp(info.version, m->offer.commit)) {
		release_install(m, false);
		fw89_error(ret ? why : fw89_tr("market.verify"));
		return;
	}
	m->pending_install = true;
	if (m->offer.changes || m->offer.removed[0])
		run_release(s);
	else
		confirm(s, true);
}

static void install_choice(fw89_screen *s, int choice) {
	if (choice < 0)
		return;
	struct market *m = state(s);
	struct fw89_offer again;
	int ret = fw89_release_check(m->release, m->mode, &again);
	if (ret || again.bytes != m->offer.bytes || again.changes != m->offer.changes ||
	        again.resume != m->offer.resume || strcmp(again.removed, m->offer.removed)) {
		failed(ret ? ret : -EAGAIN);
		return;
	}
	struct fw89_status st;
	fw89_status_get(&st);
	bool card = false, disk = choice == 1;
	if (disk && again.core_bytes)
		drop_leftover(STORE_UPDATE);
	ret = fw89_release_prepare(m->release, disk, st.card == FW89_CARD_MOUNTED, &card);
	if (ret) {
		failed(ret);
		return;
	}
	if (!again.core_bytes) {
		run_release(s);
		return;
	}
	m->action = CORE;
	m->firmware = true;
	m->path[0] = 0;
	m->download =
	        disk ? fw89_download_begin(card, STORE_UPDATE, again.core_bytes, again.sha, m->path)
	             : fw89_download_begin_ram(true, again.core_bytes, again.sha);
	if (!m->download) {
		if (!disk && (errno == ENOMEM || errno == EFBIG))
			fw89_error(fw89_tr("market.no_ram"));
		else
			failed(-errno);
		return;
	}
	char path[96];
	snprintf(path, sizeof(path), "/files/%s.upd89", again.sha);
	start(m, s, path, again.core_bytes);
}

static void install_options(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	const char *items[] = {fw89_tr("market.direct"), fw89_tr("market.stage")};
	fw89_sheet(s, fw89_tr("ui.options"), items, 2, 0, install_choice);
}

static void evaluate(fw89_screen *s) {
	struct market *m = state(s);
	int ret = fw89_release_check(m->release, m->mode, &m->offer);
	if (ret == -ENOSYS && m->mode == FW89_UPDATE_APPS && !m->continuing) {
		m->mode = FW89_UPDATE_SYSTEM;
		m->needs_core = true;
		ret = fw89_release_check(m->release, m->mode, &m->offer);
	}
	if (ret == -ENODATA && m->action != EXPORTS && !m->continuing) {
		m->action = EXPORTS;
		char path[96];
		snprintf(path, sizeof(path), "/files/%s.exports.json", fw89_release_exports(m->release));
		start(m, s, path, 0);
		return;
	}
	const char *note = m->needs_core ? fw89_tr("market.needs_core") : "";
	if (ret && m->mode == FW89_UPDATE_SYSTEM && !m->continuing) {
		int full = ret;
		m->mode = FW89_UPDATE_CORE;
		ret = fw89_release_check(m->release, m->mode, &m->offer);
		if (!ret && m->offer.core_bytes)
			note = fw89_tr("market.deferred");
		else
			ret = full;
	}
	if (ret || (m->continuing && !m->offer.resume)) {
		fw89_error(fw89_tr(ret == -ENOSPC || ret == -EROFS ? "market.no_run"
		                   : ret == -ENOMEM                ? "market.no_ram"
		                                                   : "market.incompatible"));
		return;
	}
	if (m->offer.resume) {
		install_choice(s, 0);
		return;
	}
	if (!m->offer.bytes && !m->offer.removed[0]) {
		fw89_toast(fw89_tr("market.up_to_date"), FW89_ICON_CHECK);
		return;
	}
	char message[768];
	snprintf(message, sizeof(message), "%s%s%u KiB\n%s %u\n%s%s%s%s", note, *note ? "\n" : "",
	        (m->offer.bytes + 1023) / 1024, fw89_tr("market.components"), m->offer.changes,
	        m->offer.removed[0] ? fw89_tr("market.removing") : "", m->offer.removed,
	        m->offer.removed[0] ? "\n" : "",
	        fw89_tr(m->offer.core_bytes ? "market.restart" : "market.closing"));
	fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_ARROWS_CLOCKWISE,
	                            .tone = FW89_TONE_WARN,
	                            .title = fw89_tr(m->mode == FW89_UPDATE_CORE   ? "market.core_only"
	                                             : m->mode == FW89_UPDATE_APPS ? "market.apps_only"
	                                                                           : "market.system"),
	                            .name = m->offer.commit,
	                            .text = message,
	                            .left = fw89_tr("ui.options"),
	                            .right = fw89_tr("ui.cancel"),
	                            .done = install_options});
}

static void offer_release(fw89_screen *s, char *body, size_t len) {
	struct market *m = state(s);
	fw89_release_free(m->release);
	m->release = NULL;
	int ret = fw89_release_open(
	        &m->release, body, len, &m->endpoint, m->platform, m->feed, m->device.commit);
	if (ret) {
		fw89_error(fw89_tr("market.verify"));
		return;
	}
	evaluate(s);
}

static void check_release(fw89_screen *s, unsigned mode, const char *feed) {
	struct market *m = state(s);
	char digest[65], path[128];
	m->mode = mode;
	snprintf(m->feed, sizeof(m->feed), "%s", feed);
	m->continuing = mode != FW89_UPDATE_CORE && fw89_release_pending(digest, m->feed, &m->mode);
	m->action = PLAN;
	m->needs_core = false;
	if (m->continuing) {
		char *body;
		size_t len;
		if (!fw89_release_cached(&body, &len)) {
			offer_release(s, body, len);
			return;
		}
		snprintf(path, sizeof(path), "/files/%s.json", digest);
	} else
		snprintf(path, sizeof(path), "/v1/%s/%s/release.json", m->platform, m->feed);
	start(m, s, path, 0);
}

static void continue_release(fw89_app *app, const char *arg) {
	struct market *m = fw89_app_data(app);
	if (arg && !strcmp(arg, "continue") && !m->request && !m->pending_install &&
	        !fw89_store_running())
		check_release(m->channels ? m->channels : m->home, FW89_UPDATE_SYSTEM, "stable");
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
		const char *label = !m->download           ? m->endpoint.host
		                    : m->action == CORE    ? fw89_tr("market.core_only")
		                    : m->action == PREVIEW ? fw89_tr("market.shots")
		                    : m->bundle            ? fw89_tr("market.bundle")
		                                           : m->item->file.title;
		fw89_progress_update(s, label, fw89_tr(stages[p.state]),
		        p.total ? (unsigned)((uint64_t)p.bytes * 100 / p.total) : 0, progress);
		return;
	}
	struct fetch_result res;
	int err = fetch_finish(m->request, &res);
	m->request = NULL;
	fw89_timer_stop(m->timer);
	m->timer = NULL;
	m->owner = NULL;
	fw89_progress_close(s);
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
	if (err) {
		free(res.body);
		m->path[0] = 0;
		if (res.status && res.status != 200) {
			char message[96];
			snprintf(message, sizeof(message), "%s (HTTP %d)",
			        fw89_tr(m->action == UPLOAD ? "market.upload_failed" : "market.failed"),
			        res.status);
			fw89_error(message);
		} else if (res.tls_error == FW89_TLS_ERR_CLOCK)
			fw89_error(fw89_tr("market.tls_clock"));
		else if (res.tls_error == FW89_TLS_ERR_EXPIRED)
			fw89_error(fw89_tr("market.tls_expired"));
		else if (res.tls_error == FW89_TLS_ERR_UNTRUSTED)
			fw89_error(fw89_tr("market.tls_untrusted"));
		else if (err == -ETIMEDOUT)
			fw89_error(fw89_tr("market.timeout"));
		else if (err == -ENOENT)
			fw89_error(fw89_tr("market.no_host"));
		else if (err == -ENETUNREACH || err == -ENETDOWN)
			fw89_error(fw89_tr("market.no_net"));
		else if (m->action == UPLOAD && err == -ENODATA)
			fw89_error(fw89_tr("market.no_logs"));
		else if (m->action == UPLOAD && err == -EFBIG)
			fw89_error(fw89_tr("market.logs_large"));
		else if (m->action == UPLOAD && err != -ENOMEM && err != -ENOSPC)
			fw89_error(fw89_tr("market.upload_failed"));
		else if (res.truncated)
			fw89_error(fw89_tr("market.too_large"));
		else
			failed(err);
	} else if (m->action == UPLOAD) {
		free(res.body);
		fw89_toast(fw89_tr("market.uploaded"), FW89_ICON_CHECK);
	} else if (m->action == PLAN)
		offer_release(s, res.body, res.len);
	else if (m->action == EXPORTS) {
		if (fw89_release_load_exports(m->release, res.body, res.len))
			fw89_error(fw89_tr("market.verify"));
		else
			evaluate(s);
	} else if (m->action == CORE)
		firmware_received(s);
	else if (m->action == BROWSE)
		receive(m, res.body, res.len);
	else
		downloaded(s);
}

static void start(struct market *m, fw89_screen *s, const char *path, unsigned size) {
	struct url url;
	int err = market_endpoint_request(&url, &m->endpoint, path);
	if (err) {
		if (m->download)
			fw89_download_abort(m->download);
		stop(m);
		fw89_error(fw89_tr("market.request_long"));
		return;
	}
	struct fetch_sink sink = {.ctx = m->download,
	        .write = fw89_download_write,
	        .discard = fw89_download_abort,
	        .size = size};
	err = -ENOMEM;
	m->owner = s;
	m->timer = fw89_timer_start(m->app, 200, true, tick, m);
	if (m->timer)
		m->request = m->action == UPLOAD ? fetch_upload_logs(&url, 80, &err)
		                                 : fetch_stream(&url, 80, &err, m->download ? &sink : NULL);
	if (!m->request) {
		if (m->download)
			fw89_download_abort(m->download);
		stop(m);
		failed(err);
		return;
	}
	fw89_progress_show(s, FW89_ICON_GLOBE,
	        fw89_tr(m->action == UPLOAD ? "market.upload"
	                : m->download       ? "market.transfer"
	                                    : "market.loading"),
	        cancel);
}

static void browse(struct market *m, fw89_screen *s, unsigned page, const char *query) {
	char path[URL_MAX];
	if (query != m->requested)
		snprintf(m->requested, sizeof(m->requested), "%s", query);
	if (m->channel >= 0)
		snprintf(path, sizeof(path), "/v1/%s/%s.json", m->platform, feeds[m->channel]);
	else {
		unsigned sdk = fw89_api_version();
		int n = snprintf(path, sizeof(path),
		        "/v1/apps?platform=%s&screen=%dx%d&sdk=%u.%u&page=%u&limit=%u&lang=%s&q=", m->platform,
		        fw89_ui_size(FW89_SIZE_SCREEN_W), fw89_ui_size(FW89_SIZE_SCREEN_H), sdk >> 8,
		        sdk & 0xff, page, PAGE, fw89_lang());
		if (n < 0 || (size_t)n + strlen(m->requested) * 3 >= sizeof(path)) {
			fw89_error(fw89_tr("market.request_long"));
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
	static const char *const bases[] = {FW89_DIR_CARD, FW89_DIR_DATA};
	for (unsigned i = 0; i < sizeof(bases) / sizeof(bases[0]); i++) {
		char path[DOWNLOAD_PATH];
		snprintf(path, sizeof(path), "%s%s", bases[i], name);
		unlink(path);
	}
}

static void transfer(fw89_screen *s, enum action action, unsigned shot) {
	struct market *m = state(s);
	struct catalog_file *f = m->bundle ? &m->item->bundle : &m->item->file;
	m->action = action;
	m->firmware = m->channel >= 0 && !m->bundle;
	const char *name = m->firmware ? STORE_UPDATE : STORE_PACKAGE;
	const char *url = f->url;
	char filename[112], sha[65];
	unsigned size = f->size;
	if (action == INSTALL_RAM) {
		m->download = fw89_download_begin_ram(m->firmware, size, f->sha256);
		if (!m->download) {
			if (errno == ENOMEM || errno == EFBIG)
				fw89_error(fw89_tr("market.no_ram"));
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
	start(m, s, url, size);
}

static void shot_chosen(fw89_screen *s, int index) {
	if (index >= 0)
		transfer(s, PREVIEW, (unsigned)index);
}

static void chosen(fw89_screen *s, int index);

static void options(fw89_screen *s) {
	struct market *m = state(s);
	const char *items[] = {fw89_tr("market.install"), fw89_tr("market.download"),
	        fw89_tr("market.install_ram"),
	        fw89_tr(m->item->bundle.url ? "market.bundle" : "market.shots")};
	bool extra = !m->bundle && (m->item->bundle.url || m->item->nshots);
	fw89_sheet(s, fw89_tr(m->bundle ? "market.bundle" : "ui.options"), items, extra ? 4 : 3, 0,
	        chosen);
}

static void chosen(fw89_screen *s, int index) {
	struct market *m = state(s);
	if (index < 0)
		return;
	if (index < 3) {
		const enum action actions[] = {INSTALL, SAVE, INSTALL_RAM};
		if (actions[index] != SAVE && (m->channel < 0 || m->bundle) && !fw89_store_available()) {
			fw89_error(fw89_tr("store.no_area"));
			return;
		}
		transfer(s, actions[index], 0);
	} else if (m->item->bundle.url) {
		m->bundle = true;
		options(s);
	} else if (m->item->nshots == 1) {
		transfer(s, PREVIEW, 0);
	} else {
		const char *numbers[] = {"1", "2", "3", "4", "5", "6", "7", "8"};
		fw89_sheet(s, fw89_tr("market.shots"), numbers, m->item->nshots, 0, shot_chosen);
	}
}

/* App-level keys run only after overlays have finished handling input. */
static bool market_key(fw89_app *app, const struct fw89_key *k) {
	struct market *m = fw89_app_data(app);
	fw89_screen *s = m->details;
	if (!s)
		return false;
	if (k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_ROLE_SOFT_LEFT && k->role != FW89_ROLE_CENTER))
		return false;
	m->bundle = false;
	options(s);
	return true;
}

static void detail_build(fw89_screen *s) {
	struct market *m = state(s);
	struct catalog_item *i = m->item;
	char size[24], bundle[128] = "";
	fw89_format_size(size, sizeof(size), i->file.size);
	fw89_title_data(s, i->file.title);
	if (i->bundle.url) {
		char bytes[24];
		fw89_format_size(bytes, sizeof(bytes), i->bundle.size);
		snprintf(bundle, sizeof(bundle), "%s · %s\n", fw89_tr("market.bundle"), bytes);
	}
	if (i->newer_sdk)
		snprintf(bundle, sizeof(bundle), "%s SDK %.11s\n", fw89_tr("market.needs_core"),
		        i->newer_sdk);
	const char *filename = i->filename ? i->filename : "";
	const char *current = m->channel >= 0 && !strcmp(i->file.version, m->device.commit)
	                              ? fw89_tr("market.current")
	                              : "";
	size_t len = strlen(i->file.version) + strlen(size) + strlen(i->release) + strlen(filename) +
	             strlen(current) + strlen(bundle) + strlen(i->description) + 16;
	char *text = malloc(len);
	if (text) {
		snprintf(text, len, "%s · %s\n%s%s%s%s%s%s%s\n%s", i->file.version, size, i->release,
		        *i->release ? "\n" : "", filename, *filename ? "\n" : "", current,
		        *current ? "\n" : "", bundle, i->description);
		fw89_textview(s, text);
		free(text);
	} else
		fw89_textview(s, fw89_tr("ui.no_memory"));
	fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static const struct fw89_screen_def detail = {
        .id = "market-detail", .build = detail_build, .destroy = leave};

static void list_row(fw89_screen *s, unsigned n, struct fw89_row *r) {
	struct market *m = state(s);
	if (n >= m->catalog.count) {
		bool previous = m->page > 1 && n == m->catalog.count;
		r->label = fw89_tr(previous ? "market.previous" : "market.next");
		r->icon = previous ? FW89_ICON_CARET_LEFT : FW89_ICON_CARET_RIGHT;
		static char page[32];
		snprintf(page, sizeof(page), "%u / %u", previous ? m->page - 1 : m->page + 1,
		        m->catalog.total ? (m->catalog.total - 1) / PAGE + 1 : 1);
		r->sub = page;
		return;
	}
	struct catalog_item *i = &m->catalog.items[n];
	static char sub[128];
	char size[24];
	fw89_format_size(size, sizeof(size), i->file.size);
	r->label = i->filename ? i->filename : m->channel >= 0 ? i->release : i->file.title;
	r->flags = FW89_ROW_DATA | FW89_ROW_DATA2;
	r->icon = m->channel >= 0 ? FW89_ICON_DEVICE_MOBILE : i->icon;
	snprintf(sub, sizeof(sub), "%s · %s", i->file.version, size);
	r->sub = sub;
}

static void list_build(fw89_screen *s) {
	struct market *m = state(s);
	unsigned n = m->catalog.count;
	if (m->channel < 0) {
		if (*m->query)
			fw89_title_data(s, m->query);
		else
			fw89_title(s, fw89_tr("market.catalog"));
		n += (m->page > 1) + (m->page * PAGE < m->catalog.total);
	} else
		fw89_title(s, fw89_tr(channels[m->channel]));
	if (n)
		fw89_list(s, n, FW89_ROW_DOUBLE, list_row, 0);
	else
		fw89_empty(s, FW89_ICON_GLOBE, fw89_tr("market.empty"), NULL);
	fw89_softkeys(s, m->channel < 0 ? fw89_tr("market.search") : NULL,
	        n ? FW89_ICON_CHECK : FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void list_select(fw89_screen *s, unsigned row) {
	struct market *m = state(s);
	if (row < m->catalog.count) {
		m->item = &m->catalog.items[row];
		m->details = fw89_screen_push(m->app, &detail, NULL);
		if (!m->details)
			fw89_error(fw89_tr("ui.no_memory"));
	} else
		browse(m, s, m->page > 1 && row == m->catalog.count ? m->page - 1 : m->page + 1, m->query);
}

static void edit(struct market *m);

static bool list_key(fw89_screen *s, const struct fw89_key *k) {
	struct market *m = state(s);
	if (m->channel >= 0 || k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	if (!m->timer && !m->request)
		edit(m);
	return true;
}

static const struct fw89_screen_def results = {.key = list_key,
        .id = "market-list",
        .build = list_build,
        .activate = list_select,
        .destroy = leave};

static void channel_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static const char *const actions[] = {
	        "market.system", "market.core_only", "market.apps_only", "market.testing_system"};
	if (fw89_release_enabled()) {
		if (i == 9) {
			r->label = fw89_tr("market.stop_resume");
			r->icon = FW89_ICON_X;
			return;
		}
		if (i < 4) {
			r->label = fw89_tr(actions[i]);
			r->icon = FW89_ICON_ARROWS_CLOCKWISE;
			return;
		}
		i -= 4;
	}
	r->label = fw89_tr(channels[i]);
	r->icon = i == 1 || i == 3 ? FW89_ICON_CLOCK : FW89_ICON_ARROWS_CLOCKWISE;
	if (!strcmp(state(s)->platform, "sgold2-240x320"))
		r->tail = FW89_TAIL_NEXT;
}

static void channel_build(fw89_screen *s) {
	state(s)->channels = s;
	fw89_title(s, fw89_tr("market.updates"));
	if (!strcmp(state(s)->platform, "sgold2-240x320"))
		fw89_title_pill(s, state(s)->device.commit);
	char digest[65], channel[8];
	unsigned mode;
	unsigned n = fw89_release_enabled() ? 9 : 5;
	if (n == 9 && fw89_release_pending(digest, channel, &mode))
		n++;
	fw89_list(s, n, FW89_ROW_SINGLE, channel_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void stop_resume(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	int ret = fw89_release_cancel();
	if (ret)
		failed(ret);
	else {
		channel_build(s);
		fw89_store_run(s, FW89_STORE_JOB_RELINK, "", NULL);
	}
}

static void channel_select(fw89_screen *s, unsigned row) {
	struct market *m = state(s);
	if (fw89_release_enabled()) {
		if (row == 9) {
			fw89_dialog_show(s, &(struct fw89_dialog){.title = fw89_tr("market.stop_resume"),
			                            .text = fw89_tr("market.stop_warning"),
			                            .left = fw89_tr("ui.ok"),
			                            .right = fw89_tr("ui.cancel"),
			                            .done = stop_resume});
			return;
		}
		if (row < 4) {
			check_release(s, row == 3 ? 0 : row, row == 3 ? "testing" : "stable");
			return;
		}
		row -= 4;
	}
	m->channel = (int)row;
	browse(m, s, 1, "");
}

static const struct fw89_screen_def updates = {.id = "market-updates",
        .build = channel_build,
        .activate = channel_select,
        .destroy = leave};

static void search(void *ctx) {
	struct market *m = ctx;
	m->timer = NULL;
	browse(m, m->list ? m->list : m->home, 1, m->requested);
}

static bool search_done(fw89_screen *s, const char *text, const char **why) {
	struct market *m = state(s);
	m->timer = fw89_timer_start(m->app, 1, false, search, m);
	if (!m->timer) {
		*why = fw89_tr("ui.no_memory");
		return false;
	}
	snprintf(m->requested, sizeof(m->requested), "%s", text);
	return true;
}

static void edit(struct market *m) {
	struct fw89_editor_def ed = {.title = fw89_tr("market.search"),
	        .text = m->query,
	        .ext = "",
	        .max = 14,
	        .done = search_done};
	fw89_editor_push(m->app, &ed, NULL);
}

static bool endpoint_done(fw89_screen *s, const char *text, const char **why) {
	*why = save_endpoint(state(s), text);
	return !*why;
}

static void settings_row(fw89_screen *s, unsigned row, struct fw89_row *r) {
	r->label = fw89_tr(row ? "market.url_reset" : "market.url");
	r->sub = row ? MARKET_DEFAULT_URL : state(s)->address;
	r->flags = FW89_ROW_DATA2;
	r->icon = row ? FW89_ICON_ARROWS_CLOCKWISE : FW89_ICON_GLOBE;
}

static void settings_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.name"));
	fw89_list(s, 2, FW89_ROW_DOUBLE, settings_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void settings_select(fw89_screen *s, unsigned row) {
	struct market *m = state(s);
	if (row) {
		const char *why = save_endpoint(m, MARKET_DEFAULT_URL);
		if (why)
			fw89_error(why);
		else {
			fw89_screen_rebuild(s);
			fw89_list_set_focus(s, 0);
		}
		return;
	}
	struct fw89_editor_def ed = {.title = fw89_tr("market.url"),
	        .text = m->address,
	        .ext = "",
	        .max = URL_MAX,
	        .done = endpoint_done};
	if (!fw89_editor_push(m->app, &ed, NULL))
		fw89_error(fw89_tr("ui.no_memory"));
}

static const struct fw89_screen_def settings = {
        .id = "market-settings", .build = settings_build, .activate = settings_select};

static void upload_confirmed(fw89_screen *s, bool yes) {
	if (yes) {
		struct market *m = state(s);
		m->action = UPLOAD;
		start(m, s, LOGS_PATH, 0);
	}
}

static void home_row(fw89_screen *s, unsigned n, struct fw89_row *r) {
	static const char *const keys[] = {
	        "market.catalog", "market.search", "market.updates", "market.upload", "settings.name"};
	static const unsigned icons[] = {FW89_ICON_SQUARES_FOUR, FW89_ICON_MAGNIFYING_GLASS_PLUS,
	        FW89_ICON_DEVICE_MOBILE, FW89_ICON_ARROW_UP, FW89_ICON_GEAR_SIX};
	r->label = fw89_tr(keys[n]);
	r->icon = icons[n];
	if (!strcmp(state(s)->platform, "sgold2-240x320"))
		r->tail = FW89_TAIL_NEXT;
}

static void home_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("market.name"));
	fw89_list(s, 5, FW89_ROW_SINGLE, home_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void home_select(fw89_screen *s, unsigned row) {
	struct market *m = state(s);
	m->channel = -1;
	if (!row) {
		browse(m, s, 1, "");
	} else if (row == 1) {
		edit(m);
	} else if (row == 2) {
		fw89_screen_push(m->app, &updates, NULL);
	} else if (row == 3) {
		char message[URL_MAX + 256];
		snprintf(message, sizeof(message), "%s\n\n%s%s", fw89_tr("market.upload_confirm"),
		        m->address, LOGS_PATH);
		fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_WARNING,
		                            .tone = FW89_TONE_WARN,
		                            .title = fw89_tr("market.upload"),
		                            .name = m->endpoint.host,
		                            .text = message,
		                            .left = fw89_tr("market.upload"),
		                            .right = fw89_tr("ui.cancel"),
		                            .done = upload_confirmed});
	} else if (!fw89_screen_push(m->app, &settings, NULL)) {
		fw89_error(fw89_tr("ui.no_memory"));
	}
}

static const struct fw89_screen_def home = {
        .id = "market", .build = home_build, .activate = home_select, .destroy = leave};

static int create(fw89_app *app) {
	struct market *m = calloc(1, sizeof(*m));
	if (!m)
		return -ENOMEM;
	m->app = app;
	m->front = true;
	load_endpoint(m);
	fw89_device_info(&m->device);
#ifdef FW89_SGOLD_FULL
	m->platform = "sgold";
#else
	m->platform = !strcmp(m->device.model, "E71") || !strcmp(m->device.model, "EL71")
	                      ? "sgold2-240x320"
	                      : "sgold2-132x176";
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
}

static void destroy(fw89_app *app) {
	struct market *m = fw89_app_data(app);
	if (!m)
		return;
	stop(m);
	if (m->pending_install)
		release_install(m, false);
	fw89_release_free(m->release);
	clear_list(m);
	if (m->preview[0])
		unlink(m->preview);
	free(m);
}

const struct fw89_app_def fw89_app_market = {.id = "market",
        .name = "market.name",
        .status = "market.status",
        .icon = FW89_ICON_TAG,
        .open = continue_release,
        .key = market_key,
        .create = create,
        .pause = paused,
        .resume = resumed,
        .destroy = destroy};
