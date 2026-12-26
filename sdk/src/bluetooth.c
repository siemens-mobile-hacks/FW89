/* SPDX-License-Identifier: MIT */
#include <fw89/bluetooth.h>
#include <errno.h>
#include <string.h>

#ifdef FW89_SDK_BLUETOOTH
#include <audiod/headset.h>
#include <bluetooth/service.h>

_Static_assert((int)FW89_BT_HEADPHONES == (int)BT_HEADPHONES, "Bluetooth profiles");
_Static_assert((int)FW89_SSH_KEYS_ONLY == (int)BT_SSH_KEYS_ONLY, "SSH actions");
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

int fw89_bluetooth_search(void) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_search();
#else
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_stop_search(void) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_stop_search();
#else
	return -ENOTSUP;
#endif
}

unsigned fw89_bluetooth_devices(struct fw89_bt_device *out, unsigned capacity) {
#ifdef FW89_SDK_BLUETOOTH
	_Static_assert(sizeof(*out) == sizeof(struct bt_device) && FW89_BT_DEVICES == BT_DEVICES,
	        "Bluetooth results layout");
	return bluetooth_devices(out, capacity);
#else
	(void)out;
	(void)capacity;
	return 0;
#endif
}

unsigned fw89_bluetooth_profile(void) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_profile();
#else
	return 0;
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
	audiod_headset_asked(NULL, 0);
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

int fw89_bluetooth_share(const char *address, const char *pin, unsigned mode) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_share(address, pin, mode);
#else
	(void)address;
	(void)pin;
	(void)mode;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_ssh_control(unsigned action, char out[20]) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_ssh_control(action, out);
#else
	(void)action;
	(void)out;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_bond(const char *address, bool remove) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_bond(address, remove);
#else
	(void)address;
	(void)remove;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_gamepad(int x, int y, unsigned buttons) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_gamepad(x, y, buttons);
#else
	(void)x;
	(void)y;
	(void)buttons;
	return -ENOTSUP;
#endif
}

unsigned fw89_bluetooth_bonds(char *out, unsigned capacity) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_bonds(out, capacity);
#else
	(void)out;
	(void)capacity;
	return 0;
#endif
}

int fw89_bluetooth_preferences(const char *address, int automatic_mode, unsigned *last, unsigned *used,
                               unsigned *reported, char *name, unsigned size) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_preferences(address, automatic_mode, last, used, reported, name, size);
#else
	(void)address;
	(void)automatic_mode;
	(void)last;
	(void)used;
	(void)reported;
	(void)name;
	(void)size;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_find_profiles(const char *address) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_find_profiles(address);
#else
	(void)address;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_send(const char *address, const char *path) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_send(address, path);
#else
	(void)address;
	(void)path;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_transfer(unsigned id, bool cancel) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_transfer(id, cancel);
#else
	(void)id;
	(void)cancel;
	return -ENOTSUP;
#endif
}

void fw89_bluetooth_details(struct fw89_bluetooth_details *out) {
	if (!out)
		return;
#ifdef FW89_SDK_BLUETOOTH
	struct bluetooth_details current;
	_Static_assert(sizeof(current) == sizeof(*out), "Bluetooth details layout");
	bluetooth_details(&current);
	memcpy(out, &current, sizeof(current));
#else
	*out = (struct fw89_bluetooth_details){0};
#endif
}

int fw89_bluetooth_start(const char *address, unsigned mode, const char *path, unsigned session) {
#ifdef FW89_SDK_BLUETOOTH
	/* The music waits for a headset that is connected again for another codec. */
	audiod_headset_asked(address, mode == FW89_BT_HEADPHONES ? session : 0);
	return bluetooth_start(address, mode, path, session);
#else
	(void)address;
	(void)mode;
	(void)path;
	(void)session;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_local(char name[64], const char *set, int visible) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_local(name, set, visible);
#else
	(void)name;
	(void)set;
	(void)visible;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_options(const char *address, int codec) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_options(address, codec);
#else
	(void)address;
	(void)codec;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_mode(const char *address, int mode) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_mode(address, mode);
#else
	(void)address;
	(void)mode;
	return -ENOTSUP;
#endif
}

int fw89_bluetooth_speed(unsigned baud) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_speed(baud);
#else
	(void)baud;
	return -ENOTSUP;
#endif
}
