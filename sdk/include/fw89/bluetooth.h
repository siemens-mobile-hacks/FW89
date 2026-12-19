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
int fw89_bluetooth_connect(const char *address, const char *pin);
int fw89_bluetooth_disconnect(void);

/* Supply 12 to 16 digits. The SSH password is Fw! followed by the digits. NULL stops it. */
int fw89_bluetooth_ssh(const char *password);
