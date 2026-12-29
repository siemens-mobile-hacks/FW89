/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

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
/* Repeat inquiry and retry missing names until stopped or connecting. */
int fw89_bluetooth_search(void);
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
	FW89_BT_HEADPHONES, FW89_BT_SPEAKER = 12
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

/* Additional reported capabilities outside the selectable profiles. */
#define FW89_BT_HAS_PUSH (1u << 8)
#define FW89_BT_NO_PUSH (1u << 9)

/* Pass -1 to read, 0 to disable or 1 to enable automatic reconnection.
 * Returns the switch state or negative errno. Optional masks use bit N for
 * profile N, including bit zero for Join network. */
int fw89_bluetooth_preferences(const char *address, int automatic_mode, unsigned *last, unsigned *used,
                           unsigned *reported, char *name, unsigned size);
int fw89_bluetooth_find_profiles(const char *address);

/* Send one file to a paired Object Push receiver. Returns a positive
 * transfer ID. Poll for acknowledged progress (0..100) or negative errno. */
int fw89_bluetooth_send(const char *address, const char *path);
int fw89_bluetooth_transfer(unsigned id, bool cancel);

#define FW89_BT_JOIN 0
#define FW89_BT_PAIR_ONLY 8
#define FW89_BT_PROFILES 9
#define FW89_BT_PUSH 10

/* 2 (0.66): seconds is get_percent while the file server is connected, 0 there before.
 * 3 (0.74): and kbps, what goes out now, while audio is connected. */
#define FW89_STRUCT_MIN_BLUETOOTH_DETAILS 1
#define FW89_STRUCT_V_BLUETOOTH_DETAILS 3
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

/* session identifies the service to replace, zero only starts when idle.
 * PUSH requires a path and returns a transfer ID. Other modes return zero. */
void fw89_bluetooth_details(struct fw89_bluetooth_details *out);
int fw89_bluetooth_start(const char *address, unsigned mode, const char *path, unsigned session);

/* NULL leaves the name unchanged, "" restores the default. Visibility
 * -1 reads, 0 hides discovery, 1 enables it. Returns visibility or errno. */
int fw89_bluetooth_local(char name[64], const char *set, int visible);
/* Compatible codec mask in bits 0..1, preference in bits 2..3 (0 Auto,
 * 1 SBC, 2 AAC), Classic device category in bits 4..7. -1 reads.
 * Set 3 for SBC high, which reports as 1 in the mask (4 before SDK 0.89).
 * -2 reads the exact selected choice (0..3) on a saved device, -3 the
 * choices it takes, as a mask of 1 << choice (SDK 0.89). */
int fw89_bluetooth_options(const char *address, int codec);

/* -1 reads the selected mode. A selectable mode (including SPEAKER) saves
 * it without connecting. Returns the mode, PAIR_ONLY if unset, or -errno. */
int fw89_bluetooth_mode(const char *address, int mode);

/* Zero reads the active controller UART baud (0 while inactive).
 * An idle radio accepts a session-only trial at 115200, plus 230400 or
 * 460800 on BlueMoon or 921600..3250000 on BRF6150.
 * A successful request returns 0. Read back the rate after READY. */
int fw89_bluetooth_speed(unsigned baud);

/* The phone that uses this one as its speaker (FW89_BT_SPEAKER), and its player (SDK 0.102).
 * FW89_EV_SENDER tells of every change; in between, the position goes on by itself. */
#define FW89_SENDER_TEXT     128
#define FW89_STRUCT_V_SENDER 1
struct fw89_sender {
	bool keys;    /* play, pause, next and previous are for it: it was the last to play, or nothing
	                 has played here since it connected */
	bool control; /* fw89_sender_key() reaches it */
	bool seek;    /* and it hasn't refused to seek */
	bool playing;
	bool timed;             /* position_ms is known */
	uint32_t number, count; /* the song's place in its list, 0 when unknown */
	uint32_t duration_ms;   /* 0 when unknown */
	uint32_t position_ms;
	char device[64]; /* its name, or its address */
	/* As it reported them, "" when unknown. */
	char title[FW89_SENDER_TEXT], artist[FW89_SENDER_TEXT], album[FW89_SENDER_TEXT];
	char genre[FW89_SENDER_TEXT];
};
/* 0, or -ENOTCONN while the phone is nobody's speaker. */
int fw89_sender_get(struct fw89_sender *out);

enum fw89_sender_key {
	FW89_SENDER_PLAY,
	FW89_SENDER_PAUSE,
	FW89_SENDER_NEXT,
	FW89_SENDER_PREV,
	/* A seek goes on until FW89_SENDER_SEEK_END. Call again at least every 2 s while the key is
	 * held. */
	FW89_SENDER_FORWARD,
	FW89_SENDER_REWIND,
	FW89_SENDER_SEEK_END
};
/* 0, or a negative errno: -ENOTCONN when it takes no keys. */
int fw89_sender_key(int key);
