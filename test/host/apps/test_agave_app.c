/* SPDX-License-Identifier: MIT */
/*
 * Agave's screens (third_party/fw89-agave, src/app.c) when another app opens a link in a browser that
 * runs: the page is in front, and nothing of the page before it is used for the new one. Its worker
 * and the download manager are stand-ins. The source is the copy for this SDK (tools/agave/sdk-1.patch).
 */
#include "sdk_stand_in_edit.h"

#include "app.c"

static char picked[URL_MAX + 1];
static struct page *page;
static bool no_memory;

int worker_start(struct page *p) {
	page = p;
	return no_memory ? -1 : 0;
}
void worker_close(struct page *p) {
	free(p->back);
	free(p);
}
void downloads_pick(struct downloads *d, const char *url, bool cookies) {
	(void)d;
	(void)cookies;
	snprintf(picked, sizeof(picked), "%s", url);
}
void downloads_show(struct downloads *d) {
	(void)d;
}
void downloads_poll(struct downloads *d) {
	(void)d;
}
void downloads_clear_cookies(struct downloads *d) {
	(void)d;
}
void downloads_close(struct downloads *d) {
	(void)d;
}
bool downloads_pending(struct downloads *d) {
	(void)d;
	return false;
}
int collection_find(const struct collection *c, const char *url) {
	(void)c;
	(void)url;
	return -1;
}
bool focus_visible(struct page *p, enum command cmd, int dx, int dy, int *top, int *bottom) {
	(void)p;
	(void)cmd;
	(void)dx;
	(void)dy;
	(void)top;
	(void)bottom;
	return false;
}
void history_trim(struct page *p, bool all) {
	(void)p;
	(void)all;
}
bool image_ready(void) {
	return false;
}
void meter_build(fw89_screen *s, struct meter *m) {
	(void)s;
	(void)m;
}
void meter_update(fw89_screen *s, struct meter *m, uint32_t n, uint32_t total) {
	(void)s;
	(void)m;
	(void)n;
	(void)total;
}
void reader_open(struct reader *r, const char *text, int width) {
	(void)r;
	(void)text;
	(void)width;
}
void reader_layout(struct reader *r, const char *text, int height) {
	(void)r;
	(void)text;
	(void)height;
}
bool reader_move(struct reader *r, const char *text, int direction, bool whole) {
	(void)r;
	(void)text;
	(void)direction;
	(void)whole;
	return false;
}

void fw89_app_close(fw89_app *app) {
	(void)app;
}
int fw89_display_width(void) {
	return 132;
}
int fw89_display_height(void) {
	return 176;
}
int fw89_theme_size(enum fw89_size size) {
	(void)size;
	return 16;
}
int fw89_text_line_height(enum fw89_text_style style) {
	(void)style;
	return 12;
}
void fw89_element_redraw_image(fw89_screen *s, fw89_element e) {
	(void)s;
	(void)e;
}
void fw89_element_redraw_image_part(fw89_screen *s, fw89_element e, int x, int y, int w, int h) {
	(void)s;
	(void)e;
	(void)x;
	(void)y;
	(void)w;
	(void)h;
}
void fw89_element_set_max_lines(fw89_screen *s, fw89_element e, unsigned lines) {
	(void)s;
	(void)e;
	(void)lines;
}
void fw89_element_set_text(fw89_screen *s, fw89_element e, const char *text) {
	(void)s;
	(void)e;
	(void)text;
}
fw89_element fw89_screen_set_panel(fw89_screen *s, enum fw89_gap gap) {
	(void)s;
	(void)gap;
	return (fw89_element){0};
}
fw89_element fw89_panel_add_box(fw89_screen *s, fw89_element in, unsigned flags, enum fw89_gap gap) {
	(void)s;
	(void)flags;
	(void)gap;
	return in;
}
fw89_element fw89_panel_add_text(fw89_screen *s, fw89_element in, unsigned flags,
        enum fw89_text_style style, enum fw89_color color, const char *text) {
	(void)s;
	(void)flags;
	(void)style;
	(void)color;
	(void)text;
	return in;
}
fw89_element fw89_panel_add_image(fw89_screen *s, fw89_element in, unsigned flags,
        const uint16_t *pixels, int w, int h, int stride) {
	(void)s;
	(void)flags;
	(void)pixels;
	(void)w;
	(void)h;
	(void)stride;
	return in;
}
void fw89_panel_get_inner_size(fw89_screen *s, int *w, int *h) {
	(void)s;
	if (w)
		*w = 132;
	if (h)
		*h = 130;
}
void fw89_screen_set_text_view(fw89_screen *s, const char *text, enum fw89_text_view_style view) {
	(void)s;
	(void)text;
	(void)view;
}
void fw89_screen_set_title_badge(fw89_screen *s, const char *text) {
	(void)s;
	(void)text;
}
/* A menu or a dialog belongs to its screen; the last one shown there takes the place of another. */
void fw89_options_menu_show(fw89_screen *s, const struct fw89_options_menu *menu) {
	(void)s;
	dialog_title = menu->title;
}
void fw89_progress_dialog_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancelled)(fw89_screen *s)) {
	CHECK(s == the_app.top);
	(void)icon;
	(void)cancelled;
	dialog_title = title;
}
void fw89_progress_dialog_close(fw89_screen *s) {
	(void)s;
	dialog_title = NULL;
}

static void forget(void) {
	while (page->count) {
		struct link *l = &page->links[--page->count];
		while (l->choice_count)
			free(l->choices[--l->choice_count].label);
		free(l->choices);
	}
}
/* The worker's end of a command: the page asked for is there, with a field of each kind. */
static void finish(bool offer) {
	struct ui *u = fw89_app_data(&the_app);
	CHECK(u->busy);
	if (!offer && page->cmd == OPEN) {
		forget();
		strcpy(page->address, page->requested);
		page->loaded = true;
		page->links[0] = (struct link){.kind = 4, .label = "list", .choice_count = 2, .selected = 1};
		page->links[0].choices = calloc(2, sizeof(struct choice));
		page->links[0].choices[0] = (struct choice){strdup("one"), 4, false};
		page->links[0].choices[1] = (struct choice){strdup("two"), 6, true};
		page->links[1] = (struct link){.kind = 2, .label = "text", .value = "abc"};
		page->count = 2;
	}
	page->offer = offer;
	page->changed = true;
	fire_timers();
}
static bool page_in_front(const char *address) {
	struct ui *u = fw89_app_data(&the_app);
	return the_app.top == u->screen && !u->overlay && !dialog_title && u->busy && page->cmd == OPEN &&
	       !strcmp(page->requested, address);
}

int main(void) {
	/* The app manager tells the user of -ENOMEM only. */
	no_memory = true;
	CHECK(agave_app.create(&the_app) == -ENOMEM);
	no_memory = false;
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	for (unsigned i = 0; i < sizeof(timers) / sizeof(timers[0]); i++) {
		free(timers[i]);
		timers[i] = NULL;
	}

	CHECK(agave_app.create(&the_app) == 0);
	struct ui *u = fw89_app_data(&the_app);
	finish(false);
	CHECK(!u->busy);

	/* On a list of choices: it is closed before the page it belongs to goes. */
	activate(u, 0);
	CHECK(the_app.top->def == &choices && the_app.top->rows == 2);
	struct fw89_row line = {0};
	the_app.top->row(the_app.top, 1, &line);
	CHECK(!strcmp(line.label, "two") && line.on);
	agave_app.open(&the_app, "http://b.test/");
	CHECK(page_in_front("http://b.test/"));
	finish(false);
	CHECK(!u->busy && !strcmp(u->current, "http://b.test/"));

	/* In a field of the page, or on a list on top of another screen. */
	activate(u, 1);
	CHECK(the_app.top->def == &editor_def);
	agave_app.open(&the_app, "http://c.test/");
	CHECK(page_in_front("http://c.test/") && !page->input[0]);
	finish(false);
	show_links(u);
	activate(u, 0);
	agave_app.open(&the_app, "http://d.test/");
	CHECK(page_in_front("http://d.test/"));
	finish(false);

	/* The menu is the page's own. */
	show_menu(u->screen, false);
	CHECK(dialog_title);
	agave_app.open(&the_app, "http://e.test/");
	CHECK(page_in_front("http://e.test/"));
	finish(false);

	/* Something that is no address leaves all as it is. */
	activate(u, 0);
	agave_app.open(&the_app, NULL);
	agave_app.open(&the_app, "mailto:a b");
	CHECK(the_app.top->def == &choices && u->overlay && !u->busy);

	/* Choices that went don't count, whatever the list still shows. */
	forget();
	fw89_row_callback row_of = the_app.top->row;
	line = (struct fw89_row){0};
	row_of(the_app.top, 1, &line);
	choose(the_app.top, 1);
	CHECK(!line.label && the_app.top->def == &choices && !u->busy);
	fw89_screen_pop(the_app.top);

	/* A file is saved from the address in the question. */
	open_page(u, "http://f.test/file", PUSH);
	finish(true);
	CHECK(dialog_title && !strcmp(dialog_title, "Download file?") && u->overlay);
	strcpy(page->requested, "http://other.test/");
	dialog_done(u->screen, true);
	CHECK(!strcmp(picked, "http://f.test/file"));
	dialog_title = NULL;
	open_page(u, "http://g.test/file", PUSH);
	finish(true);
	agave_app.open(&the_app, "http://h.test/");
	CHECK(page_in_front("http://h.test/"));
	finish(false);

	forget();
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	agave_app.destroy(&the_app);
	for (unsigned i = 0; i < sizeof(timers) / sizeof(timers[0]); i++)
		free(timers[i]);
	printf("test_agave_app: %s\n", failures ? "FAIL" : "OK");
	return failures != 0;
}
