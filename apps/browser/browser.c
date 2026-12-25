/* SPDX-License-Identifier: MIT */
/*
 * The browser app (doc/browser.md): an address screen, the multi-tap editor for the address,
 * and a page screen that shows a web page as plain text with its links numbered, over HTTP or
 * HTTPS (fetch.h; the pill says "https" for a page that came over TLS). A download runs on a
 * thread while the UI thread polls it with a timer (like the Files app's operations); HTML
 * becomes text on the UI thread once the page is in. The app also serves the console: "fw89
 * browser fetch URL" loads that page (for the tests).
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <fw89/fw89.h>

#include <fw89/system/fetch.h>
#include "charset.h"
#include "html.h"
#include <fw89/system/url.h>

#define POLL_MS 200
#define PAGE_MAX 8192 /* text per page: a label holds its text twice in LVGL's heap */
/* Below the UI's 100 and mediad's 90: a TLS handshake computes for seconds without blocking,
   and at the UI's priority it starved powerd until the watchdog switched the phone off. */
#define FETCH_PRIORITY 80
#define REDIRECTS_MAX 5
#define HOME "https://example.com/"

struct browser {
	fw89_app *app;
	fw89_screen *page; /* NULL until the first download */
	fw89_timer *poll, *go;
	struct fetch *fetch;
	struct url current; /* the address screen's address, and the page's once it is in */
	struct url loading; /* what is being fetched */
	struct fetch_result result;
	struct html_links links;
	char *text;       /* the page as text */
	unsigned page_no; /* the page of text shown, from 0 */
	unsigned redirects;
	bool busy;  /* a download runs */
	bool failed; /* the last download failed, or no page yet: error says why */
	bool stopped; /* by the user: no failure */
	bool turned;  /* to another page of the text, which starts at its top */
	char error[96];
	char status[96]; /* the address screen's status line; "" for the hint at the start */
	char url_text[URL_MAX + 8];
	char link_text[HTML_LINKS_MAX][URL_MAX + 24];
};

static const struct fw89_screen_def address_def, page_def, links_def;

static struct browser *b_of(fw89_screen *s) {
	return fw89_app_data(fw89_screen_app(s));
}

static const char *url_of(struct browser *b) {
	return url_text(b->busy ? &b->loading : &b->current, b->url_text, sizeof(b->url_text));
}

/* Where page `page` of text starts and how long it is; the page count when page is past the
   end. Pages end at a paragraph when there is one in their second half. */
static unsigned page_span(const char *text, unsigned page, const char **start, size_t *len) {
	unsigned n = 0;
	const char *p = text;

	*start = text;
	*len = 0;
	while (*p) {
		size_t take = strlen(p);

		if (take > PAGE_MAX) {
			const char *cut = NULL;

			take = PAGE_MAX;
			for (const char *q = p + PAGE_MAX / 2; q < p + PAGE_MAX - 1; q++)
				if (q[0] == '\n' && q[1] == '\n')
					cut = q + 2;
			if (!cut)
				for (const char *q = p + PAGE_MAX / 2; q < p + PAGE_MAX; q++)
					if (*q == '\n')
						cut = q + 1;
			if (cut)
				take = (size_t)(cut - p);
			else {
				/* A long line may cross the byte limit in the middle of a character. */
				size_t boundary = take;
				while (boundary && ((unsigned char)p[boundary] & 0xc0) == 0x80)
					boundary--;
				if (boundary)
					take = boundary;
			}
		}
		if (n == page) {
			*start = p;
			*len = take;
		}
		n++;
		p += take;
	}
	return n;
}

/* --- Errors --------------------------------------------------------------------------------- */

/* Why the TLS client refused (enum fw89_tls_error), as the catalog has it. */
static const char *tls_error_text(uint8_t error) {
	switch (error) {
		case FW89_TLS_ERR_UNTRUSTED:
			return fw89_tr("browser.tls_untrusted");
		case FW89_TLS_ERR_EXPIRED:
			return fw89_tr("browser.tls_expired");
		case FW89_TLS_ERR_HOSTNAME:
			return fw89_tr("browser.tls_hostname");
		case FW89_TLS_ERR_CLOCK:
			return fw89_tr("browser.tls_clock");
		case FW89_TLS_ERR_MEMORY:
			return fw89_tr("browser.no_memory");
		default:
			return fw89_tr("browser.tls_handshake");
	}
}

static const char *error_text(char *buf, size_t len, const struct fetch_result *r) {
	if (r->err == -ECANCELED)
		snprintf(buf, len, "%s", fw89_tr("browser.stopped"));
	else if (!r->err && r->status) /* it came, but there is nothing to show */
		snprintf(buf, len, "HTTP %d %s", r->status, r->reason);
	else if (r->tls_error) /* TLS refused: fetch kept why */
		snprintf(buf, len, "%s", tls_error_text(r->tls_error));
	else
		switch (r->err) {
			case -ENOENT:
				snprintf(buf, len, "%s", fw89_tr("browser.no_host"));
				break;
			case -ECONNREFUSED:
				snprintf(buf, len, "%s", fw89_tr("browser.refused"));
				break;
			case -ETIMEDOUT:
				snprintf(buf, len, "%s", fw89_tr("browser.timeout"));
				break;
			case -ENETUNREACH:
			case -ENETDOWN:
				snprintf(buf, len, "%s", fw89_tr("browser.no_net"));
				break;
			case -ENOMEM:
				snprintf(buf, len, "%s", fw89_tr("browser.no_memory"));
				break;
			case -ENAMETOOLONG:
				snprintf(buf, len, "%s", fw89_tr("browser.too_long"));
				break;
			default:
				snprintf(buf, len, "%s (%d)", fw89_tr("browser.failed"), r->err);
				break;
		}
	return buf;
}

static const char *bad_url_text(int r) {
	return fw89_tr(r == -ENAMETOOLONG ? "browser.too_long" : "browser.bad_url");
}

/* --- Fetching ------------------------------------------------------------------------------- */

static int start_fetch(struct browser *b, const struct url *u);

static void fail(struct browser *b, const struct fetch_result *r, bool dialog) {
	b->failed = true;
	b->stopped = r->err == -ECANCELED;
	error_text(b->error, sizeof(b->error), r);
	snprintf(b->status, sizeof(b->status), "%s", b->error);
	fw89_screen_rebuild(b->page);
	printf("browser: failed %s %s\n", url_text(&b->loading, (char[URL_MAX + 8]){0}, URL_MAX + 8),
	       b->error);
	if (r->tls_text[0])
		printf("browser: tls %s\n", r->tls_text);
	fflush(stdout);
	if (dialog) {
		struct fw89_dialog d = {
		        .icon = FW89_ICON_WARNING | FW89_ICON_FILL,
		        .tone = FW89_TONE_WARN,
		        .title = fw89_tr("browser.failed"),
		        .name = b->url_text,
		        .text = b->error,
		        .right = fw89_tr("ui.ok"),
		};

		fw89_dialog_show(b->page, &d);
	}
}

/* The page came, but can't be shown: the message of key, and detail. */
static void fail_text(struct browser *b, const char *key, const char *detail) {
	b->failed = true;
	b->stopped = false;
	snprintf(b->error, sizeof(b->error), "%s%s%s", fw89_tr(key), detail[0] ? ": " : "", detail);
	snprintf(b->status, sizeof(b->status), "%s", b->error);
	fw89_screen_rebuild(b->page);
	printf("browser: failed %s %s\n", url_of(b), b->error);
	fflush(stdout);
}

static char *plain_text(const char *body, const char *note) {
	size_t n = strlen(body) + (note ? strlen(note) + 3 : 0) + 1;
	char *text = malloc(n);
	if (text)
		snprintf(text, n, "%s%s%s%s", body, note ? "\n\n" : "", note ? note : "", note ? "\n" : "");
	return text;
}

static void finish(struct browser *b) {
	struct fetch_result r;
	struct url next;
	char size[24], links[48], url[URL_MAX + 8];
	int err;

	err = fetch_finish(b->fetch, &r);
	b->fetch = NULL;
	fw89_timer_stop(b->poll);
	b->poll = NULL;
	fw89_progress_close(b->page);
	free(b->result.body);
	b->result = r;
	b->result.body = NULL;
	b->busy = false;
	url_text(&b->loading, url, sizeof(url)); /* the address that was asked for */
	if (err == -ECANCELED) {
		fail(b, &r, false);
		return;
	}
	if (err) {
		fail(b, &r, true);
		return;
	}
	if (r.status >= 300 && r.status < 400 && (r.location[0] || r.location_long) &&
	    b->redirects < REDIRECTS_MAX) {
		err = r.location_long ? -ENAMETOOLONG : url_join(&next, &b->loading, r.location);
		if (!err) {
			free(r.body);
			b->redirects++;
			start_fetch(b, &next);
			return;
		}
		if (err == -ENAMETOOLONG) {
			free(r.body);
			r.body = NULL;
			r.err = err;
			r.reason[0] = '\0';
			fail(b, &r, true);
			return;
		}
	}
	/* A page: HTML to text, anything else as it came. */
	free(b->text);
	b->text = NULL;
	if (r.body) {
		bool html = !r.content_type[0] || strstr(r.content_type, "html");
		const char *note = r.truncated    ? fw89_tr("browser.cut")
		                   : r.incomplete ? fw89_tr("browser.incomplete")
		                                  : NULL;

		char unknown[CHARSET_NAME_MAX];
		char *utf8 = charset_utf8(r.body, &r.len, r.content_type, html, unknown);
		if (!utf8) {
			free(r.body);
			r.body = NULL;
			fail_text(b, unknown[0] ? "browser.no_charset" : "browser.no_memory", unknown);
			return;
		}
		r.body = utf8;
		b->text = html ? html_to_text(r.body, r.len, &b->loading, &b->links,
		                         fw89_tr("browser.links"), note)
		               : plain_text(r.body, note);
		free(r.body);
		if (!html)
			b->links.count = 0;
		if (!b->text) {
			r.err = -ENOMEM;
			fail(b, &r, false);
			return;
		}
		b->failed = false;
	} else {
		/* Nothing came: a 3xx that was not followed, or an empty answer. */
		if (!r.status)
			r.err = -EIO;
		fail(b, &r, true);
		return;
	}
	b->current = b->loading;
	b->page_no = 0;
	fw89_format_size(size, sizeof(size), r.len);
	fw89_trn("browser.links_count", (long)b->links.count, links, sizeof(links));
	snprintf(b->status, sizeof(b->status), "%s · %s", size, links);
	fw89_screen_rebuild(b->page);
	printf("browser: loaded %s status=%d bytes=%u links=%u%s\n", url_of(b), r.status,
	       (unsigned)r.len, b->links.count, r.truncated ? " truncated" : "");
	fflush(stdout);
}

static void poll(void *ctx) {
	struct browser *b = ctx;
	struct fetch_progress p;
	const char *state;
	char bytes[24] = "";
	unsigned pct = 0;

	if (!b->fetch)
		return;
	fetch_get(b->fetch, &p);
	if (p.finished) {
		finish(b);
		return;
	}
	state = p.state == FETCH_RESOLVING  ? fw89_tr("browser.resolving")
	        : p.state == FETCH_CONNECTING ? fw89_tr("browser.connecting")
	        : p.state == FETCH_SECURING   ? fw89_tr("browser.securing")
	        : p.state == FETCH_SENDING    ? fw89_tr("browser.sending")
	                                      : fw89_tr("browser.receiving");
	if (p.bytes)
		fw89_format_size(bytes, sizeof(bytes), p.bytes);
	if (p.total)
		pct = (unsigned)((uint64_t)p.bytes * 100 / p.total);
	fw89_progress_update(b->page, b->loading.host, state, pct, bytes);
}

static void cancelled(fw89_screen *s) {
	struct browser *b = b_of(s);

	if (b->fetch)
		fetch_cancel(b->fetch);
}

static int start_fetch(struct browser *b, const struct url *u) {
	int err = -ENOMEM;

	if (b->fetch) {
		/* An older download: stopped, its answer dropped. */
		fetch_drop(b->fetch);
		b->fetch = NULL;
		fw89_timer_stop(b->poll);
		fw89_progress_close(b->page);
	}
	b->loading = *u;
	b->busy = true;
	b->failed = b->stopped = false;
	if (b->page)
		fw89_screen_rebuild(b->page);
	else
		b->page = fw89_screen_push(b->app, &page_def, NULL);
	/* Reserve the completion callback before starting the thread. */
	b->poll = fw89_timer_start(b->app, POLL_MS, true, poll, b);
	if (b->poll)
		b->fetch = fetch_start(u, FETCH_PRIORITY, &err);
	if (!b->fetch) {
		struct fetch_result r = {.err = err};

		fw89_timer_stop(b->poll);
		b->poll = NULL;
		b->busy = false;
		fail(b, &r, true);
		return err;
	}
	snprintf(b->status, sizeof(b->status), "%s", fw89_tr("browser.loading"));
	fw89_progress_show(b->page, FW89_ICON_GLOBE, fw89_tr("browser.loading"), cancelled);
	fw89_progress_update(b->page, u->host, fw89_tr("browser.resolving"), 0, "");
	return 0;
}

/* The page screen went away: its download ends with it. */
static void page_destroy(fw89_screen *s) {
	struct browser *b = b_of(s);

	b->page = NULL;
	if (b->fetch) {
		fetch_drop(b->fetch);
		b->fetch = NULL;
		fw89_timer_stop(b->poll);
		b->poll = NULL;
	}
	b->busy = false;
}

static void go(void *ctx) {
	struct browser *b = ctx;

	b->go = NULL; /* one-shot: already stopped */
	b->redirects = 0;
	start_fetch(b, &b->current);
}

/* Return the message shown on failure, or NULL once the download runs. */
static const char *load(struct browser *b, const char *text) {
	struct url u;
	int r = url_parse(&u, text);

	if (r < 0) {
		fw89_error(bad_url_text(r));
		return bad_url_text(r);
	}
	b->current = u;
	b->redirects = 0;
	return start_fetch(b, &u) < 0 ? b->error : NULL;
}

/* --- Address screen ------------------------------------------------------------------------- */

static void address_build(fw89_screen *s) {
	struct browser *b = b_of(s);

	fw89_title(s, fw89_tr("browser.address"));
	fw89_el root = fw89_panel(s, FW89_GAP_M);
	fw89_el_text(s, root, FW89_EL_FILL | FW89_EL_DATA, FW89_TEXT_BODY, FW89_C_TEXT,
	             url_text(&b->current, b->url_text, sizeof(b->url_text)));
	fw89_el_text(s, root, FW89_EL_FILL | FW89_EL_WRAP, FW89_TEXT_CAPTION, FW89_C_TEXT2,
	             fw89_tr("browser.hint"));
	fw89_el_text(s, root, FW89_EL_FILL | FW89_EL_WRAP, FW89_TEXT_CAPTION, FW89_C_TEXT3,
	             b->status[0] ? b->status : fw89_tr("browser.start_hint"));
	fw89_softkeys(s, fw89_tr("browser.go"), FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool address_done(fw89_screen *s, const char *text, const char **why) {
	struct browser *b = b_of(s);
	struct url u;
	int r = url_parse(&u, text);

	if (r < 0) {
		*why = bad_url_text(r);
		return false;
	}
	/* The editor closes once this returns; the download starts a moment later. */
	if (!b->go)
		b->go = fw89_timer_start(b->app, 1, false, go, b);
	if (!b->go) {
		*why = fw89_tr("browser.no_memory");
		return false;
	}
	b->current = u;
	return true;
}

static void edit(struct browser *b) {
	char text[URL_MAX + 8];
	struct fw89_editor_def def = {
	        .title = fw89_tr("browser.address"),
	        .text = url_text(&b->current, text, sizeof(text)),
	        .ext = "",
	        .max = URL_MAX,
	        .done = address_done,
	};

	fw89_editor_push(b->app, &def, NULL);
}

static bool address_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type == FW89_KEY_PRESS &&
	    (k->role == FW89_ROLE_CENTER || k->role == FW89_ROLE_SOFT_LEFT)) {
		edit(b_of(s));
		return true;
	}
	return false;
}

static const struct fw89_screen_def address_def = {
        .id = "address", .build = address_build, .key = address_key};

/* --- Page screen ---------------------------------------------------------------------------- */

/* The page's links: a screen of their own, since a sheet holds fewer than HTML_LINKS_MAX. */
static void links_row(fw89_screen *s, unsigned i, struct fw89_row *row) {
	row->label = b_of(s)->link_text[i];
	row->flags = FW89_ROW_DATA;
}

static void links_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("browser.links"));
	fw89_list(s, b_of(s)->links.count, FW89_ROW_SINGLE, links_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void links_activate(fw89_screen *s, unsigned row) {
	struct browser *b = b_of(s);

	fw89_screen_pop(s);
	if (row < b->links.count)
		load(b, b->links.link[row].url);
}

static const struct fw89_screen_def links_def = {
        .id = "links", .build = links_build, .activate = links_activate};

static void show_links(fw89_screen *s) {
	struct browser *b = b_of(s);

	if (!b->links.count)
		return;
	/* Without what tells no two links apart on a narrow screen: the scheme, and the host when it
	   is the page's. */
	for (unsigned i = 0; i < b->links.count; i++) {
		const char *url = b->links.link[i].url, *rest = strstr(url, "://");
		struct url u;
		rest = rest ? rest + 3 : url;
		if (url_parse(&u, url) == 0 && u.https == b->current.https &&
		        url_port(&u) == url_port(&b->current) && !strcasecmp(u.host, b->current.host))
			rest = u.path;
		snprintf(b->link_text[i], sizeof(b->link_text[i]), "[%u] %s", i + 1, rest);
	}
	fw89_screen_push(b->app, &links_def, NULL);
}

static void page_build(fw89_screen *s) {
	struct browser *b = b_of(s);
	const char *start;
	size_t len;
	char pill[24];

	fw89_title_data(s, url_of(b));
	if (b->busy) {
		fw89_empty(s, FW89_ICON_GLOBE, fw89_tr("browser.loading"), b->loading.host);
		fw89_softkeys(s, NULL, FW89_ICON_NONE, NULL);
		return;
	}
	if (b->failed || !b->text) {
		if (b->stopped)
			fw89_empty(s, FW89_ICON_GLOBE, b->error, NULL);
		else
			fw89_empty(s, FW89_ICON_WARNING | FW89_ICON_FILL, fw89_tr("browser.failed"), b->error);
		fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	unsigned pages = page_span(b->text, 0, &start, &len);

	if (b->page_no >= pages)
		b->page_no = 0;
	if (pages > 1)
		snprintf(pill, sizeof(pill), "%u/%u", b->page_no + 1, pages);
	else if (b->result.status && b->result.status != 200)
		snprintf(pill, sizeof(pill), "HTTP %d", b->result.status);
	else if (b->current.https)
		snprintf(pill, sizeof(pill), "%s", fw89_tr("browser.https_pill"));
	else
		fw89_format_size(pill, sizeof(pill), b->result.len);
	fw89_title_pill(s, pill);
	page_span(b->text, b->page_no, &start, &len);
	char *text = malloc(len + 1);

	if (text) {
		memcpy(text, start, len);
		text[len] = '\0';
		if (b->turned)
			fw89_empty(s, FW89_ICON_NONE, NULL, NULL); /* forgets how far down the last one was */
		b->turned = false;
		fw89_textview(s, text);
		free(text);
	}
	fw89_softkeys(s, b->links.count ? fw89_tr("browser.links") : NULL, FW89_ICON_NONE,
	              fw89_tr("ui.back"));
}

/* Left and Right: the page of text before or after this one. Centre and the left softkey: the
   links. */
static bool page_key(fw89_screen *s, const struct fw89_key *k) {
	struct browser *b = b_of(s);

	if ((k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT) || b->busy || b->failed ||
	    !b->text)
		return false;
	if (k->role == FW89_ROLE_LEFT || k->role == FW89_ROLE_RIGHT) {
		const char *start;
		size_t len;
		unsigned pages = page_span(b->text, 0, &start, &len);
		int next = (int)b->page_no + (k->role == FW89_ROLE_RIGHT ? 1 : -1);

		if (next < 0 || next >= (int)pages)
			return true;
		b->page_no = (unsigned)next;
		b->turned = true;
		fw89_screen_rebuild(s);
		return true;
	}
	if (k->type == FW89_KEY_PRESS && b->links.count &&
	    (k->role == FW89_ROLE_SOFT_LEFT || k->role == FW89_ROLE_CENTER)) {
		show_links(s);
		return true;
	}
	return false;
}

static const struct fw89_screen_def page_def = {
        .id = "page", .build = page_build, .key = page_key, .destroy = page_destroy};

/* --- The app -------------------------------------------------------------------------------- */

static int browser_create(fw89_app *app) {
	struct browser *b = calloc(1, sizeof(*b));

	if (!b)
		return -ENOMEM;
	b->app = app;
	if (url_parse(&b->current, HOME) != 0)
		b->current.path[0] = '/';
	fw89_app_set_data(app, b);
	return fw89_screen_push(app, &address_def, NULL) ? 0 : -ENOMEM;
}

static void browser_destroy(fw89_app *app) {
	struct browser *b = fw89_app_data(app);

	if (!b)
		return;
	if (b->fetch)
		fetch_drop(b->fetch);
	free(b->result.body);
	free(b->text);
	free(b);
}

static void browser_open(fw89_app *app, const char *arg) {
	if (arg && *arg)
		load(fw89_app_data(app), arg);
}

/*
 * "fw89 browser fetch URL" loads a page and returns at once (its arrival is the "browser:
   loaded" or "browser: failed" line); anything else tells the state. Runs on the UI thread, and
 * ends with the "browser: OK" or "browser: FAIL" line the console tests wait for:
 *   browser: fetching http://example.com/
 *   browser: OK
 *   browser: idle http://example.com/
 */
static int browser_command(fw89_app *app, int argc, char *argv[]) {
	struct browser *b = fw89_app_data(app);

	if (argc > 1 && !strcmp(argv[0], "fetch")) {
		const char *why = load(b, argv[1]);

		if (why) {
			printf("browser: FAIL %s\n", why);
			return -1;
		}
		printf("browser: fetching %s\n", url_of(b));
		printf("browser: OK\n");
		return 0;
	}
	printf("browser: %s %s\n", b->busy ? "loading" : "idle", url_of(b));
	printf("browser: OK\n");
	return 0;
}

const struct fw89_app_def fw89_app_browser = {
        .id = "browser",
        .name = "browser.name",
        .status = "browser.status",
        .icon = FW89_ICON_GLOBE,
        .create = browser_create,
        .destroy = browser_destroy,
        .open = browser_open,
        .command = browser_command,
};
