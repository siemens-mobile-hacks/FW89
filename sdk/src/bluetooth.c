/* SPDX-License-Identifier: MIT */
#include <fw89/bluetooth.h>
#include <errno.h>
#include <string.h>

#ifdef FW89_SDK_BLUETOOTH
#include <bluetooth/service.h>
#endif

bool fw89_bluetooth_supported(void) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_supported();
#else
	return false;
#endif
}

void fw89_bluetooth_status(struct fw89_bluetooth_status *out) {
	if (!out)
		return;
#ifdef FW89_SDK_BLUETOOTH
	struct bluetooth_status current;
	bluetooth_status(&current);
	_Static_assert(sizeof(*out) == sizeof(current), "Bluetooth status layout");
	_Static_assert((int)FW89_BT_ERROR == (int)BT_ERROR, "Bluetooth states");
	_Static_assert((int)FW89_BT_LINK_ERROR == (int)BT_LINK_ERROR, "Bluetooth link states");
	memcpy(out, &current, sizeof(*out));
#else
	*out = (struct fw89_bluetooth_status){0};
#endif
}

int fw89_bluetooth_enable(bool on) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_enable(on);
#else
	(void)on;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_discover(void) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_discover();
#else
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_connect(const char *address, const char *pin) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_connect(address, pin);
#else
	(void)address;
	(void)pin;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_disconnect(void) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_disconnect();
#else
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_ssh(const char *password) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_ssh(password);
#else
	(void)password;
	return -ENOTSUP;
#endif
}
