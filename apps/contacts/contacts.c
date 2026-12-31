/* SPDX-License-Identifier: MIT */
/*
 * Contacts (doc/ui/README.md, "Contacts"): the list, a contact, its editor, import and export.
 * The store is the SDK's (fw89/contacts.h), and so is the list, which other apps show too.
 *
 * fw89_app_start("contacts", ARG): the path of a .vcf file asks whether to import it, and
 * "add:NUMBER" keeps a number, in a new contact or one of those there, and "show:ID" shows one.
 */
#include <fw89/system/call.h>
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include <fw89/system/ui.h>
#include <fw89/system/contacts.h>
#include <fw89/system/t9.h>
#include <fw89/clock.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/fw89.h>
#include <fw89/system/contact_photo.h>
#include <pthread.h>
#include <stdatomic.h>

enum {
	ROW_NAME,
	ROW_NUMBER,
	ROW_EMAIL = ROW_NUMBER + FW89_CONTACT_MAX_NUMBERS,
	ROW_NOTE,
	ROW_BIRTHDAY,
	ROW_REMIND, /* only with a birthday */
	ROWS
};

struct photo_job {
	pthread_t thread;
	atomic_bool done;
	int timer;
	unsigned edge;
	char source[512], dest[128];
	struct contact_photo image;
	int error;
};
struct state {
	struct photo_job *photo_job;
	fw89_screen *detail;
	struct contact_photo photo;
	bool has_photo;
	fw89_app *app;
	fw89_screen *list;
	fw89_screen *edit, *add, *transfer; /* while they are open */
	bool phone; /* calls and messages */
	struct fw89_contact shown, edited, saved;
	struct fw89_birthday shown_birthday, birthday, saved_birthday;
	uint8_t rows[ROWS], nrows; /* of the contact shown; enum values */
	uint8_t erows[ROWS], nerows; /* of the editor */
	unsigned field; /* the row being edited or read */
	char number[FW89_PHONE_NUMBER_MAX + 1]; /* to be added */
	char next[FW89_PHONE_NUMBER_MAX + 1];   /* one that came during an edit or an import */
	/* Import and export */
	bool exporting, report; /* report: the console's import prints how it went */
	uint8_t step, percent;
	uint32_t started, drawn;
	int timer;
	fw89_contact_job *job;
	char path[256], text[512];
};

static const char *const kinds[FW89_PHONE_NUMBER_KIND_COUNT] = {
        "contacts.mobile", "contacts.home", "contacts.work", "contacts.kind_other"};

static void failed(int err) {
	const char *key = "contacts.save_failed";
	if (err == -E2BIG)
		key = "contacts.full";
	else if (err == -ENOSPC)
		key = "files.err_phone_full";
	else if (err == -ENOMEM)
		key = "history.memory";
	fw89_error_show(fw89_tr(key));
}

/* --- Calls and messages --------------------------------------------------------------------- */

static bool have_messages(void) {
	for (unsigned i = 0; i < fw89_app_count(); i++)
		if (!strcmp(fw89_app_at(i)->id, "messages"))
			return true;
	return false;
}

static void message(const char *number) {
	char arg[8 + FW89_PHONE_NUMBER_MAX];
	snprintf(arg, sizeof(arg), "to:%s", number);
	fw89_app_start("messages", arg);
}

/* --- The editor ----------------------------------------------------------------------------- */

static char *field(struct fw89_contact *c, unsigned row, size_t *cap) {
	*cap = row == ROW_NAME ? sizeof(c->name) : row == ROW_EMAIL ? sizeof(c->email) : sizeof(c->note);
	return row == ROW_NAME ? c->name : row == ROW_EMAIL ? c->email : c->note;
}

static bool is_number(unsigned row) {
	return row >= ROW_NUMBER && row < ROW_NUMBER + FW89_CONTACT_MAX_NUMBERS;
}

/* A line of text for a row: a note has several. */
static const char *one_line(const char *text) {
	static char line[sizeof(((struct fw89_contact *)0)->note)];
	size_t i = 0;
	for (; text[i] && i + 1 < sizeof(line); i++)
		line[i] = text[i] == '\n' ? ' ' : text[i];
	line[i] = 0;
	return line;
}

static void time_string(char *buf, size_t len, int minute) {
	int32_t h24 = 1;
	int h = minute / 60;
	fw89_system_setting_get(FW89_SYSTEM_SETTING_CLOCK_24H, &h24);
	if (h24)
		snprintf(buf, len, "%02d:%02d", h, minute % 60);
	else
		snprintf(buf, len, "%d:%02d %s", (h + 11) % 12 + 1, minute % 60, h < 12 ? "AM" : "PM");
}

static void birthday_row(const struct fw89_birthday *b, unsigned row, struct fw89_row *r) {
	static char line[80];
	char time[16];
	line[0] = 0;
	if (row == ROW_REMIND) {
		r->label = fw89_tr("contacts.remind");
		time_string(time, sizeof(time), b->remind_at_minute);
		if (b->remind_at_minute >= 0)
			snprintf(line, sizeof(line), "%s, %s", fw89_tr("contacts.remind_day"), time);
		else
			snprintf(line, sizeof(line), "%s", fw89_tr("contacts.remind_off"));
	} else {
		r->label = fw89_tr("contacts.birthday");
		if (b->month && b->year)
			snprintf(line, sizeof(line), "%02u.%02u.%04u", b->day, b->month, b->year);
		else if (b->month)
			snprintf(line, sizeof(line), "%02u.%02u", b->day, b->month);
	}
	r->second_line = line;
}

static void contact_row(const struct fw89_contact *c, const struct fw89_birthday *b, unsigned row,
        struct fw89_row *r) {
	r->second_line_large = true;
	r->second_line_scrolls = true;
	if (row == ROW_BIRTHDAY || row == ROW_REMIND)
		birthday_row(b, row, r);
	else if (is_number(row)) {
		r->label = fw89_tr(kinds[c->numbers[row - ROW_NUMBER].kind]);
		r->second_line = c->numbers[row - ROW_NUMBER].number;
	} else {
		r->label = fw89_tr(row == ROW_NAME    ? "contacts.field_name"
		                   : row == ROW_EMAIL ? "contacts.email"
		                                      : "contacts.note");
		r->second_line = one_line(row == ROW_NAME ? c->name : row == ROW_EMAIL ? c->email : c->note);
	}
}

static void edit_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct state *st = fw89_screen_data(s);
	unsigned row = st->erows[i];
	contact_row(&st->edited, &st->birthday, row, r);
	if (is_number(row) && !*r->second_line)
		r->label = fw89_tr("contacts.number");
	if (!*r->second_line)
		r->second_line = fw89_tr("contacts.enter");
}

/* The numbers there are and one more; the others move up. */
static void edit_rows(struct state *st) {
	struct fw89_contact *c = &st->edited;
	unsigned n = 0;
	for (unsigned i = 0; i < FW89_CONTACT_MAX_NUMBERS; i++)
		if (c->numbers[i].number[0]) {
			if (n != i) {
				c->numbers[n] = c->numbers[i];
				memset(&c->numbers[i], 0, sizeof(c->numbers[i]));
			}
			n++;
		}
	st->nerows = 0;
	st->erows[st->nerows++] = ROW_NAME;
	for (unsigned i = 0; i <= n && i < FW89_CONTACT_MAX_NUMBERS; i++)
		st->erows[st->nerows++] = (uint8_t)(ROW_NUMBER + i);
	st->erows[st->nerows++] = ROW_EMAIL;
	st->erows[st->nerows++] = ROW_BIRTHDAY;
	if (st->birthday.month)
		st->erows[st->nerows++] = ROW_REMIND;
	st->erows[st->nerows++] = ROW_NOTE;
}

static void edit_build(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	edit_rows(st);
	fw89_screen_set_title(s, fw89_tr(st->edited.id ? "contacts.edit" : "contacts.new"));
	fw89_screen_set_list(s, st->nerows, FW89_ROW_DOUBLE, edit_row, 0);
	fw89_screen_set_softkeys(s, fw89_tr("contacts.save"), FW89_ICON_PENCIL_SIMPLE, fw89_tr("ui.back"));
}

static bool number_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct state *st = fw89_screen_data(s);
	char number[FW89_PHONE_NUMBER_MAX + 1];
	size_t n = 0, end = fw89_phone_number_dialed_length(text);
	for (size_t i = 0; text[i]; i++) {
		if (strchr(" -()", text[i]))
			continue;
		if (i < end && !strchr("0123456789*#", text[i]) && !(text[i] == '+' && !n)) {
			*why = fw89_tr("messages.invalid");
			return false;
		}
		number[n++] = text[i];
	}
	number[n] = 0;
	if (n && strcspn(number, "0123456789") >= fw89_phone_number_dialed_length(number)) {
		*why = fw89_tr("messages.invalid");
		return false;
	}
	struct fw89_contact *c = &st->edited;
	char *to = c->numbers[st->field - ROW_NUMBER].number;
	memset(to, 0, sizeof(number)); /* edit_key() compares whole contacts */
	memcpy(to, number, n);
	return true;
}

static bool text_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct state *st = fw89_screen_data(s);
	size_t cap;
	char *to = field(&st->edited, st->field, &cap);
	text += strspn(text, " ");
	size_t len = strlen(text);
	while (len && text[len - 1] == ' ')
		len--;
	if (len >= cap) {
		*why = fw89_tr("contacts.long");
		return false;
	}
	memset(to, 0, cap);
	memcpy(to, text, len);
	return true;
}

/* DDMMYYYY, DDMM without the year, or nothing. */
static bool birthday_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct state *st = fw89_screen_data(s);
	struct fw89_birthday b = {.remind_at_minute = st->birthday.remind_at_minute};
	size_t len = strlen(text);
	if (len) {
		static const uint8_t days[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
		unsigned day = 0, month = 0, year = 0;
		int n = (len == 4 || len == 8) ? sscanf(text, "%2u%2u%4u", &day, &month, &year) : 0;
		struct fw89_date_time now;
		fw89_clock_get(&now);
		bool leap = !(year % 4) && (year % 100 || !(year % 400));
		if (n < 2 || !month || month > 12 || !day || day > days[month - 1] ||
		        (n == 3 && (year < 1850 || (int)year > now.year ||
		                           (month == 2 && day == 29 && !leap)))) {
			*why = fw89_tr("contacts.birthday_invalid");
			return false;
		}
		b.year = (uint16_t)year;
		b.month = (uint8_t)month;
		b.day = (uint8_t)day;
	} else {
		b.remind_at_minute = -1;
	}
	st->birthday = b;
	return true;
}

static bool remind_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct state *st = fw89_screen_data(s);
	int t = atoi(text);
	if (strlen(text) != 4 || t >= 2400 || t % 100 >= 60) {
		*why = fw89_tr("alarm.time_invalid");
		return false;
	}
	st->birthday.remind_at_minute = (int16_t)(t / 100 * 60 + t % 100);
	return true;
}

static void remind_choice(fw89_screen *s, int i) {
	struct state *st = fw89_screen_data(s);
	if (i == 0) {
		st->birthday.remind_at_minute = -1;
		fw89_screen_rebuild(s);
	} else if (i == 1) {
		char text[8];
		int t = st->birthday.remind_at_minute < 0 ? 9 * 60 : st->birthday.remind_at_minute; /* the stock's default */
		snprintf(text, sizeof(text), "%02d%02d", t / 60, t % 60);
		struct fw89_editor_definition e = {.title = fw89_tr("alarm.time_format"),
		        .text = text,
		        .max_characters = 4,
		        .start_with_digits = true,
		        .done = remind_done};
		fw89_editor_push(st->app, &e, st);
	}
}

static void edit_birthday(struct state *st) {
	const struct fw89_birthday *b = &st->birthday;
	char text[16] = "";
	if (b->month)
		snprintf(text, sizeof(text), b->year ? "%02u%02u%04u" : "%02u%02u", b->day, b->month, b->year);
	struct fw89_editor_definition e = {.title = fw89_tr("contacts.birthday_format"),
	        .text = text,
	        .max_characters = 8,
	        .start_with_digits = true,
	        .done = birthday_done};
	fw89_editor_push(st->app, &e, st);
}

static void edit_field(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	struct fw89_contact *c = &st->edited;
	struct fw89_editor_definition e = {0};
	if (is_number(st->field)) {
		e.title = fw89_tr("contacts.number");
		e.text = c->numbers[st->field - ROW_NUMBER].number;
		e.max_characters = FW89_PHONE_NUMBER_MAX;
		e.done = number_done;
	} else {
		size_t cap;
		e.text = field(c, st->field, &cap);
		e.title = fw89_tr(st->field == ROW_NAME    ? "contacts.field_name"
		                  : st->field == ROW_EMAIL ? "contacts.email"
		                                           : "contacts.note");
		e.max_characters = (unsigned)cap - 1;
		e.done = text_done;
	}
	if (st->field == ROW_NOTE)
		fw89_prose_push(st->app, &e, st);
	else if (is_number(st->field))
		fw89_number_push(st->app, &e, st);
	else if (st->field == ROW_NAME)
		fw89_name_push(st->app, &e, st);
	else
		fw89_editor_push(st->app, &e, st);
}

static void kind_chosen(fw89_screen *s, int i) {
	struct state *st = fw89_screen_data(s);
	if (i < 0)
		return;
	st->edited.numbers[st->field - ROW_NUMBER].kind = (uint8_t)i;
	fw89_screen_rebuild(s);
}

static void number_choice(fw89_screen *s, int i) {
	struct state *st = fw89_screen_data(s);
	if (i == 0) {
		edit_field(s);
	} else if (i == 1) {
		const char *items[FW89_PHONE_NUMBER_KIND_COUNT];
		for (unsigned k = 0; k < FW89_PHONE_NUMBER_KIND_COUNT; k++)
			items[k] = fw89_tr(kinds[k]);
		fw89_sheet(s, fw89_tr("contacts.kind"), items, FW89_PHONE_NUMBER_KIND_COUNT,
		        st->edited.numbers[st->field - ROW_NUMBER].kind, kind_chosen);
	} else if (i == 2) {
		memset(&st->edited.numbers[st->field - ROW_NUMBER], 0, sizeof(st->edited.numbers[0]));
		fw89_screen_rebuild(s);
	}
}

static void edit_activate(fw89_screen *s, unsigned i) {
	struct state *st = fw89_screen_data(s);
	st->field = st->erows[i];
	if (is_number(st->field) && st->edited.numbers[st->field - ROW_NUMBER].number[0]) {
		const char *items[] = {
		        fw89_tr("tools.edit"), fw89_tr("contacts.kind"), fw89_tr("contacts.remove")};
		fw89_sheet(s, st->edited.numbers[st->field - ROW_NUMBER].number, items, 3, 0, number_choice);
	} else if (st->field == ROW_BIRTHDAY) {
		edit_birthday(st);
	} else if (st->field == ROW_REMIND) {
		const char *items[] = {fw89_tr("contacts.remind_off"), fw89_tr("contacts.remind_day")};
		fw89_sheet(s, fw89_tr("contacts.remind"), items, 2, st->birthday.remind_at_minute >= 0, remind_choice);
	} else {
		edit_field(s);
	}
}

static void show(struct state *st);

/* The number that had to wait for the screen just closed. */
static void add_next(struct state *st) {
	char arg[8 + FW89_PHONE_NUMBER_MAX];
	if (!st->next[0])
		return;
	snprintf(arg, sizeof(arg), "add:%s", st->next);
	st->next[0] = 0;
	fw89_app_start("contacts", arg);
}

static void save(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	if (!st->edited.name[0]) {
		fw89_toast_show(fw89_tr("contacts.need_name"), FW89_ICON_INFO);
		st->field = ROW_NAME;
		edit_field(s);
		return;
	}
	bool added = !st->edited.id;
	int err = fw89_contact_save_birthday(&st->edited, &st->birthday);
	if (err == -ENOENT) {
		/* Deleted meanwhile: what was typed is still worth keeping. */
		st->edited.id = 0;
		err = fw89_contact_save_birthday(&st->edited, &st->birthday);
	}
	if (err) {
		failed(err);
		return;
	}
	if (strcmp(st->edited.name, st->saved.name))
		fw89_t9_dictionary_learn_name(st->edited.name);
	if (!added) {
		char old[128], dest[128];
		if (!photo_path(&st->saved, old) && !photo_path(&st->edited, dest) && strcmp(old, dest) &&
		        photo_read(&st->saved, &st->photo) &&
		        !fw89_file_replace(dest, &st->photo, sizeof(st->photo)))
			unlink(old);
	}
	st->shown = st->edited;
	st->shown_birthday = st->birthday;
	fw89_toast_show(fw89_tr("contacts.saved"), FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL);
	fw89_screen_pop(s);
	if (st->add)
		fw89_screen_pop(st->add); /* back to where the number came from */
	else if (added)
		show(st);
	add_next(st);
}

static void discard(fw89_screen *s, bool yes) {
	struct state *st = fw89_screen_data(s);
	if (!yes)
		return;
	fw89_screen_pop(s);
	add_next(st);
}

static bool edit_key(fw89_screen *s, const struct fw89_key *k) {
	struct state *st = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		save(s);
		return true;
	}
	if ((k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END) &&
	        (memcmp(&st->edited, &st->saved, sizeof(st->edited)) ||
	                memcmp(&st->birthday, &st->saved_birthday, sizeof(st->birthday)))) {
		struct fw89_dialog d = {.icon = FW89_ICON_WARNING | FW89_ICON_FILL,
		        .tone = FW89_DIALOG_WARNING,
		        .title = fw89_tr("contacts.discard"),
		        .accept_label = fw89_tr("contacts.discard_ok"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = discard};
		fw89_dialog_show(s, &d);
		return true;
	}
	if (k->role == FW89_KEY_ROLE_SOFT_RIGHT) {
		discard(s, true);
		return true;
	}
	return false;
}

static void edit_destroy(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	st->edit = NULL;
}

static const struct fw89_screen_definition editor = {.id = "contact-edit",
        .build = edit_build,
        .key = edit_key,
        .row_chosen = edit_activate,
        .destroy = edit_destroy};

/* c may be NULL for a new contact; a number not kept yet goes into the first free place. */
static void edit(struct state *st, const struct fw89_contact *c, const char *number) {
	memset(&st->edited, 0, sizeof(st->edited));
	st->birthday = (struct fw89_birthday){.remind_at_minute = -1};
	if (c) {
		st->edited = *c;
		fw89_contact_birthday(c->id, &st->birthday);
	}
	edit_rows(st);
	st->saved = st->edited;
	st->saved_birthday = st->birthday;
	for (unsigned i = 0; number && i < FW89_CONTACT_MAX_NUMBERS; i++)
		if (!st->edited.numbers[i].number[0]) {
			snprintf(st->edited.numbers[i].number, sizeof(st->edited.numbers[i].number), "%s", number);
			break;
		}
	st->edit = fw89_screen_push(st->app, &editor, st);
}

/* --- One contact ---------------------------------------------------------------------------- */

static void note_build(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	fw89_title_data(s, st->shown.name);
	fw89_textview(s, st->field == ROW_NOTE ? st->shown.note : st->shown.email);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static const struct fw89_screen_definition note = {.id = "contact-note", .build = note_build};

static void show_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct state *st = fw89_screen_data(s);
	contact_row(&st->shown, &st->shown_birthday, st->rows[i], r);
	if (!i && st->has_photo) {
		r->image = st->photo.px;
		r->image_width = st->photo.w;
		r->image_height = st->photo.h;
	}
}

static void show_build(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	const struct fw89_contact *c = &st->shown;
	st->has_photo = photo_read(c, &st->photo);
	st->nrows = 0;
	for (unsigned i = 0; i < FW89_CONTACT_MAX_NUMBERS; i++)
		if (c->numbers[i].number[0])
			st->rows[st->nrows++] = (uint8_t)(ROW_NUMBER + i);
	if (c->email[0])
		st->rows[st->nrows++] = ROW_EMAIL;
	if (st->shown_birthday.month) {
		st->rows[st->nrows++] = ROW_BIRTHDAY;
		if (st->shown_birthday.remind_at_minute >= 0)
			st->rows[st->nrows++] = ROW_REMIND;
	}
	if (c->note[0])
		st->rows[st->nrows++] = ROW_NOTE;
	fw89_title_data(s, c->name);
	if (st->nrows)
		fw89_screen_set_list(s, st->nrows, FW89_ROW_DOUBLE, show_row, 0);
	else
		fw89_screen_set_empty_message(s, FW89_ICON_USER, fw89_tr("contacts.no_number"), NULL);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), st->nrows ? FW89_ICON_CHECK : FW89_ICON_NONE,
	        fw89_tr("ui.back"));
}

static const char *focused_number(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	unsigned i = fw89_list_focused_row(s);
	if (st->nrows && i < st->nrows && is_number(st->rows[i]))
		return st->shown.numbers[st->rows[i] - ROW_NUMBER].number;
	return NULL;
}

static void number_action(fw89_screen *s, int i) {
	const char *number = focused_number(s);
	if (i == 0 && number)
		fw89_call_place_confirmed(number);
	else if (i == 1 && number)
		message(number);
}

static void show_activate(fw89_screen *s, unsigned i) {
	struct state *st = fw89_screen_data(s);
	st->field = st->rows[i];
	if (st->field == ROW_BIRTHDAY || st->field == ROW_REMIND) {
		edit(st, &st->shown, NULL);
	} else if (!is_number(st->field)) {
		fw89_screen_push(st->app, &note, st);
	} else if (st->phone) {
		const char *items[] = {fw89_tr("ui.call"), fw89_tr("contacts.message")};
		fw89_sheet(s, focused_number(s), items, 2, 0, number_action);
	}
}

static void deleted(fw89_screen *s, bool yes) {
	struct state *st = fw89_screen_data(s);
	if (!yes)
		return;
	int err = fw89_contact_delete(st->shown.id);
	if (err && err != -ENOENT) {
		failed(err);
		return;
	}
	char path[128];
	if (!photo_path(&st->shown, path))
		unlink(path);
	fw89_screen_pop(s);
}

static void *decode_photo(void *ctx) {
	struct photo_job *j = ctx;
	struct fw89_picture_options o = {.max_width = j->edge, .max_height = j->edge};
	struct fw89_picture *p;
	j->error = fw89_picture_open(j->source, &o, &p);
	if (!j->error) {
		j->image.w = p->width;
		j->image.h = p->height;
		memcpy(j->image.px, p->pixels, p->width * p->height * 2);
		fw89_picture_close(p);
	}
	atomic_store(&j->done, true);
	return NULL;
}
static void finish_photo(void *ctx) {
	struct state *st = ctx;
	struct photo_job *j = st->photo_job;
	if (!atomic_load(&j->done))
		return;
	fw89_timer_stop(j->timer);
	pthread_join(j->thread, NULL);
	int err = j->error;
	if (!err)
		err = fw89_file_replace(j->dest, &j->image, sizeof(j->image));
	free(j);
	st->photo_job = NULL;
	if (err)
		failed(err);
	else
		fw89_toast_show(fw89_tr("contacts.saved"), FW89_ICON_CHECK);
	if (st->detail)
		fw89_screen_rebuild(st->detail);
}
static bool photo_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	struct state *st = ctx;
	struct photo_job *j = calloc(1, sizeof(*j));
	if (!j || !path || strlen(path) >= sizeof(j->source) || photo_path(&st->shown, j->dest)) {
		free(j);
		failed(-EINVAL);
		return false;
	}
	strcpy(j->source, path);
	j->edge = fw89_theme_size(FW89_SIZE_COVER_THUMBNAIL);
	if (j->edge > PHOTO_EDGE)
		j->edge = PHOTO_EDGE;
	atomic_init(&j->done, false);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 64 * 1024);
	j->timer = fw89_timer_start_repeating(st->app, 100, finish_photo, st);
	int rc = j->timer ? pthread_create(&j->thread, &attr, decode_photo, j) : ENOMEM;
	pthread_attr_destroy(&attr);
	if (rc) {
		if (j->timer > 0)
			fw89_timer_stop(j->timer);
		free(j);
		failed(-rc);
		return false;
	}
	st->photo_job = j;
	return true;
}
static void show_option(fw89_screen *s, int i) {
	struct state *st = fw89_screen_data(s);
	if (st->photo_job) {
		fw89_toast_show(fw89_tr("extras.photo"), FW89_ICON_USER);
		return;
	}
	if (i == 2) {
		struct fw89_folder_picker pick = {.title = fw89_tr("extras.photo"), .chosen = photo_chosen};
		fw89_file_pick(st->app, &pick, st);
	} else if (i == 3) {
		char path[128];
		if (photo_path(&st->shown, path) || unlink(path))
			failed(-EIO);
		fw89_screen_rebuild(s);
	} else if (i == 0) {
		edit(st, &st->shown, NULL);
	} else if (i == 1) {
		struct fw89_dialog d = {.icon = FW89_ICON_TRASH | FW89_ICON_FILL,
		        .tone = FW89_DIALOG_DANGER,
		        .title = fw89_tr("contacts.delete"),
		        .subject = st->shown.name,
		        .accept_label = fw89_tr("messages.delete"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = deleted};
		fw89_dialog_show(s, &d);
	}
}

static bool show_key(fw89_screen *s, const struct fw89_key *k) {
	struct state *st = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		const char *items[] = {fw89_tr("tools.edit"), fw89_tr("messages.delete"),
		        fw89_tr("extras.photo"), fw89_tr("extras.unphoto")};
		fw89_sheet(s, st->shown.name, items, st->has_photo ? 4 : 3, 0, show_option);
		return true;
	}
	if (k->role == FW89_KEY_ROLE_SEND && st->phone) {
		if (focused_number(s))
			fw89_call_place_confirmed(focused_number(s));
		return true;
	}
	return false;
}

static void detail_close(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	st->detail = NULL;
}
static const struct fw89_screen_definition details = {.destroy = detail_close,
        .id = "contact",
        .build = show_build,
        .key = show_key,
        .row_chosen = show_activate};

static void show(struct state *st) {
	st->detail = fw89_screen_push(st->app, &details, st);
}

/* --- Import and export ---------------------------------------------------------------------- */

enum {
	ASK,
	BUSY,
	RESULT
};

static void add_line(struct state *st, const char *text, unsigned n) {
	size_t len = strlen(st->text);
	const char *gap = len ? "\n" : "";
	if (n)
		snprintf(st->text + len, sizeof(st->text) - len, "%s%s: %u", gap, text, n);
	else
		snprintf(st->text + len, sizeof(st->text) - len, "%s%s", gap, text);
}

static void imported(struct state *st, int err, const struct fw89_contact_import *in) {
	if (st->report)
		printf("contacts: import %d, %u added in %u ms\n", err, err ? 0 : in->added,
		        (unsigned)(fw89_uptime_ms() - st->started));
	st->report = false;
	if (err) {
		add_line(st, fw89_tr(err == -E2BIG    ? "contacts.full"
		                     : err == -ENOSPC ? "files.err_phone_full"
		                     : err == -ENOMEM ? "history.memory"
		                     : err == -EBADMSG ? "contacts.no_cards"
		                                       : "contacts.import_failed"), 0);
		add_line(st, fw89_tr("contacts.nothing_added"), 0);
		return;
	}
	const struct {
		const char *key;
		unsigned n;
	} lines[] = {{"contacts.added", in->added}, {"contacts.known", in->known},
	        {"contacts.not_readable", in->failed}, {"contacts.cut", in->cut}};
	for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
		if (lines[i].n)
			add_line(st, fw89_tr(lines[i].key), lines[i].n);
}

/* Without a card slot to the phone's own memory. */
static const char *export_label(void) {
	return fw89_tr(fw89_device_has_card_slot() ? "contacts.export" : "contacts.export_phone");
}

/* On an almost full /data each block is reclaimed first. The file is written in one go on the UI's
 * thread, so 900 contacts took over 20 s there and the watchdog switched the phone off. ui/sdk/space.c
 * warns under the same 256 KiB; a contact with everything takes some 250 bytes. */
static bool phone_has_room(void) {
	uint64_t avail, total, unit;
	return !fw89_fs_space(FW89_FOLDER_PHONE, &avail, &total, &unit) ||
	       avail >= 256u * 1024 + 256u * (uint64_t)fw89_contact_count();
}

static void export(struct state *st) {
	const char *dir = fw89_device_has_card_slot() ? FW89_FOLDER_CARD : FW89_FOLDER_PHONE;
	char day[40], shown[300];
	struct fw89_date_time now;
	fw89_clock_get(&now);
	snprintf(day, sizeof(day), "%04d%02d%02d", now.year, now.month, now.day);
	for (unsigned i = 1; i < 100; i++) {
		if (i == 1)
			snprintf(st->path, sizeof(st->path), "%s/contacts-%s.vcf", dir, day);
		else
			snprintf(st->path, sizeof(st->path), "%s/contacts-%s-%u.vcf", dir, day, i);
		if (access(st->path, F_OK))
			break;
	}
	/* An export never replaces one, not even the last of these names. */
	int n = !fw89_device_has_card_slot() && !phone_has_room() ? -ENOSPC
	        : access(st->path, F_OK)                   ? fw89_contact_export_all(st->path)
	                                                   : -EEXIST;
	if (n < 0) {
		add_line(st, fw89_tr(n != -ENOSPC           ? "contacts.export_failed"
		                     : fw89_device_has_card_slot() ? "files.err_card_full"
		                                            : "files.err_phone_full"), 0);
		return;
	}
	add_line(st, fw89_tr("contacts.exported"), (unsigned)n);
	fw89_folder_display(shown, sizeof(shown), st->path);
	add_line(st, shown, 0);
}

/* False while the import goes on. */
static bool import(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	struct fw89_contact_import in = {0};
	int rc = 0;
	if (!st->job && !(st->job = fw89_contact_import_start(st->path)))
		rc = -errno;
	else if ((rc = fw89_contact_import_step(st->job, 40, &in)) <= 0)
		st->job = NULL;
	if (rc <= 0) {
		imported(st, rc, &in);
		return true;
	}
	if (rc / 10 != st->percent && fw89_uptime_ms() - st->drawn >= 300) {
		st->percent = (uint8_t)(rc / 10);
		st->drawn = fw89_uptime_ms();
		fw89_screen_rebuild(s);
	}
	return false;
}

static void work(void *ctx) {
	fw89_screen *s = ctx;
	struct state *st = fw89_screen_data(s);
	st->timer = 0;
	st->text[0] = 0;
	if (st->exporting) {
		export(st);
	} else if (!import(s)) {
		/* Keys, calls and the screen have their turn between two steps. */
		if ((st->timer = fw89_timer_start_once(st->app, 5, work, s)))
			return;
		fw89_contact_import_cancel(st->job);
		st->job = NULL;
		imported(st, -ENOMEM, NULL);
	}
	st->step = RESULT;
	fw89_screen_rebuild(s);
}

static void start(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	st->step = BUSY;
	st->percent = 0;
	st->started = st->drawn = fw89_uptime_ms();
	fw89_screen_rebuild(s);
	/* Once "Exporting" is on the screen: the file is written in one go. */
	st->timer = fw89_timer_start_once(st->app, st->exporting ? 100 : 5, work, s);
	if (st->timer <= 0)
		work(s);
}

static void transfer_build(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	fw89_screen_set_title(s, fw89_tr(!st->exporting         ? "contacts.import"
	                      : fw89_device_has_card_slot() ? "contacts.export"
	                                             : "contacts.export_title"));
	if (st->step == RESULT) {
		fw89_textview(s, st->text);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.done"));
	} else if (st->step == BUSY) {
		char percent[8];
		snprintf(percent, sizeof(percent), "%u%%", st->percent);
		fw89_screen_set_empty_message(s, FW89_ICON_HOURGLASS,
		        fw89_tr(st->exporting ? "contacts.exporting" : "contacts.importing"),
		        st->exporting ? NULL : percent);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, st->exporting ? NULL : fw89_tr("ui.cancel"));
	} else {
		fw89_screen_set_empty_message(s, FW89_ICON_USER, fw89_tr("contacts.import_ask"), fw89_path_file_name(st->path));
		fw89_screen_set_softkeys(s, fw89_tr("contacts.import_ok"), FW89_ICON_CHECK, fw89_tr("ui.cancel"));
	}
}

static bool transfer_key(fw89_screen *s, const struct fw89_key *k) {
	struct state *st = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (st->step == BUSY && st->exporting)
		return true;
	if (k->role == FW89_KEY_ROLE_SOFT_RIGHT) {
		fw89_screen_pop(s); /* transfer_destroy() cancels the import */
		add_next(st);
		return true;
	}
	if (st->step != ASK)
		return false;
	if (k->role != FW89_KEY_ROLE_SOFT_LEFT && k->role != FW89_KEY_ROLE_CENTER)
		return false;
	start(s);
	return true;
}

static void transfer_destroy(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	if (st->timer > 0)
		fw89_timer_stop(st->timer);
	st->timer = 0;
	fw89_contact_import_cancel(st->job);
	st->job = NULL;
	st->transfer = NULL;
}

static const struct fw89_screen_definition transfer = {.id = "contacts-file",
        .build = transfer_build,
        .key = transfer_key,
        .destroy = transfer_destroy};

static fw89_screen *open_transfer(struct state *st, bool exporting) {
	st->step = ASK;
	st->exporting = exporting;
	return st->transfer = fw89_screen_push(st->app, &transfer, st);
}

static bool file_chosen(fw89_screen *s, const char *path, void *ctx) {
	struct state *st = ctx;
	snprintf(st->path, sizeof(st->path), "%s", path);
	fw89_screen_pop(s);
	if (open_transfer(st, false))
		start(st->transfer);
	return false;
}

static void list_option(fw89_screen *s, int i) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	if (i == 0) {
		edit(st, NULL, NULL);
	} else if (i == 1) {
		struct fw89_folder_picker pick = {.title = fw89_tr("contacts.import"), .chosen = file_chosen};
		fw89_file_pick(st->app, &pick, st);
	} else if (i == 2) {
		struct fw89_status status;
		fw89_status_get(&status);
		if (fw89_device_has_card_slot() && status.card != FW89_CARD_MOUNTED)
			fw89_error_show(fw89_tr("contacts.need_card"));
		else if (open_transfer(st, true))
			start(st->transfer);
	}
}

/* --- The list ------------------------------------------------------------------------------- */

static void list_options(fw89_screen *s, uint32_t id, void *ctx) {
	const char *items[] = {
	        fw89_tr("contacts.new"), fw89_tr("contacts.import"), export_label()};
	(void)id;
	(void)ctx;
	fw89_sheet(s, fw89_tr("ui.options"), items, fw89_contact_count() > 0 ? 3 : 2, 0, list_option);
}

static bool list_chosen(
        fw89_screen *s, const struct fw89_contact *c, const char *number, void *ctx) {
	struct state *st = ctx;
	(void)s;
	(void)number;
	st->shown = *c;
	if (fw89_contact_birthday(c->id, &st->shown_birthday))
		st->shown_birthday = (struct fw89_birthday){.remind_at_minute = -1};
	show(st);
	return false;
}

static void list_send(fw89_screen *s, uint32_t id, void *ctx) {
	struct fw89_contact c;
	(void)s;
	(void)ctx;
	if (fw89_contact_get(id, &c))
		return;
	for (unsigned i = 0; i < FW89_CONTACT_MAX_NUMBERS; i++)
		if (c.numbers[i].number[0]) {
			fw89_call_place_confirmed(c.numbers[i].number);
			return;
		}
	fw89_toast_show(fw89_tr("contacts.no_number"), FW89_ICON_INFO);
}

/* --- A number to keep ----------------------------------------------------------------------- */

static bool add_to(fw89_screen *s, const struct fw89_contact *c, const char *number, void *ctx) {
	struct state *st = ctx;
	struct fw89_contact to = *c;
	(void)number;
	if (to.numbers[FW89_CONTACT_MAX_NUMBERS - 1].number[0] && to.numbers[0].number[0] &&
	        to.numbers[1].number[0]) {
		fw89_toast_show(fw89_tr("contacts.numbers_full"), FW89_ICON_INFO);
		return false;
	}
	fw89_screen_pop(s);
	edit(st, &to, st->number);
	return false;
}

static void add_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->icon = i ? FW89_ICON_USER : FW89_ICON_PENCIL_SIMPLE;
	r->label = fw89_tr(i ? "contacts.add_existing" : "contacts.new");
}

static void add_build(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	fw89_title_data(s, st->number);
	fw89_screen_set_list(s, fw89_contact_count() > 0 ? 2 : 1, FW89_ROW_SINGLE, add_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.cancel"));
}

static void add_activate(fw89_screen *s, unsigned i) {
	struct state *st = fw89_screen_data(s);
	if (i) {
		struct fw89_contact_picker pick = {.whole_contact = true, .chosen = add_to};
		fw89_contact_picker_push(st->app, &pick, st);
	} else {
		edit(st, NULL, st->number);
	}
}

static void add_destroy(fw89_screen *s) {
	struct state *st = fw89_screen_data(s);
	st->add = NULL;
}

static const struct fw89_screen_definition add = {.id = "contact-add",
        .build = add_build,
        .row_chosen = add_activate,
        .destroy = add_destroy};

/* --- The app -------------------------------------------------------------------------------- */

static int create(fw89_app *app) {
	struct state *st = calloc(1, sizeof(*st));
	if (!st)
		return -ENOMEM;
	fw89_app_set_data(app, st);
	st->app = app;
	st->phone = have_messages();
	struct fw89_contact_picker pick = {.whole_contact = true,
	        .chosen = list_chosen,
	        .options = list_options,
	        .send = st->phone ? list_send : NULL};
	st->list = fw89_contact_picker_push(app, &pick, st);
	return st->list ? 0 : -ENOMEM;
}

static void open_arg(fw89_app *app, const char *arg) {
	struct state *st = fw89_app_data(app);
	if (st->edit || (st->transfer && st->step == BUSY)) {
		if (!strncmp(arg, "add:", 4))
			snprintf(st->next, sizeof(st->next), "%s", arg + 4);
		fw89_toast_show(fw89_tr("speeddial.finish"), FW89_ICON_INFO);
	} else if (!strncmp(arg, "show:", 5)) {
		uint32_t id = (uint32_t)strtoul(arg + 5, NULL, 10);
		if (!fw89_contact_get(id, &st->shown) && !fw89_contact_birthday(id, &st->shown_birthday))
			show(st);
	} else if (!strncmp(arg, "add:", 4)) {
		snprintf(st->number, sizeof(st->number), "%s", arg + 4);
		if (st->add)
			fw89_screen_rebuild(st->add);
		else
			st->add = fw89_screen_push(app, &add, st);
	} else if (*arg == '/') {
		snprintf(st->path, sizeof(st->path), "%s", arg);
		if (st->transfer) {
			st->step = ASK;
			st->exporting = false;
			fw89_screen_rebuild(st->transfer);
		} else {
			open_transfer(st, false);
		}
	}
}

static void destroy(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	if (st && st->photo_job) {
		pthread_join(st->photo_job->thread, NULL);
		free(st->photo_job);
	}
	free(st);
}

/* "open PATH", "add NUMBER": as another app would. "find NUMBER": whose it is, and how long the
   answer took. "import PATH": without the question; it says when it is done. */
static int command(fw89_app *app, int argc, char *argv[]) {
	char arg[256], name[97];
	uint32_t from = fw89_uptime_ms();
	if (argc == 1 && !strcmp(argv[0], "count")) {
		int n = fw89_contact_count();
		printf("contacts: %d in %u ms\n", n, (unsigned)(fw89_uptime_ms() - from));
		return 0;
	}
	if (argc != 2)
		return -1;
	if (!strcmp(argv[0], "open") || !strcmp(argv[0], "add")) {
		snprintf(arg, sizeof(arg), "%s%s", argv[0][0] == 'a' ? "add:" : "", argv[1]);
		return fw89_app_start("contacts", arg);
	}
	if (!strcmp(argv[0], "find")) {
		int rc = fw89_contact_find_by_number(argv[1], NULL, name, sizeof(name));
		printf("contacts: find %d \"%s\" in %u ms\n", rc, name, (unsigned)(fw89_uptime_ms() - from));
		return 0;
	}
	if (!strcmp(argv[0], "import")) {
		struct state *st = fw89_app_data(app);
		if (st->edit || (st->transfer && st->step == BUSY))
			return -1;
		snprintf(st->path, sizeof(st->path), "%s", argv[1]);
		if (!st->transfer && !open_transfer(st, false))
			return -1;
		st->exporting = false;
		st->report = true;
		start(st->transfer);
		return 0;
	}
	return -1;
}

const struct fw89_app_definition fw89_app_contacts = {.id = "contacts",
        .name = "contacts.name",
        .icon = FW89_ICON_USER,
        .create = create,
        .open = open_arg,
        .console_command = command,
        .destroy = destroy};
