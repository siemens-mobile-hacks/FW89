/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/bluetooth.h>

enum fw89_bt_state {
	FW89_BT_OFF,
	FW89_BT_STARTING,
	FW89_BT_READY,
	FW89_BT_SCANNING,
	FW89_BT_STOPPING,
	FW89_BT_ERROR,
};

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

struct fw89_bluetooth_radio_status {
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

#define FW89_STRUCT_V_BLUETOOTH_DETAILS 1
struct fw89_bluetooth_details {
	unsigned session, mode;
	union {
		unsigned seconds;       /* Listening countdown */
		unsigned get_percent;   /* Connected file server, 0 when idle */
		unsigned kbps;          /* Connected audio, 0 when unknown */
	};
	unsigned rate;
	bool aac;
	char name[64], peer_ip[16], gateway[16];
};

#ifdef __cplusplus
extern "C" {
#endif

void fw89_bluetooth_get_radio_status(struct fw89_bluetooth_radio_status *out);

int fw89_bluetooth_set_enabled(bool on);

int fw89_bluetooth_bond(const char *address, bool remove);

/* Zero reads the active controller UART baud (0 while inactive).
 * An idle radio accepts a session-only trial at 115200, plus 230400 or
 * 460800 on BlueMoon or 921600..3250000 on BRF6150.
 * A successful request returns 0. Read back the rate after READY. */
int fw89_bluetooth_speed(unsigned baud);

/* Return the number of saved addresses copied, each 18 bytes including NUL.
 * capacity is the total buffer size in bytes. */
unsigned fw89_bluetooth_bonds(char *out, unsigned capacity);

int fw89_bluetooth_connect(const char *address, const char *pin);

/* session identifies the service to replace, zero only starts when idle.
 * PUSH requires a path and returns a transfer ID. Other modes return zero. */
void fw89_bluetooth_details(struct fw89_bluetooth_details *out);

unsigned fw89_bluetooth_devices(struct fw89_bt_device *out, unsigned capacity);

int fw89_bluetooth_discover(void);

int fw89_bluetooth_find_profiles(const char *address);

/* NULL leaves the name unchanged, "" restores the default. Visibility
 * -1 reads, 0 hides discovery, 1 enables it. Returns visibility or errno. */
int fw89_bluetooth_local(char name[64], const char *set, int visible);

/* -1 reads the selected mode. A selectable mode (including SPEAKER) saves
 * it without connecting. Returns the mode, PAIR_ONLY if unset, or -errno. */
int fw89_bluetooth_mode(const char *address, int mode);

/* Compatible codec mask in bits 0..1, preference in bits 2..3 (0 Auto,
 * 1 SBC, 2 AAC), Classic device category in bits 4..7. -1 reads.
 * Set 3 for SBC high, which reports as 1 in the mask (4 before SDK 0.89).
 * -2 reads the exact selected choice (0..3) on a saved device, -3 the
 * choices it takes, as a mask of 1 << choice (SDK 0.89). */
int fw89_bluetooth_options(const char *address, int codec);

/* Pass -1 to read, 0 to disable or 1 to enable automatic reconnection.
 * Returns the switch state or negative errno. Optional masks use bit N for
 * profile N, including bit zero for Join network. */
int fw89_bluetooth_preferences(const char *address, int automatic_mode, unsigned *last, unsigned *used,
                           unsigned *reported, char *name, unsigned size);

/* Selected service for the current link, zero for Join network or no link. */
unsigned fw89_bluetooth_profile(void);

/* Send one file to a paired Object Push receiver. Returns a positive
 * transfer ID. Poll for acknowledged progress (0..100) or negative errno. */
int fw89_bluetooth_send(const char *address, const char *path);

int fw89_bluetooth_share(const char *address, const char *pin, unsigned mode);

/* Compatibility slot. NULL stops SSH. Use the controls below to start it. */
int fw89_bluetooth_ssh(const char *password);

int fw89_bluetooth_start(const char *address, unsigned mode, const char *path, unsigned session);

int fw89_bluetooth_transfer(unsigned id, bool cancel);

/* 0, or a negative errno: -ENOTCONN when it takes no keys. */
int fw89_sender_key(int key);

#ifdef __cplusplus
}
#endif
