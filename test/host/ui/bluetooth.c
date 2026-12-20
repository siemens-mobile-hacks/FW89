/* SPDX-License-Identifier: MIT */
/* EL71 Settings walkthrough. Requests complete on the UI test clock. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/bluetooth.h>
#include <fw89/timer.h>
#include <bluetooth/service.h>

static struct fw89_bluetooth_status radio;
static uint32_t started;
static unsigned starts, searches, attempts;

static unsigned offer = 1;
static const char peer[] = "02:00:00:00:00:02";
static bool automatic = true;

unsigned bluetooth_offer(char address[18], bool *paired, bool *enabled) {
	*enabled = getenv("FW89_TEST_OFFER") != NULL;
	if (!*enabled || offer > 3)
		return 0;
	strcpy(address, "02:00:00:00:00:02");
	*paired = offer == 3;
	return offer;
}

int bluetooth_answer(unsigned id, unsigned mode, const char *pin) {
	if (id != offer || (id == 1 && pin) ||
	    (id == 2 && (mode != BT_PAIR_ONLY || !pin || strcmp(pin, "0123"))) ||
	    (id == 3 && (mode != BT_BROWSE || !pin || *pin)))
		abort();
	offer++;
	return 0;
}

unsigned __wrap_fw89_bluetooth_devices(struct fw89_bt_device *out, unsigned capacity) {
	unsigned n = radio.count < capacity ? radio.count : capacity;
	memcpy(out, radio.devices, n * sizeof(*out));
	return n;
}

bool __wrap_fw89_bluetooth_supported(void) {
	return getenv("FW89_TEST_BT") != NULL;
}

void __wrap_fw89_bluetooth_status(struct fw89_bluetooth_status *out) {
	if (getenv("FW89_TEST_PAIRED"))
		radio.state = FW89_BT_READY;
	uint32_t elapsed = fw89_ms() - started;
	if (radio.link == FW89_BT_CONNECTING && elapsed >= 1000)
		radio.link = FW89_BT_PAIRING;
	if (radio.link == FW89_BT_PAIRING && elapsed >= 2000) {
		if (attempts == 1) {
			radio.link = FW89_BT_LINK_ERROR;
			radio.link_error = -EACCES;
		} else {
			radio.link = FW89_BT_CONFIGURING;
		}
	}
	if (radio.link == FW89_BT_CONFIGURING && elapsed >= 3000) {
		radio.link = FW89_BT_CONNECTED;
		strcpy(radio.ip, "192.0.2.2");
	}
	if (radio.link == FW89_BT_DISCONNECTING && elapsed >= 1000) {
		radio.link = FW89_BT_DISCONNECTED;
		radio.ip[0] = radio.peer[0] = 0;
	}
	if (elapsed >= 1000) {
		if (radio.state == FW89_BT_STARTING) {
			radio.state = starts == 1 ? FW89_BT_ERROR : FW89_BT_READY;
			strcpy(radio.address, "02:00:00:00:00:01");
		} else if (radio.state == FW89_BT_SCANNING) {
			radio.state = FW89_BT_READY;
			if (searches == 2) {
				radio.count = 2;
				radio.devices[0] = (struct fw89_bt_device){"02:00:00:00:00:02", "Headphones"};
				radio.devices[1] = (struct fw89_bt_device){"02:00:00:00:00:03", ""};
			}
		} else if (radio.state == FW89_BT_STOPPING) {
			radio = (struct fw89_bluetooth_status){0};
		}
	}
	*out = radio;
}

int __wrap_fw89_bluetooth_enable(bool on) {
	if (on) {
		if (radio.state != FW89_BT_OFF && radio.state != FW89_BT_ERROR)
			abort();
		starts++;
		radio.state = FW89_BT_STARTING;
	} else {
		if (radio.state != FW89_BT_SCANNING)
			abort();
		radio.state = FW89_BT_STOPPING;
	}
	started = fw89_ms();
	return 0;
}

int __wrap_fw89_bluetooth_stop_search(void) {
	if (radio.state != FW89_BT_SCANNING)
		abort();
	radio.state = FW89_BT_READY;
	return 0;
}

int __wrap_fw89_bluetooth_discover(void) {
	if (radio.state != FW89_BT_READY)
		abort();
	searches++;
	radio.state = FW89_BT_SCANNING;
	radio.count = 0;
	started = fw89_ms();
	return 0;
}

int __wrap_fw89_bluetooth_connect(const char *address, const char *pin) {
	if (radio.state != FW89_BT_READY || strcmp(address, radio.devices[0].address) ||
	        strcmp(pin, attempts ? "0123456789012345" : "0123"))
		abort();
	attempts++;
	strcpy(radio.peer, address);
	radio.link_error = 0;
	radio.link = FW89_BT_CONNECTING;
	started = fw89_ms();
	return 0;
}

int __wrap_fw89_bluetooth_disconnect(void) {
	if (radio.link != FW89_BT_CONNECTED)
		abort();
	radio.link = FW89_BT_DISCONNECTING;
	started = fw89_ms();
	return 0;
}

int __wrap_fw89_bluetooth_ssh_control(unsigned action, char out[20]) {
	static bool keys_only;
	if (radio.link != FW89_BT_CONNECTED)
		abort();
	switch (action) {
	case FW89_SSH_START: radio.ssh = true; break;
	case FW89_SSH_STOP: radio.ssh = false; break;
	case FW89_SSH_SHOW: strcpy(out, "Fw!7ABCDEFGH2345678"); break;
	case FW89_SSH_TOGGLE_PASSWORD: keys_only = !keys_only; break;
	case FW89_SSH_KEYS_ONLY: return keys_only;
	}
	return 0;
}

unsigned __wrap_fw89_bluetooth_bonds(char *out, unsigned size) {
	if (!getenv("FW89_TEST_PAIRED") || size < sizeof(peer))
		return 0;
	memcpy(out, peer, sizeof(peer));
	return 1;
}

int __wrap_fw89_bluetooth_preferences(const char *address, int change, unsigned *last, unsigned *used,
                                     unsigned *reported, char *name, unsigned size) {
	if (!getenv("FW89_TEST_PAIRED") || strcmp(address, peer))
		return -ENOENT;
	if (change >= 0)
		automatic = change;
	if (last)
		*last = 0;
	if (used)
		*used = 1;
	if (reported)
		*reported = 1u << FW89_BT_HEADPHONES;
	if (name && size >= sizeof("FW89-peer"))
		strcpy(name, "FW89-peer");
	return automatic;
}

int __wrap_fw89_bluetooth_share(const char *address, const char *pin, unsigned mode) {
	if (strcmp(address, peer) || !pin || *pin || mode != FW89_BT_HEADPHONES || automatic)
		abort();
	strcpy(radio.peer, peer);
	radio.link = FW89_BT_CONNECTING;
	started = fw89_ms();
	return 0;
}
