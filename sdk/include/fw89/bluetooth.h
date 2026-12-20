/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

enum fw89_bt_state {
	FW89_BT_OFF,
	FW89_BT_STARTING,
	FW89_BT_READY,
	FW89_BT_SCANNING,
	FW89_BT_STOPPING,
	FW89_BT_ERROR,
};

#define FW89_STRUCT_V_BT_DEVICE 1
struct fw89_bt_device {
	char address[18];
	char name[64];
};

enum fw89_bt_link {
	FW89_BT_DISCONNECTED,
	FW89_BT_CONNECTING,
	FW89_BT_PAIRING,
	FW89_BT_CONFIGURING,
	FW89_BT_CONNECTED,
	FW89_BT_DISCONNECTING,
	FW89_BT_LINK_ERROR,
	FW89_BT_LISTENING,
};

#define FW89_STRUCT_V_BLUETOOTH_STATUS 1
struct fw89_bluetooth_status {
	enum fw89_bt_state state;
	char address[18];
	int error;
	unsigned count;
	struct fw89_bt_device devices[8];
	enum fw89_bt_link link;
	char peer[18];
	int link_error;
	char ip[16];
	bool ssh;
};

/* All requests are asynchronous. A negative errno means the request was rejected. */
bool fw89_bluetooth_supported(void);
void fw89_bluetooth_status(struct fw89_bluetooth_status *out);
int fw89_bluetooth_enable(bool on);
int fw89_bluetooth_discover(void);
int fw89_bluetooth_stop_search(void);
/* Newest scan first. The original status keeps its eight-device ABI. */
#define FW89_BT_DEVICES 32
unsigned fw89_bluetooth_devices(struct fw89_bt_device *out, unsigned capacity);
/* Selected service for the current link, zero for Join network or no link. */
unsigned fw89_bluetooth_profile(void);
int fw89_bluetooth_connect(const char *address, const char *pin);
/* Authorize a device for five minutes, or initiate an outgoing headset connection. */
enum fw89_bt_share {
	FW89_BT_BROWSE = 1, FW89_BT_WRITE, FW89_BT_LOCAL, FW89_BT_REVERSE, FW89_BT_GAMEPAD, FW89_BT_AUDIO,
	FW89_BT_HEADPHONES
};
int fw89_bluetooth_share(const char *address, const char *pin, unsigned mode);
int fw89_bluetooth_disconnect(void);

/* Compatibility slot. NULL stops SSH. Use the controls below to start it. */
int fw89_bluetooth_ssh(const char *password);

enum fw89_ssh_action {
	FW89_SSH_STOP, FW89_SSH_START, FW89_SSH_SHOW, FW89_SSH_GENERATE,
	FW89_SSH_TOGGLE_PASSWORD, FW89_SSH_KEYS_ONLY
};
int fw89_bluetooth_ssh_control(unsigned action, char out[20]);
int fw89_bluetooth_bond(const char *address, bool remove);
int fw89_bluetooth_gamepad(int x, int y, unsigned buttons);
/* Return the number of saved addresses copied, each 18 bytes including NUL.
 * capacity is the total buffer size in bytes. */
unsigned fw89_bluetooth_bonds(char *out, unsigned capacity);
