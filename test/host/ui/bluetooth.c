/* SPDX-License-Identifier: MIT */
/* Settings walkthroughs. Requests complete on the UI test clock. */
#include <fw89/system/bluetooth.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/bluetooth.h>
#include <fw89/timer.h>
#include <bluetooth/service.h>

static struct fw89_bluetooth_radio_status radio;
static uint32_t started;
static unsigned starts, searches, attempts;
static bool pin_pending;
static bool bonded;
static unsigned requested;

static unsigned offer = 1;
static const char peer[] = "02:00:00:00:00:02";
static bool automatic = true;

/* bluetooth-names.walk: a paired device with a long name, which the phone waits for. */
static bool long_names(void) {
	const char *paired = getenv("FW89_TEST_PAIRED");
	return paired && !strcmp(paired, "names");
}

static const char *paired_name(void) {
	return long_names() ? "Ноутбук Александры в гостиной" : "FW89-peer";
}

bool bluetooth_paired_event(char address[18]) {
	(void)address;
	return false;
}

int bluetooth_preferences(const char *address, int change, unsigned *last, unsigned *used,
                          unsigned *reported, char *name, unsigned size) {
	return fw89_bluetooth_preferences(address, change, last, used, reported, name, size);
}

unsigned bluetooth_offer(char address[18], bool *paired, bool *enabled) {
	bool incoming = getenv("FW89_TEST_OFFER") != NULL;
	*enabled = incoming || radio.state == FW89_BT_READY;
	if (incoming ? offer > 4 : !pin_pending)
		return 0;
	strcpy(address, peer);
	*paired = offer == 4;
	return offer;
}

bool bluetooth_needs_pin(unsigned id) {
	return id == offer && (pin_pending || id == 3);
}

int bluetooth_generate_pin(char pin[17]) {
	strcpy(pin, "012345");
	return 0;
}

void __wrap_fw89_bluetooth_details(struct fw89_bluetooth_details *out) {
	*out = (struct fw89_bluetooth_details){0};
	if (radio.link == FW89_BT_DISCONNECTED || radio.link == FW89_BT_LINK_ERROR)
		return;
	out->session = attempts;
	if (getenv("FW89_TEST_PAIRED")) {
		strcpy(out->name, paired_name());
		out->mode = FW89_BT_HEADPHONES;
		if (radio.link == FW89_BT_LISTENING)
			out->seconds = 300 - (fw89_uptime_ms() - started) / 1000;
		if (radio.link == FW89_BT_CONNECTED) {
			out->rate = 44100;
			out->kbps = 295;
		}
	} else {
		strcpy(out->name, radio.devices[0].name);
		if (radio.link == FW89_BT_CONNECTED)
			strcpy(out->gateway, "192.0.2.1");
	}
}

void bluetooth_details(struct bluetooth_details *out) {
	struct fw89_bluetooth_details d;
	__wrap_fw89_bluetooth_details(&d);
	*out = (struct bluetooth_details){0};
	strcpy(out->name, d.name);
}

int bluetooth_answer(unsigned id, unsigned mode, const char *pin) {
	if (id != offer)
		abort();
	if (pin_pending) {
		if ((attempts == 1 && pin) || (attempts == 2 && (!pin || strcmp(pin, "0123"))) ||
		    (attempts == 3 && (!pin || strcmp(pin, "0123456789012345"))))
			abort();
		pin_pending = false;
		if (!pin)
			radio.link = FW89_BT_DISCONNECTED;
		started = fw89_uptime_ms();
	} else if ((id == 1 && pin) || (id == 2 && (mode != BT_PAIR_ONLY || !pin || *pin)) ||
	           (id == 3 && (mode != BT_PAIR_ONLY || !pin || strcmp(pin, "0123"))) ||
	           (id == 4 && (mode != BT_WRITE || !pin || *pin)))
		abort();
	offer++;
	return 0;
}

/* The phone's own name, once a walk has given it one. */
int __wrap_fw89_bluetooth_local(char name[64], const char *set, int visible);
int __wrap_fw89_bluetooth_local(char name[64], const char *set, int visible) {
	static char own[64];
	(void)visible;
	if (set)
		snprintf(own, sizeof(own), "%s", set);
	if (name && own[0])
		strcpy(name, own);
	return set ? 0 : -ENOTSUP;
}

unsigned __wrap_fw89_bluetooth_devices(struct fw89_bt_device *out, unsigned capacity) {
	unsigned n = radio.count < capacity ? radio.count : capacity;
	memcpy(out, radio.devices, n * sizeof(*out));
	return n;
}

bool __wrap_fw89_bluetooth_is_supported(void) {
	return getenv("FW89_TEST_BT") != NULL;
}

static unsigned ssh_starts, ssh_stops;
static uint32_t ssh_stopped;

void __wrap_fw89_bluetooth_get_radio_status(struct fw89_bluetooth_radio_status *out) {
	if (getenv("FW89_TEST_PAIRED"))
		radio.state = FW89_BT_READY;
	if (ssh_stopped && fw89_uptime_ms() - ssh_stopped >= 1000) {
		radio.ssh = false;
		ssh_stopped = 0;
	}
	uint32_t elapsed = fw89_uptime_ms() - started;
	if (radio.link == FW89_BT_LISTENING && elapsed >= 20000) {
		radio.link = FW89_BT_LINK_ERROR;
		radio.link_error = -EBUSY;
	}
	if (radio.link == FW89_BT_CONNECTING && elapsed >= 1000) {
		radio.link = FW89_BT_PAIRING;
		pin_pending = !getenv("FW89_TEST_PAIRED");
	}
	if (radio.link == FW89_BT_PAIRING && !pin_pending && elapsed >= 1000) {
		if (attempts == 2) {
			radio.link = FW89_BT_LINK_ERROR;
			radio.link_error = -EACCES;
		} else {
			radio.link = FW89_BT_CONFIGURING;
		}
	}
	if (radio.link == FW89_BT_CONFIGURING && elapsed >= (requested == FW89_BT_PAIR_ONLY ? 3000 : 2000)) {
		if (requested == FW89_BT_PAIR_ONLY) {
			bonded = true;
			radio.link = FW89_BT_DISCONNECTED;
		} else
			radio.link = FW89_BT_CONNECTED;
		if (!getenv("FW89_TEST_PAIRED") && radio.link == FW89_BT_CONNECTED)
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
			radio = (struct fw89_bluetooth_radio_status){0};
		}
	}
	*out = radio;
}

int __wrap_fw89_bluetooth_set_enabled(bool on) {
	if (on) {
		if (radio.state != FW89_BT_OFF && radio.state != FW89_BT_ERROR)
			abort();
		starts++;
		radio.state = FW89_BT_STARTING;
	} else {
		if (radio.state != FW89_BT_SCANNING && radio.state != FW89_BT_READY)
			abort();
		radio.state = FW89_BT_STOPPING;
	}
	started = fw89_uptime_ms();
	return 0;
}

int __wrap_fw89_bluetooth_stop_search(void) {
	if (radio.state == FW89_BT_READY)
		return 0;
	if (radio.state != FW89_BT_SCANNING)
		abort();
	radio.state = FW89_BT_READY;
	return 0;
}

int __wrap_fw89_bluetooth_start_search(void) {
	if (radio.state != FW89_BT_READY)
		abort();
	searches++;
	radio.state = FW89_BT_SCANNING;
	radio.count = 0;
	started = fw89_uptime_ms();
	return 0;
}

int __wrap_fw89_bluetooth_bond(const char *address, bool remove) {
	if (remove || strcmp(address, peer))
		abort();
	return bonded;
}

static unsigned codec_choice;

int __wrap_fw89_bluetooth_options(const char *address, int codec) {
	if (!getenv("FW89_TEST_PAIRED") || strcmp(address, peer))
		return -ENOENT;
	if (codec == -2)
		return codec_choice;
	if (codec == -3)
		return 0xf;
	if (codec >= 0) {
		if (codec > 3)
			abort();
		codec_choice = codec;
	}
	return (4 << 4) | 3 | ((codec_choice > 2 ? 1 : codec_choice) << 2);
}

int __wrap_fw89_bluetooth_mode(const char *address, int mode) {
	(void)address;
	if (mode != -1)
		abort();
	return bonded ? FW89_BT_JOIN : FW89_BT_HEADPHONES;
}

int __wrap_fw89_bluetooth_start(const char *address, unsigned mode, const char *path, unsigned session) {
	bool paired = getenv("FW89_TEST_PAIRED") != NULL;
	if (radio.state != FW89_BT_READY || strcmp(address, peer) || session || path ||
	    (long_names() ? false :
	     paired ? mode != FW89_BT_HEADPHONES || automatic || codec_choice != 3 :
	              mode != (bonded ? FW89_BT_JOIN : FW89_BT_PAIR_ONLY)))
		abort();
	requested = mode;
	attempts++;
	strcpy(radio.peer, address);
	radio.link_error = 0;
	radio.link = long_names() ? FW89_BT_LISTENING : bonded ? FW89_BT_CONFIGURING : FW89_BT_CONNECTING;
	started = fw89_uptime_ms();
	return 0;
}

int __wrap_fw89_bluetooth_disconnect(void) {
	if (radio.link != FW89_BT_CONNECTED)
		abort();
	radio.link = FW89_BT_DISCONNECTING;
	started = fw89_uptime_ms();
	return 0;
}

int __wrap_fw89_bluetooth_ssh_control(unsigned action, char out[20]) {
	static bool keys_only;
	if (action == FW89_SSH_FAILED && radio.link != FW89_BT_CONNECTED)
		return -ENOTCONN;
	if (radio.link != FW89_BT_CONNECTED)
		abort();
	switch (action) {
	case FW89_SSH_START:
		if (radio.ssh)
			abort();
		radio.ssh = true;
		if (++ssh_starts >= 4) /* its port is taken, and then the store ends it */
			ssh_stopped = fw89_uptime_ms();
		break;
	case FW89_SSH_STOP: /* on a worker. The second time it waits for a shell's command */
		if (!radio.ssh)
			abort();
		for (uint32_t from = fw89_uptime_ms(), tries = 0; fw89_uptime_ms() - from < 500; usleep(1000))
			if (++tries > 10000) /* the UI waits for it */
				abort();
		if (++ssh_stops == 2) {
			ssh_stopped = fw89_uptime_ms();
			return -EBUSY;
		}
		radio.ssh = false;
		break;
	case FW89_SSH_SHOW: strcpy(out, "Fw!7ABCDEFGH2345678"); break;
	case FW89_SSH_TOGGLE_PASSWORD: keys_only = !keys_only; break;
	case FW89_SSH_KEYS_ONLY: return keys_only;
	case FW89_SSH_FAILED: return ssh_starts == 4;
	}
	return 0;
}

unsigned __wrap_fw89_bluetooth_bonds(char *out, unsigned size) {
	if (!getenv("FW89_TEST_PAIRED") || size < sizeof(peer))
		return 0;
	if (radio.link == FW89_BT_DISCONNECTED || size < 2 * sizeof(peer)) {
		memcpy(out, peer, sizeof(peer));
		return 1;
	}
	/* While connected, another device was saved before this one. */
	memcpy(out, "02:00:00:00:00:09", sizeof(peer));
	memcpy(out + sizeof(peer), peer, sizeof(peer));
	return 2;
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
	if (name)
		snprintf(name, size, "%s", paired_name());
	return automatic;
}
