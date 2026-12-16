/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

enum bt_state {
	BT_OFF,
	BT_STARTING,
	BT_READY,
	BT_SCANNING,
	BT_STOPPING,
	BT_ERROR,
};

struct bt_device {
	char address[18];
	char name[64];
};

enum bt_link {
	BT_DISCONNECTED,
	BT_CONNECTING,
	BT_PAIRING,
	BT_CONFIGURING,
	BT_CONNECTED,
	BT_DISCONNECTING,
	BT_LINK_ERROR,
};

struct bluetooth_status {
	enum bt_state state;
	char address[18];
	int error;
	unsigned count;
	struct bt_device devices[8];
	enum bt_link link;
	char peer[18];
	int link_error;
	char ip[16];
	bool ssh;
};

bool bluetooth_supported(void);
void bluetooth_status(struct bluetooth_status *out);
int bluetooth_enable(bool on);
int bluetooth_discover(void);
int bluetooth_connect(const char *address, const char *pin);
int bluetooth_disconnect(void);
void bluetooth_restore(void);
void bluetooth_shutdown(void);

/* NULL stops the server. */
int bluetooth_ssh(const char *password);
