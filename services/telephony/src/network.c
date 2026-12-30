/* SPDX-License-Identifier: MIT */
/*
 * The access point and the user's choice of a network (telephony/network.h) on SieGSM's
 * osmo_l23_apn.h and osmo_l23_network.h.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <telephony/network.h>
#include <siegsm/l23/osmo_l23_apn.h>
#include <siegsm/l23/osmo_l23_network.h>

#include "config.h"
#include "network.h"
#include "status.h"

static const char automatic_line[] = "\n network-selection-mode auto\n",
                  manual_line[] = "\n network-selection-mode manual\n";

static char default_name[TELEPHONY_ACCESS_NAME];
static const char *config_path;
static bool kept_manual;
static atomic_bool changed;

static int use(const struct telephony_access *a) {
	struct l23_apn apn;

	_Static_assert(sizeof(apn) == sizeof(*a) && L23_APN_NAME == TELEPHONY_ACCESS_NAME, "access point");
	if (!a)
		return osmo_l23_apn_set(NULL);
	memcpy(&apn, a, sizeof(apn));
	return osmo_l23_apn_set(&apn);
}

int telephony_access_get(struct telephony_access *out) {
	int own = telephony_access_kept(out);

	if (!own) {
		memset(out, 0, sizeof(*out));
		strcpy(out->name, default_name);
	}
	return own;
}

int telephony_access_set(const struct telephony_access *a) {
	struct telephony_access before;
	bool had = telephony_access_kept(&before) == 1;
	int ret = use(a);

	if (ret == 0 && (ret = telephony_access_keep(a)) < 0)
		(void)use(had ? &before : NULL);
	printf("telephony: access point %s %d\n", a ? "set" : "default", ret);
	fflush(stdout);
	return ret;
}

static void on_change(void) {
	atomic_store(&changed, true);
	telephony_status_wake();
}

static void read_config(const char *path) {
	char text[2048];
	int fd = open(path, O_RDONLY);
	ssize_t n = fd < 0 ? -1 : read(fd, text, sizeof(text) - 1);

	if (fd >= 0)
		close(fd);
	if (n <= 0)
		return;
	text[n] = '\0';
	kept_manual = strstr(text, manual_line) != NULL;
	const char *apn = strstr(text, "\n apn ");
	if (apn)
		snprintf(default_name, sizeof(default_name), "%.*s", (int)strcspn(apn + 6, "\r\n"), apn + 6);
}

void telephony_network_start(const char *config) {
	struct telephony_access own;

	config_path = config;
	read_config(config);
	if (telephony_access_kept(&own) == 1 && use(&own) != 0)
		printf("telephony: the kept access point is not usable\n");
	osmo_l23_network_callback(on_change);
}

void telephony_network_publish(struct bus *bus) {
	static const char *const names[] = {"idle", "searching", "list", "trying", "chosen",
	        "none found", "not found", "refused", "busy", "no sim"};
	struct telephony_networks now;

	if (!atomic_exchange(&changed, false))
		return;
	telephony_networks(&now);
	printf("telephony: network choice %s, %s, %u found\n", now.manual ? "manual" : "automatic",
	       now.state < sizeof(names) / sizeof(names[0]) ? names[now.state] : "?", now.found);
	if (now.manual != kept_manual) {
		int ret = telephony_config_line(config_path, now.manual ? automatic_line : manual_line,
		        now.manual ? manual_line : automatic_line);

		kept_manual = now.manual;
		if (ret != 0)
			printf("telephony: network choice not kept %d\n", ret);
	}
	if (bus)
		bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_NETWORK, NULL, 0);
}

int telephony_network_search(void) {
	return telephony_status_up() ? osmo_l23_network_search() : -ENETDOWN;
}

int telephony_network_choose(const struct telephony_network *n) {
	return telephony_status_up() ? osmo_l23_network_choose(n->mcc, n->mnc, n->three_digits) : -ENETDOWN;
}

int telephony_network_automatic(void) {
	return telephony_status_up() ? osmo_l23_network_automatic() : -ENETDOWN;
}

int telephony_network_cancel(void) {
	return telephony_status_up() ? osmo_l23_network_cancel() : -ENETDOWN;
}

_Static_assert(sizeof(struct telephony_network) == sizeof(struct l23_network) &&
               offsetof(struct telephony_network, name) == offsetof(struct l23_network, name) &&
               offsetof(struct telephony_network, signal) == offsetof(struct l23_network, signal),
               "struct telephony_network mirrors struct l23_network");
_Static_assert((int)TELEPHONY_NETWORK_NO_SIM == (int)L23_NETWORK_NO_SIM &&
               (int)TELEPHONY_NETWORK_CHOSEN == (int)L23_NETWORK_CHOSEN,
               "enum telephony_network_state mirrors enum l23_network_state");

void telephony_networks(struct telephony_networks *out) {
	struct l23_network_choice now;

	osmo_l23_network_choice(&now);
	*out = (struct telephony_networks){.state = now.state, .manual = now.manual, .found = now.found};
	memcpy(&out->last, &now.last, sizeof(out->last));
}

int telephony_network_get(unsigned index, struct telephony_network *out) {
	struct l23_network n;
	int ret = osmo_l23_network_get(index, &n);

	if (ret == 0)
		memcpy(out, &n, sizeof(*out));
	return ret;
}
