/* SPDX-License-Identifier: MIT */
/* List positions can change between keys, so keep the selected id. */
#include <fw89/system/clock.h>
#include <fw89/system/call.h>
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <fw89/system/fs.h>
#include <fw89/system/sms.h>
#include <fw89/clock.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fw89.h>

#include "links.h"

struct summary {
	uint32_t id, time;
	char number[33];
	char name[97]; /* the contact's, or "" */
	char text[48]; /* how it begins, in one line */
	uint8_t state;
	bool unread, named;
};

enum action {
	RESEND,
	REPLY,
	DELETE,
	FORWARD,
	COPY_TEXT,
	COPY,
	ADD,
	LINKS,
	ACTIONS
};

/* An editor's text with its end. It can be too long to send. */
#define TEXT_BYTES 1024
#define MAX_ROWS   (100 + 64) /* Stock SMS.dat and existing FW89 records. */

struct messages {
	fw89_screen *list, *view, *compose; /* view, compose: while they are open */
	struct summary rows[MAX_ROWS];
	unsigned n;
	struct fw89_sms opened;
	char *links; /* what items point into, while the message is open */
	const char *items[LINKS_MAX];
	unsigned nlinks, link;
	char number[21], text[TEXT_BYTES], confirm[64];
	unsigned parts;
	bool report, editing; /* editing: a field of the composer is open */
	fw89_screen *field;   /* the composer's editor while it is open, for the text or the number */
	bool field_text;
	uint32_t saved; /* the digest of the draft in its file, 0 without one */
	uint8_t fill; /* enum action: what the draft takes from the opened message */
	char asked[21];       /* a recipient waiting for the answer to "Replace draft?" */
	uint32_t contacts;    /* fw89_contact_generation() of the names */
	char name[97], to_label[64];
	uint8_t actions[ACTIONS];
	char sub[96];
	int sim_timer, copy_timer, wipe_timer;
	uint32_t wipe_ids[MAX_ROWS]; /* Delete all: those listed when it asked; a later one stays */
	unsigned wipe_n, wipe_at;    /* how many, the next one */
	int wipe_error;
	uint32_t copy_ticket;
	struct fw89_sms_reader *reader;
	bool more;
	char card_text[672];
	int cb_timer;
	unsigned topic_count, selected_topic, cb_page;
	uint16_t topics[FW89_BROADCAST_TOPICS], cb_id, cb_serial;
	char labels[FW89_BROADCAST_TOPICS][6];
};

static const char *failure(int err) {
	struct fw89_status now;
	switch (err) {
		case -EPERM: return fw89_tr("messages.disabled");
		case -EACCES: return fw89_tr("messages.fixed");
		case -EAGAIN: return fw89_tr("messages.sim_reading");
		case -ENETDOWN:
		case -ENOTCONN:
			fw89_status_get(&now);
			return fw89_tr(now.registration == FW89_REG_PIN_REQUIRED ? "messages.sim_locked"
			                                                         : "messages.offline");
		case -ENOSPC: return fw89_tr("messages.full");
		case -EBUSY: return fw89_tr("messages.busy");
		case -E2BIG: return fw89_tr("messages.long");
		case -EILSEQ: return fw89_tr("messages.encoding");
		case -ENOSYS: return fw89_tr("messages.unavailable");
		default: return fw89_tr("messages.error");
	}
}

static const char *status(uint8_t state, bool unread) {
	switch (state) {
		case FW89_SMS_RECEIVED: return fw89_tr(unread ? "messages.unread" : "messages.inbox");
		case FW89_SMS_SENDING: return fw89_tr("messages.sending");
		case FW89_SMS_SENT: return fw89_tr("messages.sent");
		case FW89_SMS_REPORT_DELIVERED: return fw89_tr("messages.delivered");
		case FW89_SMS_REPORT_RETRYING: return fw89_tr("messages.retrying");
		case FW89_SMS_REPORT_UNDELIVERED: return fw89_tr("messages.undelivered");
		case FW89_SMS_REPORT_OTHER: return fw89_tr("messages.report");
		default: return fw89_tr("messages.failed");
	}
}

/* The network may withhold the sender. */
static const char *peer(const char *number) {
	return *number ? number : fw89_tr("ui.call_anonymous");
}

/* The contact a message's number belongs to; false for a sender that is a name. */
static bool find_name(bool named, const char *number, char *name, size_t len) {
	if (fw89_contact_find_by_number(number, NULL, name, len) > 0 && !named)
		return true;
	name[0] = 0;
	return false;
}

static void find_names(struct messages *m) {
	m->contacts = fw89_contact_generation();
	for (unsigned i = 0; i < m->n; i++) {
		struct summary *r = &m->rows[i];
		unsigned k = 0;
		while (m->rows[k].named != r->named || strcmp(m->rows[k].number, r->number))
			k++;
		if (k < i)
			memcpy(r->name, m->rows[k].name, sizeof(r->name));
		else
			find_name(r->named, r->number, r->name, sizeof(r->name));
	}
}

static bool have_contacts(void) {
	for (unsigned i = 0; i < fw89_app_count(); i++)
		if (!strcmp(fw89_app_at(i)->id, "contacts"))
			return true;
	return false;
}

static const char *opened_peer(struct messages *m) {
	return find_name(m->opened.sender_is_name, m->opened.number, m->name, sizeof(m->name))
	               ? m->name
	               : peer(m->opened.number);
}

static bool valid_number(const char *number) {
	const char *digits = number + (number[0] == '+');
	return *digits && strlen(number) <= 20 && !digits[strspn(digits, "0123456789")];
}

/* A message goes to the number alone, without the tones of a call. False if it is none. */
static bool take_number(char to[21], const char *number) {
	size_t n = fw89_phone_number_dialed_length(number);
	if (n > 20)
		return false;
	memmove(to, number, n);
	to[n] = 0;
	return valid_number(to);
}

/* The beginning of a text for one line, cut between characters. */
static void snippet(char *to, size_t cap, const char *text) {
	size_t n = strlen(text);
	if (n >= cap) {
		n = cap - 1;
		while (n && ((unsigned char)text[n] & 0xC0) == 0x80)
			n--;
	}
	for (size_t i = 0; i < n; i++)
		to[i] = (unsigned char)text[i] < ' ' ? ' ' : text[i];
	to[n] = 0;
}

static void refresh(struct messages *m, uint32_t focus) {
	struct fw89_sms msg;
	unsigned row = 0;
	m->n = 0;
	while (m->n < MAX_ROWS) {
		int err = fw89_sms_get_by_index(m->n, &msg);
		if (err) {
			if (err != -ENOENT)
				fw89_error_show(failure(err));
			break;
		}
		struct summary *r = &m->rows[m->n++];
		r->id = msg.id;
		r->state = msg.state;
		r->unread = msg.unread;
		r->time = msg.unix_time;
		r->named = msg.sender_is_name;
		memcpy(r->number, msg.number, sizeof(r->number));
		snippet(r->text, sizeof(r->text), msg.text);
		if (msg.id == focus)
			row = m->n;
		if (m->view && msg.id == m->opened.id)
			m->opened = msg;
	}
	find_names(m);
	if (m->list) {
		fw89_screen_rebuild(m->list);
		fw89_list_set_focused_row(m->list, row);
	}
	if (m->view)
		fw89_screen_rebuild(m->view);
}

static void changed(const struct fw89_event *ev, void *ctx) {
	struct messages *m = ctx;
	unsigned row = fw89_list_focused_row(m->list);
	if (!ev->data.sms.id || m->wipe_timer > 0)
		return;
	refresh(m, row && row <= m->n ? m->rows[row - 1].id : 0);
}

/* --- The draft ------------------------------------------------------------------------------ */

/* It is kept in a file: '0' or '1' for the report, the number, a newline and the text. Written
 * when the composer or the app is left, and only if it changed. */
struct draft {
	char data[1 + 21 + 1 + TEXT_BYTES];
	size_t len;
};

static uint32_t digest(const struct draft *d) {
	uint32_t sum = 2166136261u;
	for (size_t i = 0; i < d->len; i++)
		sum = (sum ^ (unsigned char)d->data[i]) * 16777619u;
	return d->len ? sum | 1 : 0;
}

static bool draft_whole(const char *path, void *ctx) {
	struct stat st;
	(void)ctx;
	return stat(path, &st) == 0 && st.st_size > 0;
}

static void draft_load(struct messages *m) {
	char path[192];
	struct draft d = {0};
	if (fw89_app_path_to_read_of(FW89_BUILTIN_APP, "draft", path, sizeof(path)))
		return;
	int fd = fw89_file_open_legacy(path, draft_whole, NULL);
	if (fd < 0)
		return;
	ssize_t n = read(fd, d.data, sizeof(d.data) - 1);
	close(fd);
	if (n < 2)
		return;
	d.len = (size_t)n;
	m->saved = digest(&d);
	char *text = strchr(d.data, '\n');
	if (!text || text - d.data > (ptrdiff_t)sizeof(m->number))
		return;
	*text++ = 0;
	m->report = d.data[0] == '1';
	strcpy(m->number, d.data + 1);
	snprintf(m->text, sizeof(m->text), "%s", text);
}

static int draft_write(struct messages *m, const struct draft *d) {
	char path[192];
	uint32_t now = digest(d);
	if (now == m->saved)
		return 0;
	int err = fw89_app_get_path("draft", path, sizeof(path));
	if (!err && d->len)
		err = fw89_file_replace(path, d->data, d->len);
	else if (!err && unlink(path) && errno != ENOENT)
		err = -errno;
	if (!err)
		m->saved = now;
	return err;
}

static void draft_save(struct messages *m, const char *number, const char *text) {
	struct draft *d = calloc(1, sizeof(*d)); /* writing a file takes much of the stack */
	if (d && (*number || *text))
		d->len = (size_t)snprintf(d->data, sizeof(d->data), "%c%s\n%s", m->report ? '1' : '0',
		        number, text);
	if (!d || draft_write(m, d))
		fw89_toast_show(fw89_tr("messages.draft_unsaved"), FW89_ICON_WARNING);
	free(d);
}

/* With what is typed in an open editor, which its field gets only when it is done. */
static void app_pause(fw89_app *app) {
	struct messages *m = fw89_app_data(app);
	char typed[sizeof(m->text)];
	bool open = m->field && !fw89_editor_get_text(m->field, typed, sizeof(typed)) &&
	            (m->field_text || strlen(typed) < sizeof(m->number));
	draft_save(m, open && !m->field_text ? typed : m->number,
	        open && m->field_text ? typed : m->text);
}

/* --- Composer ------------------------------------------------------------------------------- */

static bool number_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct messages *m = fw89_screen_data(s);
	if (*text && !valid_number(text)) {
		*why = fw89_tr("messages.invalid");
		return false;
	}
	strcpy(m->number, text);
	return true;
}

/* The text's limit in bytes (struct fw89_sms's text, siegsm's split). */
#define BODY_BYTES (sizeof(((struct fw89_sms *)0)->text) - 1)

static int body_count(const char *text, unsigned *used, unsigned *limit, void *context) {
	(void)context;
	struct fw89_sms_length count;
	int rc = fw89_sms_get_length(text, &count);
	if (rc && rc != -E2BIG)
		return rc;
	/* The bytes can run out before the parts' characters do: a letter takes one in the GSM
	 * alphabet, as a rule, and two in Cyrillic. */
	int each = count.gsm_alphabet ? 1 : 2, left = (int)BODY_BYTES - (int)strlen(text);
	int most = (int)count.units_used + (left < 0 ? left - each + 1 : left) / each;
	*used = count.units_used;
	*limit = most < 0 ? 0 : (unsigned)most < count.unit_capacity ? (unsigned)most : count.unit_capacity;
	return left < 0 ? -E2BIG : rc;
}

static bool body_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct messages *m = fw89_screen_data(s);
	unsigned used, limit;
	int err = body_count(text, &used, &limit, NULL);
	if (err) {
		*why = failure(err);
		return false;
	}
	strcpy(m->text, text);
	return true;
}

static void compose_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct messages *m = fw89_screen_data(s);
	r->second_line_large = true;
	r->second_line_scrolls = true;
	if (i == 2) {
		r->label = fw89_tr("messages.report");
		r->second_line = fw89_tr(m->report ? "messages.report_on" : "messages.report_off");
		return;
	}
	r->label = fw89_tr(i ? "messages.text" : "messages.to");
	const char *value = i ? m->text : m->number;
	if (!i && fw89_contact_find_by_number(m->number, NULL, m->name, sizeof(m->name)) > 0) {
		snprintf(m->to_label, sizeof(m->to_label), "%s: %s", r->label, m->number);
		r->label = m->to_label;
		value = m->name;
	}
	r->second_line = *value ? value : fw89_tr("messages.enter");
}

static void compose_build(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	m->editing = false;
	m->field = NULL;
	fw89_screen_set_title(s, fw89_tr("messages.write"));
	fw89_screen_set_list(s, 3, FW89_ROW_DOUBLE, compose_row, *m->number ? 1 : 0);
	fw89_screen_set_softkeys(s, fw89_tr("messages.send"), FW89_ICON_PENCIL_SIMPLE, fw89_tr("ui.back"));
}

static void edit_field(fw89_screen *s, unsigned i) {
	struct messages *m = fw89_screen_data(s);
	struct fw89_editor_definition e = {.title = fw89_tr(i ? "messages.text" : "messages.to"),
	        .text = i ? m->text : m->number, .max_characters = i ? 480 : 20,
	        .done = i ? body_done : number_done, .count = i ? body_count : NULL};
	m->field_text = i;
	m->field = i ? fw89_prose_push(fw89_screen_app(s), &e, m)
	             : fw89_number_push(fw89_screen_app(s), &e, m);
	m->editing = m->field;
}

static bool contact_done(
        fw89_screen *s, const struct fw89_contact *c, const char *number, void *ctx) {
	struct messages *m = ctx;
	(void)s;
	(void)c;
	char to[21];
	if (!take_number(to, number)) {
		fw89_toast_show(fw89_tr("messages.invalid"), FW89_ICON_WARNING);
		return false;
	}
	strcpy(m->number, to);
	return true;
}

static void to_chosen(fw89_screen *s, int i) {
	struct messages *m = fw89_screen_data(s);
	if (i == 0) {
		struct fw89_contact_picker pick = {.title = fw89_tr("messages.to"), .chosen = contact_done};
		m->editing = fw89_contact_picker_push(fw89_screen_app(s), &pick, m);
	} else if (i == 1) {
		edit_field(s, 0);
	}
}

static void edit(fw89_screen *s, unsigned i) {
	struct messages *m = fw89_screen_data(s);
	if (i == 2) {
		m->report = !m->report;
		fw89_screen_rebuild(s);
		fw89_list_set_focused_row(s, i);
	} else if (!i && fw89_contact_count() > 0) {
		const char *items[] = {fw89_tr("contacts.from"), fw89_tr("contacts.enter_number")};
		fw89_sheet(s, fw89_tr("messages.to"), items, 2, 0, to_chosen);
	} else {
		edit_field(s, i);
	}
}

static void send_confirmed(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct messages *m = fw89_screen_data(s);
	uint32_t id;
	int err = fw89_sms_submit_parts(m->number, m->text, m->parts,
	        m->report ? FW89_SMS_REQUEST_DELIVERY_REPORT : 0, &id);
	if (err) {
		fw89_error_show(failure(err));
		return;
	}
	m->number[0] = m->text[0] = 0;
	m->report = false;
	fw89_screen_pop(s);
	refresh(m, id);
}

static bool compose_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_KEY_ROLE_SOFT_LEFT && k->role != FW89_KEY_ROLE_SEND))
		return false;
	struct messages *m = fw89_screen_data(s);
	if (!m->number[0] || !m->text[0]) {
		edit(s, !!m->number[0]);
		return true;
	}
	if (!valid_number(m->number)) {
		fw89_error_show(fw89_tr("messages.invalid"));
		return true;
	}
	struct fw89_sms_length count;
	int n = strlen(m->text) > BODY_BYTES ? -E2BIG : fw89_sms_get_length(m->text, &count);
	if (!n)
		n = (int)count.part_count;
	if (n < 1) {
		fw89_error_show(failure(n));
		return true;
	}
	m->parts = (unsigned)n;
	if (n > 1)
		snprintf(m->confirm, sizeof(m->confirm), fw89_tr("messages.multipart"), m->parts);
	bool named = fw89_contact_find_by_number(m->number, NULL, m->name, sizeof(m->name)) > 0;
	struct fw89_dialog d = {.icon = FW89_ICON_ARROW_RIGHT, .tone = FW89_DIALOG_NORMAL,
	        .title = n > 1 ? m->confirm : fw89_tr("messages.confirm"),
	        .subject = named ? m->name : m->number, .subject_info = named ? m->number : NULL,
	        .accept_label = fw89_tr("messages.send"), .dismiss_label = fw89_tr("ui.cancel"), .answered = send_confirmed};
	fw89_dialog_show(s, &d);
	return true;
}

static void compose_destroy(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	m->compose = NULL;
	m->editing = false;
	/* Closed under an open editor: app_pause() has saved the draft with its text. */
	if (!m->field)
		draft_save(m, m->number, m->text);
	m->field = NULL;
}

static const struct fw89_screen_definition composer = {.id = "compose", .build = compose_build,
        .row_chosen = edit, .key = compose_key, .destroy = compose_destroy};

static void compose(struct messages *m) {
	m->compose = fw89_screen_push(fw89_screen_app(m->list), &composer, m);
}

static void replace_draft(fw89_screen *s, bool yes) {
	struct messages *m = fw89_screen_data(s);
	if (!yes)
		return;
	strcpy(m->number, m->asked);
	m->text[0] = 0;
	m->report = false;
	fw89_screen_rebuild(s);
}

/* "to:NUMBER": a message to that number. */
static void open_arg(fw89_app *app, const char *arg) {
	struct messages *m = fw89_app_data(app);
	if (strncmp(arg, "to:", 3))
		return;
	char to[21];
	if (!take_number(to, arg + 3)) {
		fw89_error_show(fw89_tr("messages.invalid"));
		return;
	}
	if (m->editing) {
		fw89_toast_show(fw89_tr("speeddial.finish"), FW89_ICON_INFO);
		return;
	}
	strcpy(m->asked, to);
	bool draft = m->text[0] || (m->number[0] && strcmp(m->number, m->asked));
	if (!draft)
		strcpy(m->number, m->asked);
	if (m->compose)
		fw89_screen_rebuild(m->compose);
	else
		compose(m);
	if (draft && m->compose) {
		struct fw89_dialog d = {.icon = FW89_ICON_WARNING, .tone = FW89_DIALOG_WARNING,
		        .title = fw89_tr("messages.replace"), .accept_label = fw89_tr("ui.ok"),
		        .dismiss_label = fw89_tr("ui.cancel"), .answered = replace_draft};
		fw89_dialog_show(m->compose, &d);
	}
}

/* --- Message details ------------------------------------------------------------------------ */

static void delete_confirmed(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct messages *m = fw89_screen_data(s);
	int err = fw89_sms_delete(m->opened.id);
	if (err) {
		fw89_error_show(failure(err));
		return;
	}
	uint32_t next = 0;
	for (unsigned i = 0; i < m->n; i++)
		if (m->rows[i].id == m->opened.id && m->n > 1)
			next = m->rows[i + 1 < m->n ? i + 1 : i - 1].id;
	fw89_screen_pop(s);
	refresh(m, next);
}

/* The opened message's whole text, to be freed; NULL without memory for it. */
static char *whole_text(const struct messages *m) {
	char *text = malloc(FW89_SMS_TEXT_MAX);
	if (text && fw89_sms_get_text(m->opened.id, text, FW89_SMS_TEXT_MAX))
		strcpy(text, m->opened.text);
	return text;
}

static void reply(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct messages *m = fw89_screen_data(s);
	char *text = m->fill == REPLY ? NULL : whole_text(m);
	if (m->fill != REPLY && (!text || strlen(text) >= sizeof(m->text))) {
		fw89_error_show(failure(text ? -E2BIG : -ENOMEM));
		free(text);
		return;
	}
	m->report = false;
	strcpy(m->number, m->fill == FORWARD ? "" : m->opened.number);
	strcpy(m->text, text ? text : "");
	free(text);
	fw89_screen_pop(s);
	compose(m);
}

static void copy_poll(void *ctx) {
	struct messages *m = ctx;
	int rc = fw89_sms_sim_copy_result(m->copy_ticket);
	if (rc == -EAGAIN)
		return;
	fw89_timer_stop(m->copy_timer);
	m->copy_timer = 0;
	if (rc > 0)
		fw89_toast_show(fw89_tr("messages.sim_copied"), FW89_ICON_CHECK);
	else
		fw89_error_show(fw89_tr(rc == -ENOSPC ? "messages.sim_full" : "messages.sim_unverified"));
}

static void copy_confirmed(fw89_screen *s, bool yes) {
	struct messages *m = fw89_screen_data(s);
	if (!yes || m->copy_timer > 0)
		return;
	m->copy_timer = fw89_timer_start_repeating(fw89_screen_app(s), 50, copy_poll, m);
	int rc = m->copy_timer > 0 ? fw89_sms_sim_start_copy(m->opened.id, &m->copy_ticket) : -ENOMEM;
	if (rc) {
		fw89_timer_stop(m->copy_timer);
		m->copy_timer = 0;
		fw89_error_show(rc == -ENOTSUP ? fw89_tr("messages.sim_unsupported") : failure(rc));
	}
}

static void copy_text(const char *text) {
	if (!text || fw89_clipboard_set_text(text))
		fw89_error_show(failure(text ? -E2BIG : -ENOMEM)); /* no editor could take it */
	else
		fw89_toast_show(fw89_tr("tools.calc_copied"), FW89_ICON_CHECK);
}

static void add_contact(const char *number) {
	char arg[8 + FW89_PHONE_NUMBER_MAX];
	snprintf(arg, sizeof(arg), "add:%s", number);
	fw89_app_start("contacts", arg);
}

static void link_action(fw89_screen *s, int i) {
	struct messages *m = fw89_screen_data(s);
	const char *value = m->items[m->link];
	if (i < 0)
		return;
	if (i == 0) {
		copy_text(value);
	} else if (links_is_url(value)) {
		const size_t size = strlen(value) + 8;
		char *url = malloc(size);
		if (url)
			snprintf(url, size, "%s%s", strstr(value, "://") ? "" : "http://", value);
		if (!url || fw89_app_start("agave", url))
			fw89_error_show(fw89_tr("tools.failed"));
		free(url);
	} else {
		char number[LINKS_DIGITS + 2], to[sizeof(number) + 3];
		links_dialled(value, number);
		snprintf(to, sizeof(to), "to:%s", number);
		if (i == 1)
			fw89_call_place_confirmed(number);
		else if (i == 2)
			open_arg(fw89_screen_app(s), to);
		else
			add_contact(number);
	}
}
static void link_select(fw89_screen *s, int i) {
	if (i < 0)
		return;
	struct messages *m = fw89_screen_data(s);
	m->link = i;
	bool url = links_is_url(m->items[i]);
	const char *opts[] = {fw89_tr("extras.copy"), fw89_tr(url ? "extras.open" : "extras.call"),
	        fw89_tr("contacts.message"), fw89_tr("contacts.add_number")};
	bool open = !url;
	for (unsigned j = 0; url && j < fw89_app_count(); j++)
		if (!strcmp(fw89_app_at(j)->id, "agave"))
			open = true;
	fw89_sheet(s, m->items[i], opts, !url ? 3 + have_contacts() : open ? 2 : 1, 0, link_action);
}
static void choice(fw89_screen *s, int index) {
	struct messages *m = fw89_screen_data(s);
	if (index < 0)
		return;
	uint8_t action = m->actions[index];
	if (action == LINKS) {
		fw89_sheet(s, fw89_tr("extras.links"), m->items, m->nlinks, 0, link_select);
	} else if (action == ADD) {
		add_contact(m->opened.number);
	} else if (action == COPY_TEXT) {
		char *text = whole_text(m);
		copy_text(text);
		free(text);
	} else if (action == COPY) {
		struct fw89_dialog d = {.icon = FW89_ICON_FILE_TEXT,
		        .title = fw89_tr("messages.sim_confirm"), .subject = opened_peer(m),
		        .accept_label = fw89_tr("messages.sim_ok"), .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = copy_confirmed};
		fw89_dialog_show(s, &d);
	} else if (action == DELETE) {
		struct fw89_dialog d = {.icon = FW89_ICON_TRASH, .tone = FW89_DIALOG_DANGER,
		        .title = fw89_tr("messages.remove"), .subject = opened_peer(m),
		        .accept_label = fw89_tr("messages.delete"), .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = delete_confirmed};
		fw89_dialog_show(s, &d);
	} else {
		m->fill = action;
		if (!m->number[0] && !m->text[0]) {
			reply(s, true);
			return;
		}
		struct fw89_dialog d = {.icon = FW89_ICON_WARNING, .tone = FW89_DIALOG_WARNING,
		        .title = fw89_tr("messages.replace"), .accept_label = fw89_tr("ui.ok"),
		        .dismiss_label = fw89_tr("ui.cancel"), .answered = reply};
		fw89_dialog_show(s, &d);
	}
}

static bool view_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_KEY_ROLE_SOFT_LEFT && k->role != FW89_KEY_ROLE_CENTER))
		return false;
	struct messages *m = fw89_screen_data(s);
	char *text = whole_text(m);
	const size_t room = text ? LINKS_SIZE(strlen(text) + 1) : 0;
	free(m->links);
	m->links = text ? malloc(room) : NULL;
	m->nlinks = m->links ? links_find(text, m->links, room, m->items) : 0;
	free(text);
	const char *const names[] = {[LINKS] = fw89_tr("extras.links"),
	        [RESEND] = fw89_tr("messages.resend"),
	        [REPLY] = fw89_tr(
	                m->opened.state == FW89_SMS_RECEIVED ? "messages.reply" : "messages.write"),
	        [DELETE] = fw89_tr("messages.delete"),
	        [FORWARD] = fw89_tr("messages.forward"),
	        [COPY_TEXT] = fw89_tr("messages.copy_text"),
	        [COPY] = fw89_tr("messages.sim_copy"),
	        [ADD] = fw89_tr("contacts.add_number")};
	bool number = valid_number(m->opened.number) && !m->opened.sender_is_name;
	bool words = m->opened.text[0] && m->opened.state < FW89_SMS_REPORT_DELIVERED;
	const bool offered[] = {[LINKS] = m->nlinks && m->opened.state < FW89_SMS_REPORT_DELIVERED,
	        [FORWARD] = words,
	        [COPY_TEXT] = words,
	        [RESEND] = m->opened.state == FW89_SMS_FAILED && number,
	        [REPLY] = m->opened.state < FW89_SMS_REPORT_DELIVERED && number,
	        [DELETE] = true,
	        [COPY] = m->copy_timer <= 0 && m->opened.state != FW89_SMS_SENDING &&
	                 m->opened.state < FW89_SMS_REPORT_DELIVERED,
	        [ADD] = number && have_contacts() &&
	                fw89_contact_find_by_number(m->opened.number, NULL, NULL, 0) == 0};
	const char *items[ACTIONS];
	unsigned n = 0;
	for (uint8_t i = 0; i < ACTIONS; i++)
		if (offered[i]) {
			items[n] = names[i];
			m->actions[n++] = i;
		}
	fw89_sheet(s, fw89_tr("ui.options"), items, n, 0, choice);
	return true;
}

static void view_build(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	fw89_title_data(s, opened_peer(m));
	char when[64], head[128];
	const bool in = m->opened.state == FW89_SMS_RECEIVED;
	fw89_format_message_time(m->opened.unix_time, when, sizeof(when));
	snprintf(head, sizeof(head), "%s%s%s%s", in ? "" : status(m->opened.state, false),
	        !in && when[0] ? "\n" : "", when, !in || when[0] ? "\n" : "");
	char *text = whole_text(m);
	if (text && m->opened.state >= FW89_SMS_REPORT_DELIVERED) /* the report's own fields, not a text */
		text[strnlen(text, 48)] = 0;
	const size_t size = text ? strlen(head) + strlen(text) + 1 : 0;
	char *page = text ? malloc(size) : NULL;
	if (page)
		snprintf(page, size, "%s%s", head, text);
	fw89_textview(s, page ? page : failure(-ENOMEM));
	free(page);
	free(text);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void view_destroy(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	m->view = NULL;
	free(m->links);
	m->links = NULL;
}

static const struct fw89_screen_definition view = {.id = "message", .build = view_build,
        .key = view_key, .destroy = view_destroy};

/* --- Newest first --------------------------------------------------------------------------- */

/* SIM records are independent of phone ids. Never mark them read or
 * resubmit an unsent record. Empty slots advance without blocking UI. */
static void card_finish(fw89_screen *s, const char *text, bool more) {
	struct messages *m = fw89_screen_data(s);
	fw89_timer_stop(m->sim_timer);
	m->sim_timer = 0;
	m->more = more;
	if (text)
		snprintf(m->card_text, sizeof(m->card_text), "%s", text);
	fw89_screen_rebuild(s);
}

static void card_poll(void *ctx) {
	fw89_screen *s = ctx;
	struct messages *m = fw89_screen_data(s);
	struct fw89_sms msg;
	int rc = fw89_sms_sim_read_next(&m->reader, &msg);
	if (rc == -EAGAIN)
		return;
	if (rc > 0) {
		snprintf(m->card_text, sizeof(m->card_text), "SIM %d  %s\n%s\n%s",
		        rc, status(msg.state, msg.unread), peer(msg.number), msg.text);
		card_finish(s, NULL, true);
	} else if (rc == -ENOTSUP) {
		card_finish(s, fw89_tr("messages.sim_unknown"), true);
	} else {
		card_finish(s, rc == -ENOENT ? fw89_tr("messages.sim_end") : failure(rc), false);
	}
}

static void card_build(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	fw89_screen_set_title(s, fw89_tr("messages.sim"));
	if (!m->card_text[0] && m->sim_timer <= 0) {
		m->more = false;
		m->sim_timer = fw89_timer_start_repeating(fw89_screen_app(s), 25, card_poll, s);
	}
	fw89_textview(s, m->card_text[0] ? m->card_text :
	        (m->sim_timer ? fw89_tr("messages.sim_read") : failure(-ENOMEM)));
	fw89_screen_set_softkeys(s, m->more ? fw89_tr("messages.sim_next") : NULL,
	        FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool card_key(fw89_screen *s, const struct fw89_key *k) {
	struct messages *m = fw89_screen_data(s);
	if (!m->more || k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_KEY_ROLE_SOFT_LEFT && k->role != FW89_KEY_ROLE_CENTER))
		return false;
	m->card_text[0] = 0;
	fw89_screen_rebuild(s);
	return true;
}

static void card_destroy(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	fw89_timer_stop(m->sim_timer);
	m->sim_timer = 0;
	memset(m->card_text, 0, sizeof(m->card_text));
	fw89_sms_sim_close_reader(m->reader);
	m->reader = NULL;
}

static const struct fw89_screen_definition card = {.id = "sim_messages", .build = card_build,
        .key = card_key, .destroy = card_destroy};

/* --- Cell broadcast ------------------------------------------------------------------------ */

static void broadcast_poll(void *ctx) {
	fw89_screen *s = ctx;
	struct messages *m = fw89_screen_data(s);
	struct fw89_broadcast msg;
	int rc = fw89_cell_broadcast_get_page(1, &msg);
	if (rc == -ENOENT)
		return;
	fw89_timer_stop(m->cb_timer);
	m->cb_timer = 0;
	fw89_screen_rebuild(s);
}

static void broadcast_build(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	struct fw89_broadcast msg;
	int rc = fw89_cell_broadcast_get_page(m->cb_page, &msg);
	if (m->cb_page > 1 && (rc || msg.id != m->cb_id || msg.serial != m->cb_serial)) {
		m->cb_page = 1;
		rc = fw89_cell_broadcast_get_page(1, &msg);
	}
	fw89_screen_set_title(s, fw89_tr("messages.cb"));
	m->more = false;
	if (!rc) {
		m->cb_id = msg.id;
		m->cb_serial = msg.serial;
		m->more = msg.page < msg.pages;
		snprintf(m->card_text, sizeof(m->card_text), "%u   %u/%u\n%s",
		        msg.id, msg.page, msg.pages, msg.text);
		fw89_textview(s, m->card_text);
	} else if (rc == -ENOENT) {
		if (m->cb_timer <= 0)
			m->cb_timer = fw89_timer_start_foreground(fw89_screen_app(s), 1000, broadcast_poll, s);
		fw89_textview(s, m->cb_timer ? fw89_tr("messages.cb_wait") : failure(-ENOMEM));
	} else {
		fw89_textview(s, failure(rc));
	}
	fw89_screen_set_softkeys(s, m->more ? fw89_tr("messages.sim_next") : NULL, FW89_ICON_NONE,
	        fw89_tr("ui.back"));
}

static bool broadcast_key(fw89_screen *s, const struct fw89_key *k) {
	struct messages *m = fw89_screen_data(s);
	if (!m->more || k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_KEY_ROLE_SOFT_LEFT && k->role != FW89_KEY_ROLE_CENTER))
		return false;
	m->cb_page++;
	fw89_screen_rebuild(s);
	return true;
}

static void broadcast_destroy(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	if (m->cb_timer > 0)
		fw89_timer_stop(m->cb_timer);
	m->cb_timer = 0;
	m->card_text[0] = 0;
}

static const struct fw89_screen_definition broadcast = {.id = "broadcast", .build = broadcast_build,
        .key = broadcast_key, .destroy = broadcast_destroy};

static bool topic_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct messages *m = fw89_screen_data(s);
	unsigned long id = strtoul(text, NULL, 10);
	if (!*text || text[strspn(text, "0123456789")] || id > UINT16_MAX) {
		*why = fw89_tr("messages.cb_invalid");
		return false;
	}
	for (unsigned i = 0; i < m->topic_count; i++)
		if (id == m->topics[i]) {
			*why = fw89_tr("messages.cb_duplicate");
			return false;
		}
	if (m->topic_count == FW89_BROADCAST_TOPICS) {
		*why = fw89_tr("messages.cb_full");
		return false;
	}
	m->topics[m->topic_count] = id;
	int rc = fw89_cell_broadcast_set_topics(m->topics, m->topic_count + 1);
	if (rc)
		*why = failure(rc);
	return !rc;
}

static void remove_topic(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct messages *m = fw89_screen_data(s);
	unsigned index = m->selected_topic;
	memmove(m->topics + index, m->topics + index + 1,
	        (m->topic_count - index - 1) * sizeof(*m->topics));
	int rc = fw89_cell_broadcast_set_topics(m->topics, m->topic_count - 1);
	if (rc)
		fw89_error_show(failure(rc));
	fw89_screen_rebuild(s);
}

static void topics_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct messages *m = fw89_screen_data(s);
	r->kind = FW89_ROW_SINGLE;
	r->icon = i ? FW89_ICON_FILE_TEXT : FW89_ICON_PENCIL_SIMPLE;
	r->label = i >= 2 ? m->labels[i - 2] : fw89_tr(i ? "messages.cb_read" : "messages.cb_add");
}

static void topics_build(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	int n = fw89_cell_broadcast_get_topics(m->topics, FW89_BROADCAST_TOPICS);
	m->topic_count = n > 0 ? (unsigned)n : 0;
	for (unsigned i = 0; i < m->topic_count; i++)
		snprintf(m->labels[i], sizeof(m->labels[i]), "%u", m->topics[i]);
	fw89_screen_set_title(s, fw89_tr("messages.cb"));
	fw89_screen_set_list(s, m->topic_count ? m->topic_count + 2 : 1, FW89_ROW_SINGLE, topics_row,
	        m->topic_count ? 1 : 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void topic_select(fw89_screen *s, unsigned i) {
	struct messages *m = fw89_screen_data(s);
	if (!i) {
		if (m->topic_count == FW89_BROADCAST_TOPICS) {
			fw89_error_show(fw89_tr("messages.cb_full"));
			return;
		}
		struct fw89_editor_definition e = {.title = fw89_tr("messages.cb_topic"),
		        .text = "", .max_characters = 5, .done = topic_done};
		fw89_number_push(fw89_screen_app(s), &e, m);
	} else if (i == 1) {
		m->cb_page = 1;
		fw89_screen_push(fw89_screen_app(s), &broadcast, m);
	} else {
		m->selected_topic = i - 2;
		struct fw89_dialog d = {.icon = FW89_ICON_TRASH, .tone = FW89_DIALOG_DANGER,
		        .title = fw89_tr("messages.cb_remove"), .subject = m->labels[i - 2],
		        .accept_label = fw89_tr("messages.delete"), .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = remove_topic};
		fw89_dialog_show(s, &d);
	}
}

static const struct fw89_screen_definition topics = {.id = "topics", .build = topics_build,
        .row_chosen = topic_select};

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct messages *m = fw89_screen_data(s);
	if (!i) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_PENCIL_SIMPLE;
		r->label = fw89_tr(m->number[0] || m->text[0] ? "messages.draft" : "messages.write");
		return;
	}
	if (i > m->n) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_FILE_TEXT;
		r->label = fw89_tr(i == m->n + 1 ? "messages.sim" : "messages.cb");
		return;
	}
	struct summary *row = &m->rows[i - 1];
	r->kind = FW89_ROW_DOUBLE;
	char when[24];
	const bool in = row->state == FW89_SMS_RECEIVED;
	fw89_format_date_time_short(row->time, when, sizeof(when));
	snprintf(m->sub, sizeof(m->sub), "%s%s%s", in ? when : status(row->state, false),
	        in ? (when[0] ? "  " : "") : (when[0] ? ", " : ""), in ? row->text : when);
	r->label_scrolls = true;
	r->second_line_scrolls = true;
	r->accent_icon = row->unread;
	r->icon = row->unread ? FW89_ICON_CIRCLE | FW89_ICON_FILL : FW89_ICON_FILE_TEXT;
	r->label = row->name[0] ? row->name : peer(row->number);
	r->second_line = m->sub;
}

static void list_build(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	if (m->contacts != fw89_contact_generation())
		find_names(m);
	fw89_screen_set_title(s, fw89_tr("messages.name"));
	fw89_screen_set_list(s, m->n + 3, FW89_ROW_MIXED, list_row, 0);
	fw89_screen_set_softkeys(s, m->n ? fw89_tr("ui.options") : NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void wipe_end(fw89_screen *s) {
	struct messages *m = fw89_screen_data(s);
	fw89_timer_stop(m->wipe_timer);
	m->wipe_timer = 0;
	refresh(m, 0);
	if (m->wipe_error)
		fw89_error_show(failure(m->wipe_error));
}

/* One message at a time, so that the progress is drawn. One being sent stays. */
static void wipe_step(void *ctx) {
	struct messages *m = ctx;
	int err = -ENOENT;
	while (err && m->wipe_at < m->wipe_n) {
		err = fw89_sms_delete(m->wipe_ids[m->wipe_at++]);
		if (err && err != -ENOENT)
			m->wipe_error = err;
	}
	if (m->wipe_at < m->wipe_n) {
		char counts[24];
		snprintf(counts, sizeof(counts), "%u / %u", m->wipe_at, m->wipe_n);
		fw89_progress_update(m->list, "", counts, m->wipe_at * 100 / m->wipe_n, "");
		return;
	}
	fw89_progress_dialog_close(m->list);
	wipe_end(m->list);
}

static void wipe_confirmed(fw89_screen *s, bool yes) {
	struct messages *m = fw89_screen_data(s);
	if (!yes || m->wipe_timer > 0)
		return;
	m->wipe_at = 0;
	m->wipe_error = 0;
	m->wipe_timer = fw89_timer_start_repeating(fw89_screen_app(s), 10, wipe_step, m);
	if (m->wipe_timer > 0)
		fw89_progress_dialog_show(s, FW89_ICON_TRASH, fw89_tr("messages.removing"), wipe_end);
}

static void list_choice(fw89_screen *s, int index) {
	struct messages *m = fw89_screen_data(s);
	if (index)
		return;
	for (m->wipe_n = 0; m->wipe_n < m->n; m->wipe_n++)
		m->wipe_ids[m->wipe_n] = m->rows[m->wipe_n].id;
	struct fw89_dialog d = {.icon = FW89_ICON_TRASH, .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr("messages.remove_all"), .accept_label = fw89_tr("messages.delete"),
	        .dismiss_label = fw89_tr("ui.cancel"), .answered = wipe_confirmed};
	fw89_dialog_show(s, &d);
}

static bool list_key(fw89_screen *s, const struct fw89_key *k) {
	struct messages *m = fw89_screen_data(s);
	if (m->wipe_timer > 0) /* its progress is open */
		return true;
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT || !m->n)
		return false;
	const char *items[] = {fw89_tr("messages.delete_all")};
	fw89_sheet(s, fw89_tr("ui.options"), items, 1, 0, list_choice);
	return true;
}

static void select_row(fw89_screen *s, unsigned i) {
	struct messages *m = fw89_screen_data(s);
	if (!i) {
		compose(m);
		return;
	}
	if (i > m->n) {
		fw89_screen_push(fw89_screen_app(s), i == m->n + 1 ? &card : &topics, m);
		return;
	}
	uint32_t id = m->rows[i - 1].id;
	int err = fw89_sms_get_by_id(id, &m->opened);
	if (err || m->opened.id != id) {
		refresh(m, id);
		return;
	}
	if (m->opened.unread) {
		err = fw89_sms_mark_read(id);
		if (err)
			fw89_toast_show(failure(err), FW89_ICON_WARNING);
		else
			m->rows[i - 1].unread = false;
	}
	m->view = fw89_screen_push(fw89_screen_app(s), &view, m);
}

static const struct fw89_screen_definition list = {.id = "messages", .build = list_build,
        .row_chosen = select_row, .key = list_key};

static int create(fw89_app *app) {
	struct messages *m = calloc(1, sizeof(*m));
	if (!m)
		return -ENOMEM;
	fw89_app_set_data(app, m);
	draft_load(m);
	int id = fw89_event_subscribe(app, FW89_EVENT_SMS, changed, m);
	if (id < 0)
		return id;
	refresh(m, 0);
	m->list = fw89_screen_push(app, &list, m);
	return m->list ? 0 : -ENOMEM;
}

static void destroy(fw89_app *app) {
	free(fw89_app_data(app));
}

const struct fw89_app_definition fw89_app_messages = {.id = "messages", .name = "messages.name",
        .status_line = "messages.caption", .icon = FW89_ICON_FILE_TEXT, .create = create, .open = open_arg,
        .pause = app_pause, .destroy = destroy};
