/* SPDX-License-Identifier: MIT */
/* PDF Viewer keeps the current page on a failed turn and closes stale page dialogs. */
#include <fw89/system/ui.h>
#include "sdk_stand_in_edit.h"
#include "../../../apps/pdfviewer/pdfviewer.c"

static bool no_thread;
struct pdf {
	int dummy;
};
static struct pdf doc;
static int open_error;
static enum fw89_card_state card;
enum fw89_card_state fw89_card_get_state(void) {
	return card;
}

struct pdf_job *pdf_job_start(const char *path, struct pdf *pdf, unsigned page,
        const struct fw89_picture_options *box, int *err, fw89_app *app, int notify) {
	(void)app;
	(void)notify;
	(void)path;
	(void)pdf;
	(void)page;
	(void)box;
	*err = no_thread ? -EAGAIN : 0;
	return no_thread ? NULL : (struct pdf_job *)&doc;
}
bool pdf_job_done(const struct pdf_job *j) {
	(void)j;
	return true;
}
int pdf_job_finish(struct pdf_job *j, struct pdf **pdf, char **text, struct bitmap **scan) {
	(void)j;
	*text = NULL;
	*scan = NULL;
	*pdf = open_error ? NULL : &doc;
	return open_error;
}
void pdf_job_drop(struct pdf_job *j) {
	(void)j;
}
unsigned pdf_pages(const struct pdf *pdf) {
	return pdf ? 5 : 0;
}
void pdf_close(struct pdf *pdf) {
	(void)pdf;
}
int fw89_theme_size(enum fw89_size size) {
	(void)size;
	return 100;
}
void fw89_screen_set_title_badge(fw89_screen *s, const char *pill) {
	(void)s;
	(void)pill;
}
void fw89_textview(fw89_screen *s, const char *text) {
	(void)s;
	(void)text;
}
fw89_element fw89_screen_set_panel(fw89_screen *s, enum fw89_gap gap) {
	(void)s;
	(void)gap;
	return (fw89_element){0};
}
fw89_element fw89_panel_add_box(fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_gap gap) {
	(void)s;
	(void)flags;
	(void)gap;
	return parent;
}
fw89_element fw89_panel_add_image(fw89_screen *s, fw89_element parent, uint32_t flags, const uint16_t *px, int w,
        int h, int stride) {
	(void)s;
	(void)flags;
	(void)px;
	(void)w;
	(void)h;
	(void)stride;
	return parent;
}

static struct pdfviewer *d;

static void finish(void) {
	while (d->job)
		poll_job(d);
}

int main(void) {
	const struct fw89_app_definition *app = &fw89_app_pdfviewer;
	CHECK(app->hidden_in_menu && !strcmp(app->id, "pdfviewer"));
	CHECK(app->create(&the_app) == 0);
	d = the_app.data;
	fw89_screen *first = the_app.top;

	/* The page number of a PDF is asked for. */
	app->open(&the_app, "/data/a.pdf");
	finish();
	page_choice(first, 0);
	CHECK(the_app.top != first);
	app->open(&the_app, "/data/b.pdf");
	CHECK(the_app.top == first);
	finish();

	/* The Pages sheet of a PDF, chosen from after another that can't be opened. */
	open_error = -EINVAL;
	app->open(&the_app, "/data/broken.pdf");
	finish();
	page_choice(first, 2);
	CHECK(!d->job && d->page == 0);
	page_choice(first, 0);
	CHECK(the_app.top == first);

	/* Why it can't be opened. */
	static const struct {
		int err, card;
		const char *path, *line, *hint;
	} why[] = {
	        {-EINVAL, FW89_CARD_MOUNTED, "/data/a.pdf", "documents.error", ""},
	        {-ENOTSUP, FW89_CARD_MOUNTED, "/data/a.pdf", "documents.encrypted", ""},
	        {-EFBIG, FW89_CARD_MOUNTED, "/card/a.pdf", "documents.error", "documents.pdf_large"},
	        {-ENOMEM, FW89_CARD_MOUNTED, "/card/a.pdf", "documents.error", "ui.no_memory"},
	        {-ENOENT, FW89_CARD_MOUNTED, "/card/a.pdf", "documents.error", "files.err_gone"},
	        {-ENOENT, FW89_CARD_NONE, "/card/a.pdf", "documents.error", "files.err_removed"},
	        {-ENOENT, FW89_CARD_NONE, "/data/a.pdf", "documents.error", "files.err_gone"},
	};
	for (unsigned i = 0; i < sizeof(why) / sizeof(*why); i++) {
		open_error = why[i].err;
		card = why[i].card;
		app->open(&the_app, why[i].path);
		finish();
		CHECK(!strcmp(empty_line, why[i].line) && !strcmp(empty_hint, why[i].hint));
	}

	open_error = 0;
	app->open(&the_app, "/data/c.pdf");
	finish();

	/* A page job that can't start: the page shown and the keys stay. */
	const struct fw89_key right = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_RIGHT};
	no_thread = true;
	CHECK(key(first, &right) && !d->job && !d->err && d->pdf && d->page == 0);
	no_thread = false;
	CHECK(key(first, &right) && d->page == 1);
	finish();

	fw89_screen_pop(first);
	app->destroy(&the_app);
	return failures != 0;
}
