/* SPDX-License-Identifier: MIT */
/* What the browser's page screen (apps/browser/browser.c) says of a download's end. The fetch is a
 * stand-in that ends as the test wants. */
#include "sdk_stand_in_edit.h"

#include "browser.c"

static struct fetch_result ends;
static char shown[256];
static bool at_top;

fetch *fetch_start(const struct url *u, int prio, int *err) {
	(void)u;
	(void)prio;
	*err = 0;
	return (fetch *)&ends;
}
void fetch_get(fetch *f, struct fetch_progress *out) {
	(void)f;
	*out = (struct fetch_progress){.finished = true};
}
void fetch_cancel(fetch *f) {
	(void)f;
}
void fetch_drop(fetch *f) {
	(void)f;
}
int fetch_finish(fetch *f, struct fetch_result *res) {
	(void)f;
	*res = ends;
	return ends.err;
}

void fw89_textview(fw89_screen *s, const char *text) {
	at_top = s->empty; /* the UI's fw89_empty() puts the scroll position back, a rebuild keeps it */
	snprintf(shown, sizeof(shown), "%s", text);
}
void fw89_title_pill(fw89_screen *s, const char *pill) {
	(void)s;
	(void)pill;
}
void fw89_progress_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancel)(fw89_screen *s)) {
	(void)s;
	(void)icon;
	(void)title;
	(void)cancel;
}
void fw89_progress_update(
        fw89_screen *s, const char *name, const char *step, unsigned pct, const char *detail) {
	(void)s;
	(void)name;
	(void)step;
	(void)pct;
	(void)detail;
}
void fw89_progress_close(fw89_screen *s) {
	(void)s;
}
void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%u", (unsigned)bytes);
}
const char *fw89_trn(const char *key, long n, char *buf, size_t len) {
	(void)key;
	snprintf(buf, len, "%ld", n);
	return buf;
}
fw89_el fw89_panel(fw89_screen *s, int gap) {
	(void)s;
	(void)gap;
	return (fw89_el){0};
}
fw89_el fw89_el_text(
        fw89_screen *s, fw89_el parent, unsigned flags, int style, int color, const char *text) {
	(void)s;
	(void)flags;
	(void)style;
	(void)color;
	(void)text;
	return parent;
}

static struct browser *get(struct fetch_result r, const char *body) {
	struct browser *b = the_app.data;
	ends = r;
	if (body) {
		ends.body = strdup(body);
		ends.len = strlen(body);
	}
	dialog_done = NULL;
	dialog_title = NULL;
	shown[0] = 0;
	browser_open(&the_app, "http://a/");
	fire_timers();
	CHECK(!b->busy);
	return b;
}

int main(void) {
	CHECK(browser_create(&the_app) == 0);
	const struct fetch_result ok = {.status = 200, .reason = "OK", .content_type = "text/plain"};

	/* The headers came, the page didn't: why not, never the server's "OK". */
	struct fetch_result r = ok;
	r.err = -ETIMEDOUT;
	struct browser *b = get(r, NULL);
	CHECK(b->failed && !b->stopped && dialog_title && !strcmp(b->error, "browser.timeout"));
	r.err = -EIO;
	r.tls_error = FW89_TLS_ERR_MEMORY;
	b = get(r, NULL);
	CHECK(!strcmp(b->error, "browser.no_memory"));

	/* The user's Cancel is no failure. */
	r = ok;
	r.err = -ECANCELED;
	b = get(r, NULL);
	CHECK(b->stopped && !dialog_title && !strcmp(b->error, "browser.stopped"));

	/* An answer without a page still says its status. */
	r = (struct fetch_result){.status = 304, .reason = "Not Modified"};
	b = get(r, NULL);
	CHECK(b->failed && !b->stopped && !strcmp(b->error, "HTTP 304 Not Modified"));

	b = get(ok, "whole");
	CHECK(!b->failed && !b->stopped && !strcmp(shown, "whole"));
	r = ok;
	r.incomplete = true;
	get(r, "part");
	CHECK(!strcmp(shown, "part\n\nbrowser.incomplete\n"));
	r.content_type[0] = 0;
	get(r, "<p>part</p>");
	CHECK(strstr(shown, "part") && strstr(shown, "browser.incomplete"));

	/* Links by what tells them apart: neither the scheme nor the page's own host. */
	r = ok;
	r.content_type[0] = 0;
	b = get(r, "<a href=/one>1</a> <a href='http://a:80/two?x'>2</a> <a href=http://b/three>3</a> "
	           "<a href=https://a/four>4</a>");
	CHECK(b->links.count == 4);
	show_links(b->page);
	CHECK(!strcmp(b->link_text[0], "[1] /one") && !strcmp(b->link_text[1], "[2] /two?x"));
	CHECK(!strcmp(b->link_text[2], "[3] b/three") && !strcmp(b->link_text[3], "[4] a/four"));
	fw89_screen_pop(the_app.top);

	/* Letters of an encoding FW89 doesn't have: said, not a blank page. */
	r = ok;
	strcpy(r.content_type, "text/html; charset=big5");
	b = get(r, "\xA7\xDA");
	CHECK(b->failed && !b->stopped && !strcmp(b->error, "browser.no_charset: big5"));
	strcpy(r.content_type, "text/html; charset=windows-1251");
	b = get(r, "<p>\xCF\xF0</p>");
	CHECK(!b->failed && strstr(shown, "\xD0\x9F\xD1\x80"));

	/* The next page of a long text starts at its top; the same one built again stays where it is. */
	static char text[PAGE_MAX + 100];
	memset(text, 'x', sizeof(text) - 1);
	text[PAGE_MAX - 1] = '\n';
	b = get(ok, text);
	CHECK(!at_top);
	const struct fw89_key right = {.type = FW89_KEY_PRESS, .role = FW89_ROLE_RIGHT};
	CHECK(page_key(the_app.top, &right) && b->page_no == 1 && at_top);
	fw89_screen_rebuild(the_app.top);
	CHECK(!at_top);
	at_top = false;
	CHECK(page_key(the_app.top, &right) && b->page_no == 1 && !at_top);

	while (the_app.top)
		fw89_screen_pop(the_app.top);
	browser_destroy(&the_app);
	return failures != 0;
}
