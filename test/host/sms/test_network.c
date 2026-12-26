/* SPDX-License-Identifier: MIT */
/* The access point and the network choice (services/telephony/src/network.c) on a fake stack. */
#include <assert.h>
#include <stdlib.h>

#include "../../../services/telephony/src/network.c"

static struct telephony_access kept;
static bool have_kept, up = true;
static int keep_ret, wakes, events;
static struct l23_apn used;
static bool own_used;
static struct l23_network_choice choice;
static void (*stack_changed)(void);
static char config[64];

int telephony_access_kept(struct telephony_access *out) {
	*out = kept;
	return have_kept;
}
int telephony_access_keep(const struct telephony_access *a) {
	if (keep_ret == 0 && (have_kept = a != NULL))
		kept = *a;
	return keep_ret;
}
bool telephony_status_up(void) { return up; }
void telephony_status_wake(void) { wakes++; }
int osmo_l23_apn_set(const struct l23_apn *apn) {
	if (apn && strchr(apn->name, ' '))
		return -EINVAL;
	if ((own_used = apn != NULL))
		used = *apn;
	return 0;
}
int osmo_l23_network_search(void) { return 0; }
int osmo_l23_network_choose(uint16_t mcc, uint16_t mnc, bool three) {
	assert(mcc == 310 && mnc == 26 && three);
	return 0;
}
int osmo_l23_network_automatic(void) { return 0; }
int osmo_l23_network_cancel(void) { return 0; }
void osmo_l23_network_choice(struct l23_network_choice *out) { *out = choice; }
int osmo_l23_network_get(unsigned index, struct l23_network *out) {
	*out = (struct l23_network){.mcc = 310, .mnc = 26, .three_digits = true, .signal = 3, .name = "T"};
	return index ? -ENOENT : 0;
}
void osmo_l23_network_callback(void (*fn)(void)) { stack_changed = fn; }
int bus_publish(struct bus *b, enum bus_topic topic, uint16_t type, const void *data, size_t len) {
	(void)b;
	(void)data;
	assert(topic == BUS_TOPIC_TELEPHONY && type == TELEPHONY_EVT_NETWORK && !len);
	return ++events;
}
static int writes;
int telephony_config_line(const char *path, const char *from, const char *to) {
	char text[512];
	FILE *f = fopen(path, "r");
	size_t n = fread(text, 1, sizeof(text) - 1, f);
	char *at;

	fclose(f);
	text[n] = '\0';
	assert((at = strstr(text, from)));
	f = fopen(path, "w");
	fprintf(f, "%.*s%s%s", (int)(at - text), text, to, at + strlen(from));
	fclose(f);
	writes++;
	return 0;
}

static void write_config(const char *mode, const char *apn) {
	FILE *f = fopen(config, "w");

	assert(f);
	fprintf(f, "ms 1\n sim reader\n network-selection-mode %s\n apn %s\n  no shutdown\n", mode, apn);
	fclose(f);
}

static void tell(uint8_t state, bool manual) {
	choice.state = state;
	choice.manual = manual;
	stack_changed();
	telephony_network_publish((struct bus *)&config);
}

int main(void) {
	struct telephony_access a, mine = {"wap.example", "me", "secret"};
	struct telephony_networks now;
	struct telephony_network n;

	strcpy(config, "/tmp/fw89-network-XXXXXX");
	close(mkstemp(config));
	write_config("auto", "internet");
	telephony_network_start(config);
	assert(telephony_access_get(&a) == 0 && !strcmp(a.name, "internet") && !a.user[0] && !own_used);

	assert(telephony_access_set(&mine) == 0 && own_used && !strcmp(used.password, "secret"));
	assert(telephony_access_get(&a) == 1 && !strcmp(a.name, "wap.example") && !strcmp(a.user, "me"));
	strcpy(a.name, "not a name");
	assert(telephony_access_set(&a) == -EINVAL && !strcmp(kept.name, "wap.example"));
	/* Not kept: the stack goes on with what was there. */
	keep_ret = -EIO;
	assert(telephony_access_set(NULL) == -EIO && own_used && have_kept);
	keep_ret = 0;
	own_used = false;
	telephony_network_start(config);
	assert(own_used && !strcmp(used.name, "wap.example"));
	assert(telephony_access_set(NULL) == 0 && !own_used && telephony_access_get(&a) == 0);

	/* The file changes with the mode, not while a search is on. */
	tell(L23_NETWORK_SEARCHING, false);
	tell(L23_NETWORK_LIST, false);
	assert(events == 2 && !writes);
	telephony_network_publish(NULL);
	assert(events == 2);
	tell(L23_NETWORK_CHOSEN, true);
	assert(writes == 1);
	kept_manual = false;
	telephony_network_start(config);
	assert(kept_manual);
	tell(L23_NETWORK_REFUSED, false);
	assert(writes == 2);
	telephony_network_start(config);
	assert(!kept_manual);

	choice.last = (struct l23_network){.mcc = 262, .name = "Net"};
	telephony_networks(&now);
	assert(now.state == TELEPHONY_NETWORK_REFUSED && now.last.mcc == 262 && !strcmp(now.last.name, "Net"));
	assert(!telephony_network_get(0, &n) && n.three_digits && telephony_network_get(1, &n) == -ENOENT);
	assert(!telephony_network_choose(&n) && !telephony_network_search());
	up = false;
	assert(telephony_network_search() == -ENETDOWN && telephony_network_automatic() == -ENETDOWN);
	unlink(config);
	return 0;
}
