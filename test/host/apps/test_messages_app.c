/* SPDX-License-Identifier: MIT */
/*
 * Messages (apps/messages/messages.c) on a mailbox in memory: Delete all while messages come and
 * go, and the draft, which is in the phone and holds all that an editor does.
 *
 *   test_messages_app WORKDIR
 */
#include "sdk_stand_in_edit.h"

#include <safefile/safefile.h>

#include "messages.c"

/* --- The mailbox, newest first -------------------------------------------------------------- */

static struct fw89_sms box[16];
static unsigned held, sent;
static uint32_t newest;
static fw89_event_callback sms_event;
static void *sms_ctx;

static uint32_t put(uint8_t state, bool unread, const char *words) {
	memmove(box + 1, box, held++ * sizeof(box[0]));
	box[0] = (struct fw89_sms){.id = ++newest, .state = state, .unread = unread, .number = "+79161234567"};
	snprintf(box[0].text, sizeof(box[0].text), "%s", words);
	return newest;
}
static const struct fw89_sms *find(uint32_t id) {
	for (unsigned i = 0; i < held; i++)
		if (box[i].id == id)
			return &box[i];
	return NULL;
}
/* True if the phone rings for it, as ui/sdk/sdk_ui.c decides. */
static bool publish(uint32_t id) {
	struct fw89_event ev = {.type = FW89_EVENT_SMS};
	ev.data.sms.id = id;
	sms_event(&ev, sms_ctx);
	return find(id) && find(id)->unread;
}
int fw89_sms_get_by_index(unsigned index, struct fw89_sms *out) {
	if (index >= held)
		return -ENOENT;
	*out = box[index];
	return 0;
}
int fw89_sms_get_by_id(uint32_t id, struct fw89_sms *out) {
	if (!find(id))
		return -ENOENT;
	*out = *find(id);
	return 0;
}
int fw89_sms_delete(uint32_t id) {
	const struct fw89_sms *msg = find(id);
	if (!msg)
		return -ENOENT;
	if (msg->state == FW89_SMS_SENDING)
		return -EBUSY;
	size_t i = (size_t)(msg - box);
	memmove(box + i, box + i + 1, (--held - i) * sizeof(box[0]));
	return 0;
}
int fw89_sms_mark_read(uint32_t id) {
	return find(id) ? 0 : -ENOENT;
}
int fw89_sms_get_length(const char *words, struct fw89_sms_length *out) {
	*out = (struct fw89_sms_length){(unsigned)strlen(words), 1600, 1, false};
	return 0;
}
int fw89_sms_submit_parts(const char *number, const char *words, unsigned max_parts, uint32_t flags, uint32_t *id) {
	(void)number;
	(void)words;
	(void)max_parts;
	(void)flags;
	*id = ++newest;
	sent++;
	return 0;
}

/* --- The rest of the SDK, which these tests don't reach ------------------------------------- */

static char typed[2048]; /* in the open editor */
int fw89_editor_get_text(fw89_screen *s, char *buf, size_t len) {
	CHECK(s == the_app.top && s->def == &editor_def);
	if (strlen(typed) >= len)
		return -ENOSPC;
	strcpy(buf, typed);
	return 0;
}
fw89_screen *fw89_number_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	return fw89_editor_push(app, def, ctx);
}
int fw89_event_subscribe(fw89_app *app, unsigned mask, fw89_event_callback fn, void *ctx) {
	(void)app;
	CHECK(mask == FW89_EVENT_SMS);
	sms_event = fn;
	sms_ctx = ctx;
	return 1;
}
static bool progress;
void fw89_progress_dialog_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancelled)(fw89_screen *s)) {
	(void)s, (void)icon, (void)title, (void)cancelled;
	progress = true;
}
void fw89_progress_update(
        fw89_screen *s, const char *item, const char *counts, unsigned percent, const char *bytes) {
	(void)s, (void)item, (void)counts, (void)bytes;
	CHECK(progress && percent < 100);
}
void fw89_progress_dialog_close(fw89_screen *s) {
	(void)s;
	progress = false;
}
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_list_set_focused_row(fw89_screen *s, unsigned i) {
	(void)s, (void)i;
}
int fw89_contact_find_by_number(const char *number, uint32_t *id, char *name, size_t len) {
	(void)number, (void)id, (void)name, (void)len;
	return 0;
}
int fw89_contact_count(void) {
	return 0;
}
uint32_t fw89_contact_generation(void) {
	return 1;
}
fw89_screen *fw89_contact_picker_push(fw89_app *app, const struct fw89_contact_picker *def, void *ctx) {
	(void)app, (void)def, (void)ctx;
	return NULL;
}
unsigned fw89_app_count(void) {
	return 0;
}
const struct fw89_app_definition *fw89_app_at(unsigned index) {
	(void)index;
	return NULL;
}
int fw89_app_start(const char *id, const char *arg) {
	(void)id, (void)arg;
	return -ENOENT;
}
void fw89_status_get(struct fw89_status *out) {
	*out = (struct fw89_status){0};
}
int fw89_clipboard_set_text(const char *words) {
	(void)words;
	return 0;
}
void fw89_textview(fw89_screen *s, const char *words) {
	(void)s, (void)words;
}
void fw89_call_place_confirmed(const char *number) {
	(void)number;
}
int fw89_format_date_time_short(uint32_t when, char *buf, size_t len) {
	(void)when;
	return snprintf(buf, len, "now");
}
int fw89_format_message_time(uint32_t when, char *buf, size_t len) {
	return fw89_format_date_time_short(when, buf, len);
}
int fw89_sms_sim_read_next(struct fw89_sms_reader **reader, struct fw89_sms *out) {
	(void)reader, (void)out;
	return -ENOSYS;
}
void fw89_sms_sim_close_reader(struct fw89_sms_reader *reader) {
	(void)reader;
}
int fw89_sms_sim_start_copy(uint32_t id, uint32_t *ticket) {
	(void)id, (void)ticket;
	return -ENOSYS;
}
int fw89_sms_sim_copy_result(uint32_t ticket) {
	(void)ticket;
	return -ENOSYS;
}
int fw89_cell_broadcast_get_topics(uint16_t *ids, unsigned cap) {
	(void)ids, (void)cap;
	return -ENOSYS;
}
int fw89_cell_broadcast_set_topics(const uint16_t *ids, unsigned n) {
	(void)ids, (void)n;
	return -ENOSYS;
}
int fw89_cell_broadcast_get_page(unsigned index, struct fw89_broadcast *out) {
	(void)index, (void)out;
	return -ENOSYS;
}

/* --- The tests ------------------------------------------------------------------------------ */

static const struct fw89_app_definition *const app = &fw89_app_messages;
static const struct fw89_key left = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_LEFT};
static char phone_draft[300], card_draft[300];

static struct messages *start(void) {
	CHECK(app->create(&the_app) == 0);
	return the_app.data;
}
/* As the switcher closes an app: no screen is built again on the way. */
static void stop(void) {
	app->pause(&the_app);
	for (fw89_screen *s; (s = the_app.top);) {
		the_app.top = s->below;
		if (s->def->destroy)
			s->def->destroy(s);
		free(s);
	}
	app->destroy(&the_app);
}
static void ask_delete_all(void) {
	CHECK(list_key(the_app.top, &left));
	sheet_chosen(the_app.top, 0);
	CHECK(!strcmp(dialog_title, "messages.remove_all"));
}
static void finish_wipe(const struct messages *m) {
	for (unsigned i = 0; i < 20 && m->wipe_timer > 0; i++)
		fire_timers();
	CHECK(!m->wipe_timer && !progress);
}

static void test_delete_all(void) {
	struct messages *m = start();
	for (unsigned i = 0; i < 5; i++)
		put(FW89_SMS_RECEIVED, i == 4, "old");
	publish(newest);
	CHECK(m->n == 5);

	/* One comes while the question is open, one between two steps, whose event is late. */
	ask_delete_all();
	uint32_t asked = put(FW89_SMS_RECEIVED, true, "while it asks");
	CHECK(publish(asked) && m->rows[0].id == asked);
	dialog_done(the_app.top, true);
	fire_timers();
	CHECK(progress && held == 5);
	uint32_t between = put(FW89_SMS_RECEIVED, true, "between two steps");
	fire_timers();
	CHECK(publish(between));
	finish_wipe(m);
	CHECK(held == 2 && find(asked) && find(between) && !last_error[0]);
	CHECK(m->n == 2 && m->rows[0].id == between && m->rows[0].unread && m->rows[1].id == asked &&
	        m->rows[1].unread && the_app.top->rows == m->n + 3);

	/* One being sent stays and is named as the reason. One deleted elsewhere meanwhile is no error. */
	uint32_t sending = put(FW89_SMS_SENDING, false, "on its way");
	publish(sending);
	ask_delete_all();
	dialog_done(the_app.top, true);
	CHECK(fw89_sms_delete(asked) == 0);
	finish_wipe(m);
	CHECK(held == 1 && find(sending) && m->n == 1 && !strcmp(last_error, "messages.busy"));
	last_error[0] = 0;
	box[0].state = FW89_SMS_SENT;
	ask_delete_all();
	dialog_done(the_app.top, true);
	CHECK(fw89_sms_delete(sending) == 0);
	finish_wipe(m);
	CHECK(!held && !m->n && !last_error[0]);
	stop();
}

static bool file_is(const char *path, const char *want) {
	static char got[4096];
	size_t n = read_all(path, got, sizeof(got) - 1);
	got[n] = 0;
	return !strcmp(got, want);
}

static void test_draft_place(void) {
	/* With a card too it is in the phone, and there without the card. */
	work_card = true;
	struct messages *m = start();
	compose(m);
	strcpy(m->number, "123");
	strcpy(m->text, "in the phone");
	stop();
	CHECK(file_is(phone_draft, "0123\nin the phone") && access(card_draft, F_OK));
	work_card = false;
	m = start();
	CHECK(!strcmp(m->number, "123") && !strcmp(m->text, "in the phone"));

	/* One that earlier firmware left on the card waits while the phone has its own. */
	work_card = true;
	char folder[300];
	snprintf(folder, sizeof(folder), "%s/messages", card_work);
	CHECK(safefile_mkdirs(folder) == 0);
	write_all(card_draft, "1456\non the card", 16);
	stop();
	m = start();
	CHECK(!strcmp(m->text, "in the phone") && !access(card_draft, F_OK));
	m->number[0] = m->text[0] = 0;
	stop();
	CHECK(access(phone_draft, F_OK));
	/* A full memory leaves it there. Then it moves, once. */
	CHECK(mkdir(phone_draft, 0777) == 0);
	m = start();
	CHECK(!m->text[0] && !access(card_draft, F_OK));
	stop();
	CHECK(rmdir(phone_draft) == 0);
	m = start();
	CHECK(!strcmp(m->number, "456") && !strcmp(m->text, "on the card") && m->report);
	CHECK(file_is(phone_draft, "1456\non the card") && access(card_draft, F_OK));
	m->number[0] = m->text[0] = 0;
	stop();
	m = start();
	CHECK(!m->number[0] && !m->text[0]);
	stop();
	work_card = false;
}

static void test_draft_size(void) {
	char longest[TEXT_BYTES], old[600];
	/* A letter of two bytes each, and one byte more: all an editor takes. */
	for (size_t i = 0; i < TEXT_BYTES - 2; i += 2)
		memcpy(longest + i, "ы", 2);
	strcpy(longest + TEXT_BYTES - 2, "!");
	struct messages *m = start();
	compose(m);
	edit_field(the_app.top, 1);
	strcpy(typed, longest);
	app->pause(&the_app);
	CHECK(!last_toast[0]);
	stop();
	m = start();
	CHECK(!strcmp(m->text, longest));

	/* It opens in the editor again, and isn't sent. */
	compose(m);
	strcpy(m->number, "123");
	CHECK(compose_key(the_app.top, &left) && !strcmp(last_error, "messages.long") && !sent);
	last_error[0] = 0;
	edit_field(the_app.top, 1);
	CHECK(!strcmp(editor_text, longest));
	const char *why = NULL;
	CHECK(!editor_done(the_app.top, longest, &why, NULL) && !strcmp(why, "messages.long"));
	CHECK(editor_save("short"));
	stop();

	/* The longest that earlier firmware saved. */
	memcpy(old, "0123\n", 5);
	memset(old + 5, 'x', 480);
	old[485] = 0;
	write_all(phone_draft, old, 485);
	m = start();
	CHECK(!strcmp(m->number, "123") && !strcmp(m->text, old + 5));
	stop();
	CHECK(file_is(phone_draft, old));
}

int main(int argc, char **argv) {
	if (argc < 2)
		return 2;
	char cmd[700], phone[256], card[256];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s/phone' '%s/card'", argv[1], argv[1], argv[1]);
	CHECK(system(cmd) == 0);
	snprintf(phone, sizeof(phone), "%s/phone", argv[1]);
	snprintf(card, sizeof(card), "%s/card", argv[1]);
	work = phone;
	card_work = card;
	snprintf(phone_draft, sizeof(phone_draft), "%s/messages/draft", phone);
	snprintf(card_draft, sizeof(card_draft), "%s/messages/draft", card);
	test_delete_all();
	test_draft_place();
	test_draft_size();
	printf("test_messages_app: %s\n", failures ? "FAIL" : "OK");
	return failures ? 1 : 0;
}
