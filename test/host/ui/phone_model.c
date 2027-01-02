/* SPDX-License-Identifier: MIT */
/* Settings > SIM and network without a stack: the SIM's locks and fixed dialling, the access point and
 * the networks, moved by the walk's "phone" lines (runner.c). What the pages ask for goes to "saw". */
#include <fw89/system/sim.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/bus.h>
#include <fw89/system/phone.h>

void runner_note(const char *text);
bool phone_command(int argc, char *argv[]);
void phone_code_answer(unsigned op, bool ok);

int __real_fw89_sim_get_lock_state(struct fw89_sim_lock *out);
int __wrap_fw89_sim_get_lock_state(struct fw89_sim_lock *out);
int __wrap_fw89_sim_fixed_dialing_count(void);
int __wrap_fw89_sim_fixed_dialing_get_entry(unsigned place, char name[FW89_FDN_NAME], char number[FW89_FDN_NUMBER]);
int __wrap_fw89_sim_fixed_dialing_set_enabled(bool on, const char *pin2);
int __wrap_fw89_sim_fixed_dialing_set_entry(unsigned place, const char *name, const char *number, const char *pin2);
int __wrap_phone_access_get(struct phone_access *out);
int __wrap_phone_access_set(const struct phone_access *a);
int __wrap_phone_network_search(void);
int __wrap_phone_network_choose(const struct phone_network *n);
int __wrap_phone_network_automatic(void);
int __wrap_phone_network_cancel(void);
void __wrap_phone_networks(struct phone_networks *out);
int __wrap_phone_network_get(unsigned index, struct phone_network *out);

#define PLACES 4

static bool sim;
static int sim_error, refusal;
static struct fw89_sim_lock lock = {1, 3, 10, 3, 10, 0};
static struct place {
	char name[FW89_FDN_NAME], number[FW89_FDN_NUMBER];
} places[PLACES] = {{"Ann", "+493012345678"}, {"", ""}, {"", "112233"}}, asked;
static unsigned asked_place;
static bool asked_on;

static struct phone_access access_point = {.name = "internet"};
static bool own_access;
static struct phone_networks networks;
static const struct phone_network air[] = {
        {.mcc = 262, .mnc = 1, .signal = 4, .name = "Telekom.de"},
        {.mcc = 262, .mnc = 2, .signal = 2, .name = "Vodafone.de"},
        {.mcc = 262, .mnc = 3, .signal = 1, .forbidden = true, .name = "o2 - de with a long name"},
};

__attribute__((format(printf, 1, 2))) static void note(const char *fmt, ...) {
	char text[48];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	runner_note(text);
}

/* phone sim PIN_ON PIN PIN2 PUK2 FDN | phone sim error ERRNO | phone refuse ERRNO|0
 * phone network idle|searching|list|trying|chosen|none|missing|refused|busy|nosim [manual]
 * Without a SIM ("phone sim error 19", ENODEV) a search is over as soon as it is asked for. */
bool phone_command(int argc, char *argv[]) {
	static const char *const states[] = {
	        "idle", "searching", "list", "trying", "chosen", "none", "missing", "refused", "busy",
	        "nosim"};

	if (argc == 7 && !strcmp(argv[1], "sim")) {
		sim = true;
		sim_error = 0;
		lock = (struct fw89_sim_lock){(int8_t)atoi(argv[2]), (int8_t)atoi(argv[3]), 10,
		        (int8_t)atoi(argv[4]), (int8_t)atoi(argv[5]), (int8_t)atoi(argv[6])};
		return true;
	}
	if (argc == 4 && !strcmp(argv[1], "sim")) {
		sim = true;
		sim_error = -atoi(argv[3]);
		return true;
	}
	if (argc == 3 && !strcmp(argv[1], "refuse")) {
		refusal = -atoi(argv[2]);
		return true;
	}
	if (argc < 3 || strcmp(argv[1], "network"))
		return false;
	for (unsigned i = 0; i < sizeof(states) / sizeof(states[0]); i++) {
		if (!strcmp(argv[2], states[i])) {
			networks.state = (uint8_t)i;
			networks.manual = argc == 4;
			networks.found = i == PHONE_NETWORK_LIST ? 3 : 0;
			return true;
		}
	}
	return false;
}

void phone_code_answer(unsigned op, bool ok) {
	if (ok && (op == FW89_SIM_FDN_ON || op == FW89_SIM_FDN_OFF))
		lock.fdn = asked_on;
	else if (ok && op == FW89_SIM_FDN_WRITE && asked_place)
		places[asked_place - 1] = asked;
	else if (ok && (op == FW89_SIM_PIN_ON || op == FW89_SIM_PIN_OFF))
		lock.pin_on = op == FW89_SIM_PIN_ON;
}

int __wrap_fw89_sim_get_lock_state(struct fw89_sim_lock *out) {
	if (!sim)
		return __real_fw89_sim_get_lock_state(out);
	*out = lock;
	return sim_error;
}

int __wrap_fw89_sim_fixed_dialing_count(void) {
	return !sim ? -ENOSYS : sim_error ? sim_error : PLACES;
}

int __wrap_fw89_sim_fixed_dialing_get_entry(unsigned place, char name[FW89_FDN_NAME], char number[FW89_FDN_NUMBER]) {
	if (!place || place > PLACES)
		return -EINVAL;
	strcpy(name, places[place - 1].name);
	strcpy(number, places[place - 1].number);
	return 0;
}

int __wrap_fw89_sim_fixed_dialing_set_enabled(bool on, const char *pin2) {
	if (refusal)
		return refusal;
	note("fixed %s %s", on ? "on" : "off", pin2 ? pin2 : "-");
	asked_on = on;
	return 0;
}

int __wrap_fw89_sim_fixed_dialing_set_entry(unsigned place, const char *name, const char *number, const char *pin2) {
	if (refusal)
		return refusal;
	note("fixed %u '%s' '%s' %s", place, name, number, pin2 ? pin2 : "-");
	asked_place = place;
	strcpy(asked.name, name);
	strcpy(asked.number, number);
	return 0;
}

int __wrap_phone_access_get(struct phone_access *out) {
	*out = access_point;
	return own_access;
}

int __wrap_phone_access_set(const struct phone_access *a) {
	if (refusal)
		return refusal;
	own_access = a != NULL;
	access_point = a ? *a : (struct phone_access){.name = "internet"};
	note("access %s '%s' '%s'", access_point.name, access_point.user, access_point.password);
	return 0;
}

int __wrap_phone_network_search(void) {
	if (refusal)
		return refusal;
	note("search");
	networks.state = sim_error == -ENODEV ? PHONE_NETWORK_NO_SIM : PHONE_NETWORK_SEARCHING;
	return 0;
}

int __wrap_phone_network_choose(const struct phone_network *n) {
	note("choose %u %02u", n->mcc, n->mnc);
	networks.last = *n;
	return 0;
}

int __wrap_phone_network_automatic(void) {
	note("automatic");
	return 0;
}

int __wrap_phone_network_cancel(void) {
	note("cancel");
	networks.state = PHONE_NETWORK_IDLE;
	return 0;
}

void __wrap_phone_networks(struct phone_networks *out) {
	*out = networks;
}

int __wrap_phone_network_get(unsigned index, struct phone_network *out) {
	if (index >= networks.found)
		return -ENOENT;
	*out = air[index];
	return 0;
}
