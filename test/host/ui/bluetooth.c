/* SPDX-License-Identifier: MIT */
/* EL71 Settings walkthrough. Requests complete on the UI test clock. */
#include <stdlib.h>
#include <string.h>

#include <fw89/bluetooth.h>
#include <fw89/timer.h>

static struct fw89_bluetooth_status radio;
static uint32_t started;
static unsigned starts, searches;

bool __wrap_fw89_bluetooth_supported(void) {
	return getenv("FW89_TEST_BT") != NULL;
}

void __wrap_fw89_bluetooth_status(struct fw89_bluetooth_status *out) {
	if (fw89_ms() - started >= 1000) {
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
