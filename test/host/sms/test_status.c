/* SPDX-License-Identifier: MIT */
/* The call and the PIN as status.c gives them to the UI while the radio or the stack goes away. */
#include <assert.h>

#include "../../../services/telephony/src/status.c"

static struct l23_call stack_call;
static struct l23_status stack_status;
static unsigned hangups, rejects, clears, asks;
static int pin_left = -1, dial_ret, reply;
void telephony_toolkit_due(void *ctx) { (void)ctx; }
int telephony_toolkit_poll(void) { return -1; }
int sim_clock_poll(void) { return -1; }
void telephony_network_publish(struct bus *b) { (void)b; }

static struct telephony_pin_result pin_event, puk_event;
static struct telephony_time time_event;
static int puk_left = -1, puk_events, unblocks;
static bool transmit = true;

int osmo_l23_status(struct l23_status *out) {
	*out = stack_status;
	return 0;
}
int osmo_l23_call_status(struct l23_call *out) {
	assert(!stack_gone);
	*out = stack_call;
	return 0;
}
int osmo_l23_call_hangup(void) {
	assert(!stack_gone);
	hangups++;
	return 0;
}
int osmo_l23_call_reject(void) {
	rejects++;
	return 0;
}
int osmo_l23_call_clear(void) {
	clears++;
	stack_call = (struct l23_call){0};
	return 0;
}
/* The paths a dial took, in order. */
static char dial_path[4];
static int limited_ret;
static int took(char path, int ret) {
	dial_path[strlen(dial_path)] = path;
	return ret;
}
int osmo_l23_call_dial(const char *n) { (void)n; return took('d', dial_ret); }
int osmo_l23_call_dial_limited(const char *n) { (void)n; return took('l', limited_ret); }
int osmo_l23_call_dial_no_sim(const char *n) { (void)n; return took('n', 0); }
int osmo_l23_call_answer(void) { return 0; }
int osmo_l23_call_join(void) { return 0; }
int osmo_l23_call_hold(void) { return 0; }
int osmo_l23_call_retrieve(void) { return 0; }
int osmo_l23_call_dtmf(const char *d) { (void)d; return 0; }
void osmo_l23_call_set_device_ecc(const uint8_t r[4]) { (void)r; }
int osmo_l23_sim_pin(const char *p) { (void)p; return 0; }
int osmo_l23_sim_insert(void) { return 0; }
void osmo_l23_set_loop_hook(void (*fn)(void)) { (void)fn; }
int l1_pin_tries(void) { return pin_left; }
int l1_puk_tries(void) { return puk_left; }
int osmo_l23_sim_unblock(const char *puk, const char *pin) {
	assert(!strcmp(puk, "12345678") && !strcmp(pin, "4321"));
	unblocks++;
	return 0;
}
static int pin2_left = 3, puk2_left = 10, pin_on = 1, codes;
static enum l23_sim_code last_code;
int l1_pin2_tries(void) { return pin2_left; }
int l1_puk2_tries(void) { return puk2_left; }
int osmo_l23_fdn_state(void) { return 1; }
static int fdn_changes;
int osmo_l23_fdn_count(void) { return 8; }
int osmo_l23_fdn_get(unsigned record, struct l23_fdn_entry *out) {
	if (record > 8)
		return -EINVAL;
	*out = (struct l23_fdn_entry){.name = "Ann", .number = "+49301?", .cut = record == 2};
	return 0;
}
int osmo_l23_fdn_switch(bool on, const char *pin2) {
	assert(!on && !strcmp(pin2, "2222"));
	fdn_changes++;
	return 0;
}
int osmo_l23_fdn_write(unsigned record, const char *name, const char *number, const char *pin2) {
	assert(record == 3 && !strcmp(name, "Ann") && !strcmp(number, "112") && !pin2);
	fdn_changes++;
	return -EBUSY;
}
int l1_pin_on(void) { return pin_on; }
int osmo_l23_sim_code(enum l23_sim_code code, const char *now, const char *next) {
	assert(!strcmp(now, "1234") && !next == (code == L23_SIM_PIN_ON || code == L23_SIM_PIN_OFF));
	last_code = code;
	codes++;
	return 0;
}
int siegsm_init(const struct siegsm_config *c) { return c->api_version ? 0 : -EINVAL; }
int sim_start(struct sim_atr *a) { (void)a; return -ETIMEDOUT; }
bool sim_up(void) { return true; }
static struct sim_status card;
void sim_status(struct sim_status *s) { *s = card; }
bool platform_board_ecc(uint8_t r[4]) { (void)r; return false; }
bool telephony_transmit_on(void) { return transmit; }
int telephony_radio_user(bool on) { (void)on; return 0; }
int telephony_transmit_request(uint8_t op, struct telephony_transmit *o) { (void)op; (void)o; return 0; }
int telephony_dsp_poll(void) { return -1; }
void telephony_diag_poll(void) {}
void telephony_diag_event(int k, const char *f, ...) { (void)k; (void)f; }
void telephony_sms_start(void) {}
void telephony_sms_publish(struct bus *b) { (void)b; }
int telephony_sms_wait(void) { return -1; }
void telephony_ussd_start(void) {}
void telephony_ussd_publish(struct bus *b) { (void)b; }
struct bus *bus_open(enum bus_endpoint e, unsigned d) { (void)e; (void)d; return NULL; }
int bus_fd(const struct bus *b) { (void)b; return -1; }
int bus_pending(const struct bus *b) {
	(void)b;
	return 0;
}
int bus_recv(struct bus *b, struct bus_msg *m, int t) { (void)b; (void)m; (void)t; return -EAGAIN; }
static uint8_t replied[16];
int bus_reply(struct bus *b, const struct bus_msg *r, int status, const void *d, size_t n) {
	(void)b;
	(void)r;
	(void)d;
	(void)n;
	reply = status;
	if (n && n <= sizeof(replied))
		memcpy(replied, d, n);
	return 0;
}
static struct telephony_sim_code_result code_event;
int bus_publish(struct bus *b, enum bus_topic t, uint16_t type, const void *d, size_t n) {
	(void)b;
	(void)t;
	if (type == TELEPHONY_EVT_PIN) {
		assert(n == sizeof(pin_event));
		memcpy(&pin_event, d, n);
		asks++;
	}
	if (type == TELEPHONY_EVT_SIM_CODE) {
		assert(n == sizeof(code_event));
		memcpy(&code_event, d, n);
	}
	if (type == TELEPHONY_EVT_PUK) {
		assert(n == sizeof(puk_event));
		memcpy(&puk_event, d, n);
		puk_events++;
	}
	if (type == TELEPHONY_EVT_TIME) {
		assert(n == sizeof(time_event));
		memcpy(&time_event, d, n);
	}
	return 0;
}

/* One turn of the status thread: the call the UI has afterwards. */
static uint8_t turn(void) {
	struct telephony_call c;
	if (!call_view(&c) && (!have_last_call || memcmp(&c, &last_call, sizeof(c))))
		publish_call(&c);
	return last_call.state;
}

static int ask(uint8_t op) {
	struct telephony_call_req c = {.op = op};
	struct bus_msg m = {0};
	memcpy(m.data, &c, sizeof(c));
	reply = 1;
	call_request(&m);
	return reply;
}

static int unblock(const char *puk, const char *pin) {
	struct telephony_unblock u = {0};
	struct bus_msg m = {0};
	strcpy(u.puk, puk);
	strcpy(u.pin, pin);
	memcpy(m.data, &u, sizeof(u));
	reply = 1;
	unblock_request(&m, sizeof(u));
	return reply;
}

static int code_request(uint8_t op, const char *next) {
	struct telephony_sim_code c = {.op = op, .now = "1234"};
	struct bus_msg m = {0};

	strcpy(c.next, next);
	memcpy(m.data, &c, sizeof(c));
	reply = 1;
	sim_code_request(&m, sizeof(c));
	return reply;
}

/* The whole names: told with the status, and a change of theirs alone publishes it again. */
static void network_names(void) {
	char name[TELEPHONY_NETWORK_NAME], provider[TELEPHONY_NETWORK_NAME];
	struct telephony_status now;
	struct names whole;

	stack_status.registration = L23_ROAMING;
	strcpy(stack_status.operator, "Net");
	strcpy(stack_status.name, "A network's whole name");
	strcpy(stack_status.provider, "My SIM");
	assert(!status_read(&now, &whole) && names_changed(&whole) && !strcmp(now.operator, "Net"));
	assert(!telephony_network_name(name, provider));
	assert(!strcmp(name, "A network's whole name") && !strcmp(provider, "My SIM"));
	assert(!status_read(&now, &whole) && !names_changed(&whole));
	strcpy(stack_status.provider, "");
	assert(!status_read(&now, &whole) && names_changed(&whole));
	/* GSM turned off: no names. */
	telephony_status_user_off(true);
	assert(!status_read(&now, &whole) && names_changed(&whole));
	assert(!telephony_network_name(name, provider) && !name[0] && !provider[0]);
	telephony_status_user_off(false);
	memset(stack_status.operator, 0, sizeof(stack_status.operator));
	memset(stack_status.name, 0, sizeof(stack_status.name));
}

/* Fixed dialling's list and switch, on a card that asks for nothing and could still take PIN2. */
static void fixed_dialling(void) {
	char name[TELEPHONY_FDN_NAME], number[TELEPHONY_FDN_NUMBER];

	stack_status.registration = L23_REGISTERED;
	pin2_left = 3;
	assert(telephony_fdn_count() == 8);
	assert(!telephony_fdn_get(1, name, number) && !strcmp(name, "Ann") && !strcmp(number, "+49301?"));
	assert(telephony_fdn_get(2, name, number) == 1 && telephony_fdn_get(9, name, number) == -EINVAL);
	assert(!telephony_fdn_switch(false, "2222") && fdn_changes == 1);
	assert(telephony_fdn_write(3, "Ann", "112", NULL) == -EBUSY && fdn_changes == 2);
	pin2_left = 0;
	assert(telephony_fdn_switch(false, "2222") == -EPERM);
	assert(telephony_fdn_write(3, "Ann", "112", NULL) == -EPERM && telephony_fdn_count() == 8);
	pin2_left = 3;
	stack_status.registration = L23_PIN_REQUIRED;
	assert(telephony_fdn_switch(false, "2222") == -EBUSY && telephony_fdn_count() == -EBUSY);
	stack_status.registration = L23_OFF;
	assert(telephony_fdn_write(3, "Ann", "112", NULL) == -ENODEV);
	assert(telephony_fdn_get(1, name, number) == -ENODEV && fdn_changes == 2);
	on_code_result(NULL, L23_SIM_FDN_WRITE, SIEGSM_PIN_BLOCKED, 0);
	assert(code_event.op == TELEPHONY_SIM_FDN_WRITE && code_event.result == TELEPHONY_PIN_BLOCKED);
}

/* The SIM's other codes reach a card that asks for nothing and could take them; and no code of
 * this kind is dialled. */
static void sim_codes(void) {
	pin_left = 3;
	stack_status.registration = L23_REGISTERED;
	assert(!code_request(TELEPHONY_SIM_CHANGE_PIN, "4321") && codes == 1);
	assert(!code_request(TELEPHONY_SIM_PIN_OFF, "") && codes == 2 && last_code == L23_SIM_PIN_OFF);
	assert(code_request(TELEPHONY_SIM_PIN_ON, "") == -EPERM);
	pin_on = 0;
	assert(code_request(TELEPHONY_SIM_CHANGE_PIN, "4321") == -EPERM);
	assert(code_request(TELEPHONY_SIM_PIN_OFF, "") == -EPERM);
	assert(!code_request(TELEPHONY_SIM_PIN_ON, "") && codes == 3);
	assert(!code_request(TELEPHONY_SIM_CHANGE_PIN2, "4321") && codes == 4);
	pin2_left = 0;
	assert(code_request(TELEPHONY_SIM_CHANGE_PIN2, "4321") == -EPERM);
	assert(!code_request(TELEPHONY_SIM_UNBLOCK_PIN2, "4321") && codes == 5);
	puk2_left = 0;
	assert(code_request(TELEPHONY_SIM_UNBLOCK_PIN2, "4321") == -EPERM);
	/* Nothing the card didn't tell stands in the way. */
	pin_on = pin2_left = puk2_left = pin_left = -1;
	assert(!code_request(TELEPHONY_SIM_CHANGE_PIN2, "4321") && codes == 6);
	stack_status.registration = L23_PIN_REQUIRED;
	assert(code_request(TELEPHONY_SIM_CHANGE_PIN, "4321") == -EBUSY);
	stack_status.registration = L23_OFF;
	assert(code_request(TELEPHONY_SIM_CHANGE_PIN, "4321") == -ENODEV && codes == 6);

	struct bus_msg m = {0};
	memset(m.data, '1', sizeof(struct telephony_sim_code)); /* no end */
	sim_code_request(&m, sizeof(struct telephony_sim_code));
	assert(reply == -EINVAL);
	sim_code_request(&m, 3);
	assert(reply == -EINVAL && codes == 6);

	on_code_result(NULL, L23_SIM_CHANGE_PIN2, SIEGSM_PIN_WRONG, 2);
	assert(code_event.op == TELEPHONY_SIM_CHANGE_PIN2 && code_event.result == TELEPHONY_PIN_WRONG &&
	       code_event.tries == 2);
	stack_status.registration = L23_REGISTERED;
	pin_on = 1;
	pin_left = 2;
	sim_lock_request(&m);
	struct telephony_sim_lock l;
	memcpy(&l, replied, sizeof(l));
	assert(!reply && l.pin_on == 1 && l.pin_tries == 2 && l.puk2_tries == -1 && l.fdn == 1);

	static const char *const typed[] = {"**04*1234*5678*5678#", "**042*1234", "**05*12345678*1234*1234",
	                                    "**052*", "**04"};
	dial_path[0] = '\0';
	for (unsigned i = 0; i < sizeof(typed) / sizeof(*typed); i++)
		assert(dial(typed[i]) == -EINVAL);
	assert(!dial_path[0]);
	pin_left = -1;
}

static void blocked_sim(void) {
	struct telephony_status st = {.registration = TELEPHONY_SEARCHING};
	publish(&st);
	/* Blocked from an earlier start: the PUK's tries are told with the PIN's. */
	pin_left = 0;
	puk_left = 10;
	st.registration = TELEPHONY_PIN_REQUIRED;
	publish(&st);
	assert(pin_event.result == TELEPHONY_PIN_ASKED && !pin_event.tries);
	assert(puk_events == 1 && puk_event.result == TELEPHONY_PIN_ASKED && puk_event.tries == 10);

	stack_status.registration = L23_SEARCHING;
	assert(unblock("12345678", "4321") == -EBUSY);
	stack_status.registration = L23_PIN_REQUIRED;
	pin_left = 2;
	assert(unblock("12345678", "4321") == -EPERM);
	pin_left = 0;
	assert(!unblocks && !unblock("12345678", "4321") && unblocks == 1);
	on_puk_result(NULL, SIEGSM_PIN_WRONG, 9);
	assert(puk_events == 2 && puk_event.result == TELEPHONY_PIN_WRONG && puk_event.tries == 9);
	assert(unblocks == 1);
	puk_left = 0;
	assert(unblock("12345678", "4321") == -EPERM && unblocks == 1);
	/* The last wrong PIN, on a card whose PUK is used up, and on one that tells nothing. */
	on_pin_result(NULL, SIEGSM_PIN_BLOCKED, 0);
	assert(puk_events == 3 && puk_event.result == TELEPHONY_PIN_BLOCKED);
	puk_left = -1;
	on_pin_result(NULL, SIEGSM_PIN_BLOCKED, 0);
	assert(puk_event.result == TELEPHONY_PIN_ASKED && !puk_event.tries);

	/* No answer: the tries read again. A PUK that was taken all the same leads to the PIN. */
	pin_left = 0;
	unsigned pins = asks;
	on_puk_result(NULL, SIEGSM_PIN_ERROR, 8);
	assert(puk_event.result == TELEPHONY_PIN_ERROR && puk_event.tries == 8 && asks == pins);
	pin_left = 3;
	on_puk_result(NULL, SIEGSM_PIN_ERROR, 10);
	assert(asks == pins + 1 && pin_event.result == TELEPHONY_PIN_ASKED && pin_event.tries == 3);
	on_pin_result(NULL, SIEGSM_PIN_ERROR, 2);
	assert(pin_event.result == TELEPHONY_PIN_ERROR && pin_event.tries == 2 && unblocks == 1);
	stack_status.registration = L23_SEARCHING;
}

static void network_time(void) {
	on_network_time(NULL, &(struct siegsm_network_time){.has_zone = true, .zone_min = -210});
	assert(!time_event.has_utc && time_event.has_zone && time_event.zone_min == -210);
	on_network_time(NULL, &(struct siegsm_network_time){.has_utc = true, .utc = 1798135509});
	assert(time_event.has_utc && time_event.utc == 1798135509 && time_event.mono_ms > 0);
}

static void talking(uint8_t state) {
	stack_call = (struct l23_call){.state = state, .number = "1000"};
	assert(turn() == state);
}

static const char *path(enum l23_registration registration, int limited, enum sim_state sim) {
	memset(dial_path, 0, sizeof(dial_path));
	stack_status.registration = registration;
	limited_ret = limited;
	card = (struct sim_status){.starts = 1, .state = sim};
	dial("112");
	return dial_path;
}

/* Without service the stack decides, whatever the reason: a cell and an emergency number do. */
static void emergency(void) {
	assert(!strcmp(path(L23_REGISTERED, 0, SIM_UP), "d"));
	assert(!strcmp(path(L23_ROAMING, 0, SIM_UP), "d"));
	assert(!strcmp(path(L23_UNREGISTERED, 0, SIM_UP), "l"));
	assert(!strcmp(path(L23_SEARCHING, 0, SIM_UP), "l"));
	assert(!strcmp(path(L23_OFF, 0, SIM_UP), "l"));
	assert(!strcmp(path(L23_OFF, -ENETUNREACH, SIM_UP), "l"));
	assert(!strcmp(path(L23_OFF, -ENETUNREACH, SIM_NO_ATR), "ln"));
	assert(!strcmp(path(L23_OFF, -ENETUNREACH, SIM_PARITY), "ln"));
	assert(!strcmp(path(L23_OFF, -EBUSY, SIM_NO_ATR), "l"));
	assert(!strcmp(path(L23_PIN_REQUIRED, 0, SIM_UP), ""));
	card = (struct sim_status){0};
}

static void lost_link(void) {
	unsigned before = hangups;

	/* No speech without a radio link, and the call isn't over. */
	talking(TELEPHONY_CALL_ACTIVE);
	assert(telephony_call_active());
	talking(TELEPHONY_CALL_LOST);
	assert(!telephony_call_active() && ask(TELEPHONY_CALL_HANGUP) == 0 && hangups == before + 1);
	talking(TELEPHONY_CALL_TWO);
	assert(telephony_call_active());
	/* The radio goes meanwhile. */
	talking(TELEPHONY_CALL_LOST);
	on_radio(NULL, false);
	assert(turn() == TELEPHONY_CALL_ENDED);
	on_radio(NULL, true);
	stack_call = (struct l23_call){0};
	(void)turn();
	assert(ask(TELEPHONY_CALL_CLEAR) == 0 && turn() == TELEPHONY_CALL_NONE);
	hangups = before;
	talking(TELEPHONY_CALL_INCOMING);
}

int main(void) {
	bus = (struct bus *)&reply;
	assert(turn() == TELEPHONY_CALL_NONE);

	/* The radio goes: the call has ended for the UI, which clears it without the stack. */
	talking(TELEPHONY_CALL_ACTIVE);
	on_radio(NULL, false);
	assert(ask(TELEPHONY_CALL_HANGUP) == 0);
	assert(turn() == TELEPHONY_CALL_ENDED && !strcmp(last_call.number, "1000") && hangups == 1);
	assert(turn() == TELEPHONY_CALL_ENDED && hangups == 1);
	assert(ask(TELEPHONY_CALL_DIAL) == -ENETDOWN);
	assert(ask(TELEPHONY_CALL_CLEAR) == 0 && turn() == TELEPHONY_CALL_NONE);
	/* The radio is back before the stack has noticed: the old call does not come back. */
	on_radio(NULL, true);
	assert(turn() == TELEPHONY_CALL_NONE);
	stack_call.state = TELEPHONY_CALL_ENDED;
	assert(turn() == TELEPHONY_CALL_NONE && clears == 1 && turn() == TELEPHONY_CALL_NONE);
	talking(TELEPHONY_CALL_INCOMING);

	/* Not cleared by the time the radio is back: it stays until it is, or another call comes. */
	on_radio(NULL, false);
	assert(turn() == TELEPHONY_CALL_ENDED && rejects == 1);
	on_radio(NULL, true);
	stack_call = (struct l23_call){0};
	assert(turn() == TELEPHONY_CALL_ENDED && turn() == TELEPHONY_CALL_ENDED);
	assert(ask(TELEPHONY_CALL_CLEAR) == 0 && turn() == TELEPHONY_CALL_NONE);
	talking(TELEPHONY_CALL_ACTIVE);
	on_radio(NULL, false);
	(void)turn();
	on_radio(NULL, true);
	stack_call = (struct l23_call){0};
	(void)turn();
	talking(TELEPHONY_CALL_INCOMING);

	/* The attempts left are told when the SIM asks, once, if the card gave them. */
	struct telephony_status st = {.registration = TELEPHONY_PIN_REQUIRED};
	publish(&st);
	assert(!asks);
	st.registration = TELEPHONY_SEARCHING;
	publish(&st);
	st.registration = TELEPHONY_PIN_REQUIRED;
	pin_left = 1;
	publish(&st);
	st.signal = 3;
	publish(&st);
	assert(asks == 1 && pin_event.result == TELEPHONY_PIN_ASKED && pin_event.tries == 1);

	blocked_sim();
	sim_codes();
	fixed_dialling();
	network_names();
	network_time();
	emergency();
	lost_link();

	/* The stack itself ends: nothing asks it any more. */
	telephony_status_stack_gone();
	assert(turn() == TELEPHONY_CALL_ENDED && hangups == 2);
	assert(ask(TELEPHONY_CALL_CLEAR) == 0 && turn() == TELEPHONY_CALL_NONE);
	assert(!telephony_status(&st) && st.registration == TELEPHONY_OFF);
	assert(ask(TELEPHONY_CALL_ANSWER) == -ENETDOWN);
	return 0;
}
