/* SPDX-License-Identifier: MIT */
/*
 * The SIM's PIN, PUK and other codes, the calls, GSM on/off and the transmit switch (fw89/bus.h): a
 * TELEPHONY_REQ_PIN, _UNBLOCK, _SIM_CODE, _SIM_LOCK, _CALL, _RADIO or _TRANSMIT on the bus to
 * services/telephony, which has the stack. Without a telephony build nothing answers: -ENOSYS.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <sys/types.h>

#include <bus/bus.h>
#include <fw89/bus.h>
#include <fw89/sms.h>
#include <fw89/sim_menu.h>
#include <fw89/ussd.h>
#include <fw89/system/phone.h>
#ifdef FW89_SDK_MESSAGING
#include <telephony/sms.h>
#include <telephony/broadcast.h>
#include <telephony/menu.h>
#include <telephony/ussd.h>
#include <telephony/network.h>
#endif
#include <telephony/telephony.h>

#include "sdk_port.h"

#define CALL_MS 500

int fw89_telephony_pin(const char *pin) {
	struct bus *b = sdk_port_bus();
	struct telephony_pin p = {{0}};
	struct bus_msg reply;
	size_t n;

	if (!b)
		return -ENOSYS;
	n = strlen(pin);
	if (n < 4 || n > 8 || strspn(pin, "0123456789") != n)
		return -EINVAL;
	memcpy(p.pin, pin, n);
	n = (size_t)bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_PIN, &p, sizeof(p), &reply, CALL_MS);
	if ((ssize_t)n < 0)
		return (ssize_t)n == -ENOENT ? -ENOSYS : (int)(ssize_t)n;
	return reply.h.status;
}

int fw89_telephony_unblock(const char *puk, const char *new_pin) {
	struct bus *b = sdk_port_bus();
	struct telephony_unblock u = {0};
	struct bus_msg reply;

	if (!b)
		return -ENOSYS;
	size_t n = strlen(puk), m = strlen(new_pin);
	if (n != 8 || strspn(puk, "0123456789") != n || m < 4 || m > 8 ||
	        strspn(new_pin, "0123456789") != m)
		return -EINVAL;
	memcpy(u.puk, puk, n);
	memcpy(u.pin, new_pin, m);
	ssize_t ret = bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_UNBLOCK, &u, sizeof(u), &reply, CALL_MS);
	if (ret < 0)
		return ret == -ENOENT ? -ENOSYS : (int)ret;
	return reply.h.status;
}

int fw89_telephony_sim_code(enum fw89_sim_code op, const char *now, const char *next) {
	struct bus *b = sdk_port_bus();
	struct telephony_sim_code c = {.op = (uint8_t)op};
	bool sets = op <= FW89_SIM_UNBLOCK_PIN2;
	struct bus_msg reply;

	if (!b)
		return -ENOSYS;
	if ((unsigned)op > FW89_SIM_PIN_OFF || !now || sets != !!next)
		return -EINVAL;
	size_t n = strlen(now), m = next ? strlen(next) : 4;
	if (n < (op == FW89_SIM_UNBLOCK_PIN2 ? 8 : 4) || n > 8 || strspn(now, "0123456789") != n || m < 4 ||
	    m > 8 || (next && strspn(next, "0123456789") != m))
		return -EINVAL;
	memcpy(c.now, now, n);
	if (next)
		memcpy(c.next, next, m);
	ssize_t ret = bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_SIM_CODE, &c, sizeof(c), &reply, CALL_MS);
	if (ret < 0)
		return ret == -ENOENT ? -ENOSYS : (int)ret;
	return reply.h.status;
}

int fw89_telephony_sim_lock(struct fw89_sim_lock *out) {
	struct bus *b = sdk_port_bus();
	struct telephony_sim_lock l;
	struct bus_msg reply;

	if (!out)
		return -EINVAL;
	if (!b)
		return -ENOSYS;
	ssize_t ret = bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_SIM_LOCK, NULL, 0, &reply, CALL_MS);
	if (ret < 0)
		return ret == -ENOENT ? -ENOSYS : (int)ret;
	if (reply.h.status < 0)
		return reply.h.status;
	if (ret < (ssize_t)sizeof(l))
		return -EIO;
	memcpy(&l, reply.data, sizeof(l));
	*out = (struct fw89_sim_lock){.pin_on = l.pin_on, .pin_tries = l.pin_tries,
	        .puk_tries = l.puk_tries, .pin2_tries = l.pin2_tries, .puk2_tries = l.puk2_tries,
	        .fdn = l.fdn};
	return 0;
}

static int call_request(uint8_t op, const char *text) {
	struct bus *b = sdk_port_bus();
	struct telephony_call_req c = {op, {0}};
	struct bus_msg reply;
	size_t n, len;

	if (!b)
		return -ENOSYS;
	len = text ? strlen(text) : 0;
	if (len > TELEPHONY_NUMBER_MAX)
		return -EINVAL;
	if (text)
		memcpy(c.text, text, len);
	n = (size_t)bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_CALL, &c, sizeof(c), &reply, CALL_MS);
	if ((ssize_t)n < 0)
		return (ssize_t)n == -ENOENT ? -ENOSYS : (int)(ssize_t)n;
	return reply.h.status;
}

int fw89_telephony_dial(const char *number) {
	return call_request(TELEPHONY_CALL_DIAL, number);
}

int fw89_telephony_answer(void) {
	return call_request(TELEPHONY_CALL_ANSWER, NULL);
}

int fw89_telephony_reject(void) {
	return call_request(TELEPHONY_CALL_REJECT, NULL);
}

int fw89_telephony_hangup(void) {
	return call_request(TELEPHONY_CALL_HANGUP, NULL);
}

int fw89_telephony_call_clear(void) {
	return call_request(TELEPHONY_CALL_CLEAR, NULL);
}

int fw89_telephony_join(void) {
	return call_request(TELEPHONY_CALL_JOIN, NULL);
}

int fw89_telephony_hold(void) {
	return call_request(TELEPHONY_CALL_HOLD, NULL);
}

int fw89_telephony_retrieve(void) {
	return call_request(TELEPHONY_CALL_RETRIEVE, NULL);
}

int fw89_telephony_dtmf(const char *digits) {
	return call_request(TELEPHONY_CALL_DTMF, digits);
}

int fw89_telephony_radio(bool on) {
	struct bus *b = sdk_port_bus();
	struct telephony_radio_req r = {.on = on};
	struct bus_msg reply;
	ssize_t n;

	if (!b)
		return -ENOSYS;
	n = bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_RADIO, &r, sizeof(r), &reply, CALL_MS);
	if (n < 0)
		return n == -ENOENT ? -ENOSYS : (int)n;
	return reply.h.status;
}

static int transmit_request(uint8_t op, struct fw89_transmit *out) {
	struct bus *b = sdk_port_bus();
	struct telephony_transmit_req r = {.op = op};
	struct telephony_transmit t;
	struct bus_msg reply;
	ssize_t n;

	if (!b)
		return -ENOSYS;
	n = bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_TRANSMIT, &r, sizeof(r), &reply, CALL_MS);
	if (n < 0)
		return n == -ENOENT ? -ENOSYS : (int)n;
	if (n < (ssize_t)sizeof(t))
		return reply.h.status < 0 ? reply.h.status : -EIO;
	memcpy(&t, reply.data, sizeof(t));
	if (out)
		*out = (struct fw89_transmit){.setting = t.setting != 0, .on = t.on != 0,
		        .refused = t.refused == TELEPHONY_TX_NO_IMEI ? FW89_TX_NO_IMEI :
		                   t.refused == TELEPHONY_TX_NO_CALIBRATION ? FW89_TX_NO_CALIBRATION :
		                                                              FW89_TX_ALLOWED};
	return reply.h.status;
}

int fw89_telephony_transmit_get(struct fw89_transmit *out) {
	return transmit_request(TELEPHONY_TX_GET, out);
}

int fw89_telephony_transmit_set(bool on, struct fw89_transmit *out) {
	return transmit_request(on ? TELEPHONY_TX_SET_ON : TELEPHONY_TX_SET_OFF, out);
}

/* The service serializes access to the store. Keep its structure private. */
#ifdef FW89_SDK_MESSAGING

static void copy_sms(struct fw89_sms *out, const struct telephony_sms *src) {
	static const uint8_t states[] = {[TELEPHONY_SMS_INBOX] = FW89_SMS_INBOX,
	        [TELEPHONY_SMS_SENDING] = FW89_SMS_SENDING, [TELEPHONY_SMS_SENT] = FW89_SMS_SENT,
	        [TELEPHONY_SMS_FAILED] = FW89_SMS_FAILED,
	        [TELEPHONY_SMS_DELIVERED] = FW89_SMS_DELIVERED,
	        [TELEPHONY_SMS_REPORT_PENDING] = FW89_SMS_REPORT_PENDING,
	        [TELEPHONY_SMS_REPORT_FAILED] = FW89_SMS_REPORT_FAILED,
	        [TELEPHONY_SMS_REPORT_OTHER] = FW89_SMS_REPORT_OTHER};
	out->id = src->id;
	out->time = src->time;
	out->error = src->error;
	out->state = states[src->state];
	out->unread = src->unread;
	memcpy(out->number, src->number, sizeof(out->number));
	memcpy(out->text, src->text, sizeof(out->text));
}

static int get_sms(unsigned index, struct fw89_sms *out, bool sim) {
	if (!out)
		return -EINVAL;
	struct telephony_sms msg;
	int err = sim ? telephony_sms_sim_poll(index, &msg) : telephony_sms_get(index, &msg);
	if (err)
		return err;
	copy_sms(out, &msg);
	return 0;
}

int fw89_broadcast_topics(uint16_t *topics, unsigned capacity) {
	return telephony_broadcast_topics(topics, capacity);
}

int fw89_broadcast_subscribe(const uint16_t *topics, unsigned count) {
	return telephony_broadcast_subscribe(topics, count);
}

int fw89_broadcast_read(unsigned page, struct fw89_broadcast *out) {
	if (!out)
		return -EINVAL;
	struct telephony_broadcast msg;
	int rc = telephony_broadcast_read(page, &msg);
	if (!rc) {
		out->id = msg.id;
		out->serial = msg.serial;
		out->page = msg.page;
		out->pages = msg.pages;
		out->dcs = msg.dcs;
		strcpy(out->text, msg.text);
	}
	return rc;
}

int fw89_sms_sim_next(struct fw89_sms_reader **reader, struct fw89_sms *out) {
	if (!reader || !out)
		return -EINVAL;
	struct telephony_sms_reader *r = (struct telephony_sms_reader *)*reader;
	struct telephony_sms msg;
	int rc = telephony_sms_sim_next(&r, &msg);
	*reader = (struct fw89_sms_reader *)r;
	if (rc > 0)
		copy_sms(out, &msg);
	return rc;
}

void fw89_sms_sim_close(struct fw89_sms_reader *reader) {
	telephony_sms_sim_close((struct telephony_sms_reader *)reader);
}

int fw89_sms_get(unsigned index, struct fw89_sms *out) {
	return get_sms(index, out, false);
}

int fw89_sms_sim_copy(uint32_t id, uint32_t *ticket) {
	return telephony_sms_sim_copy(id, ticket);
}

int fw89_sms_sim_result(uint32_t ticket) {
	return telephony_sms_sim_result(ticket);
}

int fw89_sms_sim_start(unsigned record, uint32_t *ticket) {
	return telephony_sms_sim_start(record, ticket);
}

int fw89_sms_sim_poll(uint32_t ticket, struct fw89_sms *out) {
	return get_sms(ticket, out, true);
}

int fw89_sms_length(const char *text, unsigned *used, unsigned *limit) {
	return telephony_sms_length(text, used, limit);
}

int fw89_sms_named(uint32_t id) {
	return telephony_sms_named(id);
}

int fw89_sms_parts(const char *text) {
	return telephony_sms_parts(text);
}

static int queued(int err, const uint32_t *id) {
	if (!err)
		sdk_ui_sms_queued(*id);
	return err;
}

int fw89_sms_submit(const char *number, const char *text, unsigned max_parts, uint32_t *id) {
	return queued(telephony_sms_submit(number, text, max_parts, id), id);
}

int fw89_sms_submit_report(const char *number, const char *text, unsigned max_parts,
        bool report, uint32_t *id) {
	return queued(telephony_sms_submit_report(number, text, max_parts, report, id), id);
}

int fw89_sms_send(const char *number, const char *text, uint32_t *id) {
	return queued(telephony_sms_send(number, text, id), id);
}

int fw89_sms_read(uint32_t id) {
	return telephony_sms_read(id);
}

int fw89_sms_delete(uint32_t id) {
	return telephony_sms_delete(id);
}

bool fw89_sms_held(void) {
	return telephony_sms_held();
}

unsigned fw89_sms_waiting(uint8_t count[FW89_SMS_WAITING_KINDS]) {
	return telephony_sms_waiting(count);
}

int fw89_network_name(char name[FW89_NETWORK_NAME], char provider[FW89_NETWORK_NAME]) {
	_Static_assert(FW89_NETWORK_NAME == TELEPHONY_NETWORK_NAME, "names");
	return name && provider ? telephony_network_name(name, provider) : -EINVAL;
}

int fw89_fdn_count(void) {
	return telephony_fdn_count();
}

int fw89_fdn_get(unsigned place, char name[FW89_FDN_NAME], char number[FW89_FDN_NUMBER]) {
	_Static_assert(FW89_FDN_NAME == TELEPHONY_FDN_NAME && FW89_FDN_NUMBER == TELEPHONY_FDN_NUMBER, "sizes");
	return name && number ? telephony_fdn_get(place, name, number) : -EINVAL;
}

int fw89_fdn_switch(bool on, const char *pin2) {
	return telephony_fdn_switch(on, pin2);
}

int fw89_fdn_write(unsigned place, const char *name, const char *number, const char *pin2) {
	return name && number ? telephony_fdn_write(place, name, number, pin2) : -EINVAL;
}

_Static_assert(sizeof(struct phone_access) == sizeof(struct telephony_access) &&
               offsetof(struct phone_access, password) == offsetof(struct telephony_access, password) &&
               sizeof(struct phone_network) == sizeof(struct telephony_network) &&
               offsetof(struct phone_network, name) == offsetof(struct telephony_network, name) &&
               sizeof(struct phone_networks) == sizeof(struct telephony_networks) &&
               offsetof(struct phone_networks, last) == offsetof(struct telephony_networks, last) &&
               (int)PHONE_NETWORK_NO_SIM == (int)TELEPHONY_NETWORK_NO_SIM,
               "fw89/system/phone.h mirrors telephony/network.h");

int phone_access_get(struct phone_access *out) {
	struct telephony_access a;
	int ret = telephony_access_get(&a);

	memcpy(out, &a, sizeof(a));
	memset(&a, 0, sizeof(a));
	return ret;
}

int phone_access_set(const struct phone_access *a) {
	struct telephony_access to;

	if (!a)
		return telephony_access_set(NULL);
	memcpy(&to, a, sizeof(to));
	int ret = telephony_access_set(&to);
	memset(&to, 0, sizeof(to));
	return ret;
}

int phone_network_search(void) {
	return telephony_network_search();
}

int phone_network_choose(const struct phone_network *n) {
	struct telephony_network to;

	memcpy(&to, n, sizeof(to));
	return telephony_network_choose(&to);
}

int phone_network_automatic(void) {
	return telephony_network_automatic();
}

int phone_network_cancel(void) {
	return telephony_network_cancel();
}

void phone_networks(struct phone_networks *out) {
	struct telephony_networks n;

	telephony_networks(&n);
	memcpy(out, &n, sizeof(*out));
}

int phone_network_get(unsigned index, struct phone_network *out) {
	struct telephony_network n;
	int ret = telephony_network_get(index, &n);

	if (ret == 0)
		memcpy(out, &n, sizeof(*out));
	return ret;
}

int fw89_sms_flash(struct fw89_sms *out) {
	struct telephony_sms m;
	int rc = out ? telephony_sms_flash(&m) : -EINVAL;
	if (!rc)
		copy_sms(out, &m);
	return rc;
}
#else
bool fw89_sms_held(void) {
	return false;
}

unsigned fw89_sms_waiting(uint8_t count[FW89_SMS_WAITING_KINDS]) {
	memset(count, 0, FW89_SMS_WAITING_KINDS);
	return 0;
}

int fw89_sms_flash(struct fw89_sms *out) {
	(void)out;
	return -ENOSYS;
}

int fw89_network_name(char name[FW89_NETWORK_NAME], char provider[FW89_NETWORK_NAME]) {
	(void)name;
	(void)provider;
	return -ENOSYS;
}

int phone_access_get(struct phone_access *out) {
	memset(out, 0, sizeof(*out));
	return -ENOSYS;
}

int phone_access_set(const struct phone_access *a) {
	(void)a;
	return -ENOSYS;
}

int phone_network_search(void) {
	return -ENOSYS;
}

int phone_network_choose(const struct phone_network *n) {
	(void)n;
	return -ENOSYS;
}

int phone_network_automatic(void) {
	return -ENOSYS;
}

int phone_network_cancel(void) {
	return -ENOSYS;
}

void phone_networks(struct phone_networks *out) {
	memset(out, 0, sizeof(*out));
}

int phone_network_get(unsigned index, struct phone_network *out) {
	(void)index;
	(void)out;
	return -ENOENT;
}

int fw89_fdn_count(void) {
	return -ENOSYS;
}

int fw89_fdn_get(unsigned place, char name[FW89_FDN_NAME], char number[FW89_FDN_NUMBER]) {
	(void)place;
	(void)name;
	(void)number;
	return -ENOSYS;
}

int fw89_fdn_switch(bool on, const char *pin2) {
	(void)on;
	(void)pin2;
	return -ENOSYS;
}

int fw89_fdn_write(unsigned place, const char *name, const char *number, const char *pin2) {
	(void)place;
	(void)name;
	(void)number;
	(void)pin2;
	return -ENOSYS;
}

int fw89_broadcast_topics(uint16_t *topics, unsigned capacity) {
	(void)topics;
	(void)capacity;
	return -ENOSYS;
}

int fw89_broadcast_subscribe(const uint16_t *topics, unsigned count) {
	(void)topics;
	(void)count;
	return -ENOSYS;
}

int fw89_broadcast_read(unsigned page, struct fw89_broadcast *out) {
	(void)page;
	(void)out;
	return -ENOSYS;
}

int fw89_sms_sim_copy(uint32_t id, uint32_t *ticket) {
	(void)id;
	(void)ticket;
	return -ENOSYS;
}

int fw89_sms_sim_result(uint32_t ticket) {
	(void)ticket;
	return -ENOSYS;
}

int fw89_sms_sim_next(struct fw89_sms_reader **reader, struct fw89_sms *out) {
	(void)reader;
	(void)out;
	return -ENOSYS;
}

void fw89_sms_sim_close(struct fw89_sms_reader *reader) {
	(void)reader;
}

int fw89_sms_sim_start(unsigned record, uint32_t *ticket) {
	(void)record;
	(void)ticket;
	return -ENOSYS;
}

int fw89_sms_sim_poll(uint32_t ticket, struct fw89_sms *out) {
	(void)ticket;
	(void)out;
	return -ENOSYS;
}

int fw89_sms_get(unsigned index, struct fw89_sms *out) {
	(void)index;
	(void)out;
	return -ENOSYS;
}

int fw89_sms_length(const char *text, unsigned *used, unsigned *limit) {
	(void)text;
	(void)used;
	(void)limit;
	return -ENOSYS;
}

int fw89_sms_named(uint32_t id) {
	(void)id;
	return -ENOSYS;
}

int fw89_sms_parts(const char *text) {
	(void)text;
	return -ENOSYS;
}

int fw89_sms_submit(const char *number, const char *text, unsigned max_parts, uint32_t *id) {
	(void)max_parts;
	return fw89_sms_send(number, text, id);
}

int fw89_sms_submit_report(const char *number, const char *text, unsigned max_parts,
        bool report, uint32_t *id) {
	(void)report;
	return fw89_sms_submit(number, text, max_parts, id);
}

int fw89_sms_send(const char *number, const char *text, uint32_t *id) {
	(void)number;
	(void)text;
	(void)id;
	return -ENOSYS;
}

int fw89_sms_read(uint32_t id) {
	(void)id;
	return -ENOSYS;
}

int fw89_sms_delete(uint32_t id) {
	(void)id;
	return -ENOSYS;
}
#endif

#ifdef FW89_SDK_MESSAGING
_Static_assert(FW89_USSD_TEXT == TELEPHONY_USSD_TEXT, "USSD result size mismatch");

int fw89_ussd_send(const char *code, uint32_t *id) {
	return telephony_ussd_send(code, id);
}

int fw89_ussd_get(uint32_t id, struct fw89_ussd *out) {
	if (!out)
		return -EINVAL;
	return telephony_ussd_get(id, &out->status, &out->more, out->text);
}

int fw89_ussd_reply(uint32_t id, const char *text) {
	return telephony_ussd_reply(id, text);
}

int fw89_ussd_cancel(uint32_t id) {
	return telephony_ussd_cancel(id);
}
#else
int fw89_ussd_send(const char *code, uint32_t *id) {
	(void)code;
	(void)id;
	return -ENOSYS;
}

int fw89_ussd_get(uint32_t id, struct fw89_ussd *out) {
	(void)id;
	(void)out;
	return -ENOSYS;
}

int fw89_ussd_reply(uint32_t id, const char *text) {
	(void)id;
	(void)text;
	return -ENOSYS;
}

int fw89_ussd_cancel(uint32_t id) {
	(void)id;
	return -ENOSYS;
}
#endif

int fw89_sim_menu_open(struct fw89_sim_menu **out) {
	if (!out)
		return -EINVAL;
	*out = NULL;
#ifdef FW89_SDK_MESSAGING
	struct telephony_menu *m;
	int rc = telephony_menu_open(&m);
	if (rc >= 0)
		*out = (struct fw89_sim_menu *)m;
	return rc;
#else
	return -ENOSYS;
#endif
}

const char *fw89_sim_menu_label(struct fw89_sim_menu *menu, unsigned index) {
#ifdef FW89_SDK_MESSAGING
	return telephony_menu_label((struct telephony_menu *)menu, index);
#else
	(void)menu;
	(void)index;
	return NULL;
#endif
}

int fw89_sim_menu_select(struct fw89_sim_menu *menu, unsigned index, const char **text) {
#ifdef FW89_SDK_MESSAGING
	return telephony_menu_select((struct telephony_menu *)menu, index, text);
#else
	(void)menu;
	(void)index;
	(void)text;
	return -ENOSYS;
#endif
}

void fw89_sim_menu_done(struct fw89_sim_menu *menu) {
#ifdef FW89_SDK_MESSAGING
	telephony_menu_done((struct telephony_menu *)menu);
#else
	(void)menu;
#endif
}

void fw89_sim_menu_close(struct fw89_sim_menu *menu) {
#ifdef FW89_SDK_MESSAGING
	telephony_menu_close((struct telephony_menu *)menu);
#else
	(void)menu;
#endif
}
