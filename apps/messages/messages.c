/* SPDX-License-Identifier: MIT */
/* List positions can change between keys, so keep the selected id. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>

struct summary {
	uint32_t id;
	char number[33];
	uint8_t state;
	bool unread;
};

struct messages {
	fw89_screen *list, *view;
	struct summary rows[100 + 64]; /* Stock SMS.dat and existing FW89 records. */
	unsigned n;
	struct fw89_sms opened;
	char number[21], text[481], confirm[64];
	unsigned parts;
	bool replyable, report;
	char report_text[128];
	fw89_timer *sim_timer, *copy_timer;
	uint32_t copy_ticket;
	struct fw89_sms_reader *reader;
	bool more;
	char card_text[672];
	fw89_timer *cb_timer;
	unsigned topic_count, selected_topic, cb_page;
	uint16_t topics[FW89_BROADCAST_TOPICS], cb_id, cb_serial;
	char labels[FW89_BROADCAST_TOPICS][6];
};

static const char *failure(int err) {
	switch (err) {
		case -EPERM: return fw89_tr("messages.disabled");
		case -ENETDOWN: return fw89_tr("messages.offline");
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
		case FW89_SMS_INBOX: return fw89_tr(unread ? "messages.unread" : "messages.inbox");
		case FW89_SMS_SENDING: return fw89_tr("messages.sending");
		case FW89_SMS_SENT: return fw89_tr("messages.sent");
		case FW89_SMS_DELIVERED: return fw89_tr("messages.delivered");
		case FW89_SMS_REPORT_PENDING: return fw89_tr("messages.retrying");
		case FW89_SMS_REPORT_FAILED: return fw89_tr("messages.undelivered");
		case FW89_SMS_REPORT_OTHER: return fw89_tr("messages.report");
		default: return fw89_tr("messages.failed");
	}
}

/* The network may withhold the sender. */
static const char *peer(const char *number) {
	return *number ? number : fw89_tr("ui.call_anonymous");
}

static bool valid_number(const char *number) {
	const char *digits = number + (number[0] == '+');
	return *digits && strlen(number) <= 20 && !digits[strspn(digits, "0123456789")];
}

static void refresh(struct messages *m, uint32_t focus) {
	struct fw89_sms msg;
	unsigned row = 0;
	m->n = 0;
	while (m->n < sizeof(m->rows) / sizeof(m->rows[0])) {
		int err = fw89_sms_get(m->n, &msg);
		if (err) {
			if (err != -ENOENT)
				fw89_toast(failure(err), FW89_ICON_WARNING);
			break;
		}
		struct summary *r = &m->rows[m->n++];
		r->id = msg.id;
		r->state = msg.state;
		r->unread = msg.unread;
		memcpy(r->number, msg.number, sizeof(r->number));
		if (msg.id == focus)
			row = m->n;
		if (m->view && msg.id == m->opened.id)
			m->opened = msg;
	}
	if (m->list) {
		fw89_screen_rebuild(m->list);
		fw89_list_set_focus(m->list, row);
	}
	if (m->view)
		fw89_screen_rebuild(m->view);
}

static void changed(const struct fw89_event *ev, void *ctx) {
	struct messages *m = ctx;
	unsigned row = fw89_list_focus(m->list);
	(void)ev;
	refresh(m, row && row <= m->n ? m->rows[row - 1].id : 0);
}

/* --- Composer ------------------------------------------------------------------------------- */

static bool number_done(fw89_screen *s, const char *text, const char **why) {
	struct messages *m = fw89_screen_ctx(s);
	if (*text && !valid_number(text)) {
		*why = fw89_tr("messages.invalid");
		return false;
	}
	strcpy(m->number, text);
	return true;
}

/* The text's limit in bytes (struct fw89_sms's text, siegsm's split); 240 Cyrillic letters
   reach it before the parts' character count does, so then the count is in bytes. */
#define BODY_BYTES (sizeof(((struct fw89_sms *)0)->text) - 1)

static int body_count(const char *text, unsigned *used, unsigned *limit) {
	size_t bytes = strlen(text);
	if (bytes > BODY_BYTES) {
		*used = (unsigned)bytes;
		*limit = BODY_BYTES;
		return -E2BIG;
	}
	int rc = fw89_sms_length(text, used, limit);
	if (rc != -E2BIG)
		return rc;
	int n = fw89_sms_parts(text);
	if (n < 0)
		return n;
	*limit = (*limit == 70 ? 66u : 152u) * (unsigned)n;
	return 0;
}

static bool body_done(fw89_screen *s, const char *text, const char **why) {
	struct messages *m = fw89_screen_ctx(s);
	unsigned used, limit;
	int err = body_count(text, &used, &limit);
	if (err) {
		*why = failure(err);
		return false;
	}
	strcpy(m->text, text);
	return true;
}

static void compose_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct messages *m = fw89_screen_ctx(s);
	r->flags = FW89_ROW_KV | FW89_ROW_DATA2;
	if (i == 2) {
		r->label = fw89_tr("messages.report");
		r->sub = fw89_tr(m->report ? "messages.report_on" : "messages.report_off");
		return;
	}
	r->label = fw89_tr(i ? "messages.text" : "messages.to");
	const char *value = i ? m->text : m->number;
	r->sub = *value ? value : fw89_tr("messages.enter");
}

static void compose_build(fw89_screen *s) {
	struct messages *m = fw89_screen_ctx(s);
	fw89_title(s, fw89_tr("messages.write"));
	fw89_list(s, 3, FW89_ROW_DOUBLE, compose_row, *m->number ? 1 : 0);
	fw89_softkeys(s, fw89_tr("messages.send"), FW89_ICON_PENCIL_SIMPLE, fw89_tr("ui.back"));
}

static void edit(fw89_screen *s, unsigned i) {
	struct messages *m = fw89_screen_ctx(s);
	if (i == 2) {
		m->report = !m->report;
		fw89_screen_rebuild(s);
		fw89_list_set_focus(s, i);
		return;
	}
	struct fw89_editor_def e = {.title = fw89_tr(i ? "messages.text" : "messages.to"),
	        .text = i ? m->text : m->number, .max = i ? 480 : 20, .digits = !i,
	        .done = i ? body_done : number_done, .count = i ? body_count : NULL};
	if (i)
		fw89_prose_push(fw89_screen_app(s), &e, m);
	else
		fw89_editor_push(fw89_screen_app(s), &e, m);
}

static void send_confirmed(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct messages *m = fw89_screen_ctx(s);
	uint32_t id;
	int err = fw89_sms_submit_report(m->number, m->text, m->parts, m->report, &id);
	if (err) {
		fw89_toast(failure(err), FW89_ICON_WARNING);
		return;
	}
	m->number[0] = m->text[0] = 0;
	m->report = false;
	fw89_screen_pop(s);
	refresh(m, id);
}

static bool compose_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_ROLE_SOFT_LEFT && k->role != FW89_ROLE_SEND))
		return false;
	struct messages *m = fw89_screen_ctx(s);
	if (!m->number[0] || !m->text[0]) {
		edit(s, !!m->number[0]);
		return true;
	}
	int n = fw89_sms_parts(m->text);
	if (n < 1) {
		fw89_toast(failure(n), FW89_ICON_WARNING);
		return true;
	}
	m->parts = (unsigned)n;
	if (n > 1)
		snprintf(m->confirm, sizeof(m->confirm), fw89_tr("messages.multipart"), m->parts);
	struct fw89_dialog d = {.icon = FW89_ICON_ARROW_RIGHT, .tone = FW89_TONE_ACCENT,
	        .title = n > 1 ? m->confirm : fw89_tr("messages.confirm"), .name = m->number,
	        .left = fw89_tr("messages.send"), .right = fw89_tr("ui.cancel"), .done = send_confirmed};
	fw89_dialog_show(s, &d);
	return true;
}

static const struct fw89_screen_def composer = {.id = "compose", .build = compose_build,
        .activate = edit, .key = compose_key};

/* --- Message details ------------------------------------------------------------------------ */

static void delete_confirmed(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct messages *m = fw89_screen_ctx(s);
	int err = fw89_sms_delete(m->opened.id);
	if (err) {
		fw89_toast(failure(err), FW89_ICON_WARNING);
		return;
	}
	fw89_screen_pop(s);
	refresh(m, 0);
}

static void reply(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct messages *m = fw89_screen_ctx(s);
	m->report = false;
	strcpy(m->number, m->opened.number);
	m->text[0] = 0;
	fw89_screen_pop(s);
	fw89_screen_push(fw89_screen_app(m->list), &composer, m);
}

static void copy_poll(void *ctx) {
	struct messages *m = ctx;
	int rc = fw89_sms_sim_result(m->copy_ticket);
	if (rc == -EAGAIN)
		return;
	fw89_timer_stop(m->copy_timer);
	m->copy_timer = NULL;
	const char *key = rc > 0 ? "messages.sim_copied" :
	        rc == -ENOSPC ? "messages.sim_full" : "messages.sim_unverified";
	fw89_toast(fw89_tr(key), rc > 0 ? FW89_ICON_CHECK : FW89_ICON_WARNING);
}

static void copy_confirmed(fw89_screen *s, bool yes) {
	struct messages *m = fw89_screen_ctx(s);
	if (!yes || m->copy_timer)
		return;
	m->copy_timer = fw89_timer_start(fw89_screen_app(s), 50, true, copy_poll, m);
	int rc = m->copy_timer ? fw89_sms_sim_copy(m->opened.id, &m->copy_ticket) : -ENOMEM;
	if (rc) {
		fw89_timer_stop(m->copy_timer);
		m->copy_timer = NULL;
		fw89_toast(rc == -ENOTSUP ? fw89_tr("messages.sim_unsupported") : failure(rc),
		        FW89_ICON_WARNING);
	}
}

static void choice(fw89_screen *s, int index) {
	struct messages *m = fw89_screen_ctx(s);
	if (index < 0)
		return;
	if (!m->replyable)
		index++;
	if (index == 2) {
		struct fw89_dialog d = {.icon = FW89_ICON_FILE_TEXT,
		        .title = fw89_tr("messages.sim_confirm"), .name = peer(m->opened.number),
		        .left = fw89_tr("messages.sim_ok"), .right = fw89_tr("ui.cancel"),
		        .done = copy_confirmed};
		fw89_dialog_show(s, &d);
	} else if (index == 1) {
		struct fw89_dialog d = {.icon = FW89_ICON_TRASH, .tone = FW89_TONE_DANGER,
		        .title = fw89_tr("messages.remove"), .name = peer(m->opened.number),
		        .left = fw89_tr("messages.delete"), .right = fw89_tr("ui.cancel"),
		        .done = delete_confirmed};
		fw89_dialog_show(s, &d);
	} else if (index == 0) {
		if (!m->number[0] && !m->text[0]) {
			reply(s, true);
			return;
		}
		struct fw89_dialog d = {.icon = FW89_ICON_WARNING, .tone = FW89_TONE_WARN,
		        .title = fw89_tr("messages.replace"), .left = fw89_tr("ui.ok"),
		        .right = fw89_tr("ui.cancel"), .done = reply};
		fw89_dialog_show(s, &d);
	}
}

static bool view_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_ROLE_SOFT_LEFT && k->role != FW89_ROLE_CENTER))
		return false;
	struct messages *m = fw89_screen_ctx(s);
	const char *items[] = {fw89_tr(m->opened.state == FW89_SMS_INBOX ? "messages.reply"
	                                                               : "messages.write"),
	        fw89_tr("messages.delete"), fw89_tr("messages.sim_copy")};
	m->replyable = m->opened.state < FW89_SMS_DELIVERED && valid_number(m->opened.number) &&
	        fw89_sms_named(m->opened.id) == 0;
	unsigned first = m->replyable ? 0 : 1;
	bool copy = !m->copy_timer && m->opened.state != FW89_SMS_SENDING &&
	        m->opened.state < FW89_SMS_DELIVERED;
	fw89_sheet(s, fw89_tr("ui.options"), items + first, 2 + copy - first, 0, choice);
	return true;
}

static void view_build(fw89_screen *s) {
	struct messages *m = fw89_screen_ctx(s);
	fw89_title_data(s, peer(m->opened.number));
	if (m->opened.state >= FW89_SMS_DELIVERED) {
		snprintf(m->report_text, sizeof(m->report_text), "%s\n%.48s",
		        status(m->opened.state, false), m->opened.text);
		fw89_textview(s, m->report_text);
	} else {
		fw89_textview(s, m->opened.text);
	}
	fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void view_destroy(fw89_screen *s) {
	struct messages *m = fw89_screen_ctx(s);
	m->view = NULL;
}

static const struct fw89_screen_def view = {.id = "message", .build = view_build,
        .key = view_key, .destroy = view_destroy};

/* --- Newest first --------------------------------------------------------------------------- */

/* SIM records are independent of phone ids. Never mark them read or
 * resubmit an unsent record. Empty slots advance without blocking UI. */
static void card_finish(fw89_screen *s, const char *text, bool more) {
	struct messages *m = fw89_screen_ctx(s);
	fw89_timer_stop(m->sim_timer);
	m->sim_timer = NULL;
	m->more = more;
	if (text)
		snprintf(m->card_text, sizeof(m->card_text), "%s", text);
	fw89_screen_rebuild(s);
}

static void card_poll(void *ctx) {
	fw89_screen *s = ctx;
	struct messages *m = fw89_screen_ctx(s);
	struct fw89_sms msg;
	int rc = fw89_sms_sim_next(&m->reader, &msg);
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
	struct messages *m = fw89_screen_ctx(s);
	fw89_title(s, fw89_tr("messages.sim"));
	if (!m->card_text[0] && !m->sim_timer) {
		m->more = false;
		m->sim_timer = fw89_timer_start(fw89_screen_app(s), 25, true, card_poll, s);
	}
	fw89_textview(s, m->card_text[0] ? m->card_text :
	        (m->sim_timer ? fw89_tr("messages.sim_read") : failure(-ENOMEM)));
	fw89_softkeys(s, m->more ? fw89_tr("messages.sim_next") : NULL,
	        FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool card_key(fw89_screen *s, const struct fw89_key *k) {
	struct messages *m = fw89_screen_ctx(s);
	if (!m->more || k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_ROLE_SOFT_LEFT && k->role != FW89_ROLE_CENTER))
		return false;
	m->card_text[0] = 0;
	fw89_screen_rebuild(s);
	return true;
}

static void card_destroy(fw89_screen *s) {
	struct messages *m = fw89_screen_ctx(s);
	fw89_timer_stop(m->sim_timer);
	m->sim_timer = NULL;
	memset(m->card_text, 0, sizeof(m->card_text));
	fw89_sms_sim_close(m->reader);
	m->reader = NULL;
}

static const struct fw89_screen_def card = {.id = "sim_messages", .build = card_build,
        .key = card_key, .destroy = card_destroy};

/* --- Cell broadcast ------------------------------------------------------------------------ */

static void broadcast_poll(void *ctx) {
	fw89_screen *s = ctx;
	struct messages *m = fw89_screen_ctx(s);
	struct fw89_broadcast msg;
	int rc = fw89_broadcast_read(1, &msg);
	if (rc == -ENOENT)
		return;
	fw89_timer_stop(m->cb_timer);
	m->cb_timer = NULL;
	fw89_screen_rebuild(s);
}

static void broadcast_build(fw89_screen *s) {
	struct messages *m = fw89_screen_ctx(s);
	struct fw89_broadcast msg;
	int rc = fw89_broadcast_read(m->cb_page, &msg);
	if (m->cb_page > 1 && (rc || msg.id != m->cb_id || msg.serial != m->cb_serial)) {
		m->cb_page = 1;
		rc = fw89_broadcast_read(1, &msg);
	}
	fw89_title(s, fw89_tr("messages.cb"));
	m->more = false;
	if (!rc) {
		m->cb_id = msg.id;
		m->cb_serial = msg.serial;
		m->more = msg.page < msg.pages;
		snprintf(m->card_text, sizeof(m->card_text), "%u   %u/%u\n%s",
		        msg.id, msg.page, msg.pages, msg.text);
		fw89_textview(s, m->card_text);
	} else if (rc == -ENOENT) {
		if (!m->cb_timer)
			m->cb_timer = fw89_timer_start(fw89_screen_app(s), 1000, true, broadcast_poll, s);
		fw89_textview(s, m->cb_timer ? fw89_tr("messages.cb_wait") : failure(-ENOMEM));
	} else {
		fw89_textview(s, failure(rc));
	}
	fw89_softkeys(s, m->more ? fw89_tr("messages.sim_next") : NULL, FW89_ICON_NONE,
	        fw89_tr("ui.back"));
}

static bool broadcast_key(fw89_screen *s, const struct fw89_key *k) {
	struct messages *m = fw89_screen_ctx(s);
	if (!m->more || k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_ROLE_SOFT_LEFT && k->role != FW89_ROLE_CENTER))
		return false;
	m->cb_page++;
	fw89_screen_rebuild(s);
	return true;
}

static void broadcast_destroy(fw89_screen *s) {
	struct messages *m = fw89_screen_ctx(s);
	if (m->cb_timer)
		fw89_timer_stop(m->cb_timer);
	m->cb_timer = NULL;
	m->card_text[0] = 0;
}

static const struct fw89_screen_def broadcast = {.id = "broadcast", .build = broadcast_build,
        .key = broadcast_key, .destroy = broadcast_destroy};

static bool topic_done(fw89_screen *s, const char *text, const char **why) {
	struct messages *m = fw89_screen_ctx(s);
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
	int rc = fw89_broadcast_subscribe(m->topics, m->topic_count + 1);
	if (rc)
		*why = failure(rc);
	return !rc;
}

static void remove_topic(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct messages *m = fw89_screen_ctx(s);
	unsigned index = m->selected_topic;
	memmove(m->topics + index, m->topics + index + 1,
	        (m->topic_count - index - 1) * sizeof(*m->topics));
	int rc = fw89_broadcast_subscribe(m->topics, m->topic_count - 1);
	if (rc)
		fw89_toast(failure(rc), FW89_ICON_WARNING);
	fw89_screen_rebuild(s);
}

static void topics_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct messages *m = fw89_screen_ctx(s);
	r->kind = FW89_ROW_SINGLE;
	r->icon = i ? FW89_ICON_FILE_TEXT : FW89_ICON_PENCIL_SIMPLE;
	r->label = i >= 2 ? m->labels[i - 2] : fw89_tr(i ? "messages.cb_read" : "messages.cb_add");
}

static void topics_build(fw89_screen *s) {
	struct messages *m = fw89_screen_ctx(s);
	int n = fw89_broadcast_topics(m->topics, FW89_BROADCAST_TOPICS);
	m->topic_count = n > 0 ? (unsigned)n : 0;
	for (unsigned i = 0; i < m->topic_count; i++)
		snprintf(m->labels[i], sizeof(m->labels[i]), "%u", m->topics[i]);
	fw89_title(s, fw89_tr("messages.cb"));
	fw89_list(s, m->topic_count ? m->topic_count + 2 : 1, FW89_ROW_SINGLE, topics_row,
	        m->topic_count ? 1 : 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void topic_select(fw89_screen *s, unsigned i) {
	struct messages *m = fw89_screen_ctx(s);
	if (!i) {
		if (m->topic_count == FW89_BROADCAST_TOPICS) {
			fw89_toast(fw89_tr("messages.cb_full"), FW89_ICON_WARNING);
			return;
		}
		struct fw89_editor_def e = {.title = fw89_tr("messages.cb_topic"),
		        .text = "", .max = 5, .digits = true, .done = topic_done};
		fw89_editor_push(fw89_screen_app(s), &e, m);
	} else if (i == 1) {
		m->cb_page = 1;
		fw89_screen_push(fw89_screen_app(s), &broadcast, m);
	} else {
		m->selected_topic = i - 2;
		struct fw89_dialog d = {.icon = FW89_ICON_TRASH, .tone = FW89_TONE_DANGER,
		        .title = fw89_tr("messages.cb_remove"), .name = m->labels[i - 2],
		        .left = fw89_tr("messages.delete"), .right = fw89_tr("ui.cancel"),
		        .done = remove_topic};
		fw89_dialog_show(s, &d);
	}
}

static const struct fw89_screen_def topics = {.id = "topics", .build = topics_build,
        .activate = topic_select};

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct messages *m = fw89_screen_ctx(s);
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
	r->flags = FW89_ROW_DATA | (row->unread ? FW89_ROW_ACCENT : 0);
	r->icon = row->unread ? FW89_ICON_CIRCLE | FW89_ICON_FILL : FW89_ICON_FILE_TEXT;
	r->label = peer(row->number);
	r->sub = status(row->state, row->unread);
}

static void list_build(fw89_screen *s) {
	struct messages *m = fw89_screen_ctx(s);
	fw89_title(s, fw89_tr("messages.name"));
	fw89_list(s, m->n + 3, -1, list_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void select_row(fw89_screen *s, unsigned i) {
	struct messages *m = fw89_screen_ctx(s);
	if (!i) {
		fw89_screen_push(fw89_screen_app(s), &composer, m);
		return;
	}
	if (i > m->n) {
		fw89_screen_push(fw89_screen_app(s), i == m->n + 1 ? &card : &topics, m);
		return;
	}
	uint32_t id = m->rows[i - 1].id;
	int err = fw89_sms_get(i - 1, &m->opened);
	if (err || m->opened.id != id) {
		refresh(m, id);
		return;
	}
	if (m->opened.unread) {
		err = fw89_sms_read(id);
		if (err)
			fw89_toast(failure(err), FW89_ICON_WARNING);
		else
			m->rows[i - 1].unread = false;
	}
	m->view = fw89_screen_push(fw89_screen_app(s), &view, m);
}

static const struct fw89_screen_def list = {.id = "messages", .build = list_build,
        .activate = select_row};

static int create(fw89_app *app) {
	struct messages *m = calloc(1, sizeof(*m));
	if (!m)
		return -ENOMEM;
	fw89_app_set_data(app, m);
	int id = fw89_subscribe(app, FW89_EV_MASK(FW89_EV_SMS), changed, m);
	if (id < 0)
		return id;
	refresh(m, 0);
	m->list = fw89_screen_push(app, &list, m);
	return m->list ? 0 : -ENOMEM;
}

static void destroy(fw89_app *app) {
	free(fw89_app_data(app));
}

const struct fw89_app_def fw89_app_messages = {.id = "messages", .name = "messages.name",
        .status = "messages.caption", .icon = FW89_ICON_FILE_TEXT, .create = create,
        .destroy = destroy};
