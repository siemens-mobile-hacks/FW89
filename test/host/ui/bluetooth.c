/* SPDX-License-Identifier: MIT */
/* EL71 Settings walkthrough. Requests complete on the UI test clock. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/bluetooth.h>
#include <fw89/timer.h>

static struct fw89_bluetooth_status radio;
static uint32_t started;
static unsigned starts, searches, attempts;

bool __wrap_fw89_bluetooth_supported(void) {
	return getenv("FW89_TEST_BT") != NULL;
}

void __wrap_fw89_bluetooth_status(struct fw89_bluetooth_status *out) {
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
