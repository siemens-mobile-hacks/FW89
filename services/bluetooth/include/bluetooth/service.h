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

enum bt_profile {
	BT_JOIN, BT_BROWSE, BT_WRITE, BT_LOCAL, BT_REVERSE, BT_GAMEPAD, BT_AUDIO, BT_HEADPHONES
};

enum bt_ssh_action {
	BT_SSH_STOP, BT_SSH_START, BT_SSH_SHOW, BT_SSH_GENERATE, BT_SSH_TOGGLE_PASSWORD, BT_SSH_KEYS_ONLY
};

enum bt_link {
	BT_DISCONNECTED,
	BT_CONNECTING,
	BT_PAIRING,
	BT_CONFIGURING,
	BT_CONNECTED,
	BT_DISCONNECTING,
	BT_LINK_ERROR,
	BT_LISTENING,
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
int bluetooth_benchmark(unsigned baud);
int bluetooth_discover(void);
int bluetooth_stop_search(void);
#define BT_DEVICES 32
unsigned bluetooth_devices(void *out, unsigned capacity);
unsigned bluetooth_profile(void);

/* System UI only. A reply is valid for just one incoming connection. */
#define BT_PAIR_ONLY 8
unsigned bluetooth_offer(char address[18], bool *paired, bool *enabled);
int bluetooth_answer(unsigned id, unsigned mode, const char *pin);
int bluetooth_connect(const char *address, const char *pin);
int bluetooth_share(const char *address, const char *pin, unsigned mode);
int bluetooth_disconnect(void);
void bluetooth_restore(void);
void bluetooth_shutdown(void);

/* NULL stops the server. */
int bluetooth_ssh(const char *password);
int bluetooth_ssh_control(unsigned action, char out[20]);
int bluetooth_bond(const char *address, bool remove);
int bluetooth_gamepad(int x, int y, unsigned buttons);
/* Return the number of saved addresses copied, each 18 bytes including NUL.
 * capacity is the total buffer size in bytes. */
unsigned bluetooth_bonds(char *out, unsigned capacity);
