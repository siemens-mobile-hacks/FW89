/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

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
	BT_JOIN, BT_BROWSE, BT_WRITE, BT_LOCAL, BT_REVERSE, BT_GAMEPAD, BT_AUDIO, BT_HEADPHONES, BT_SPEAKER = 12
};

enum bt_ssh_action {
	BT_SSH_STOP, BT_SSH_START, BT_SSH_SHOW, BT_SSH_GENERATE, BT_SSH_TOGGLE_PASSWORD, BT_SSH_KEYS_ONLY,
	BT_SSH_FAILED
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
/* Repeat inquiry and retry missing names until stopped or connecting. */
int bluetooth_search(void);
int bluetooth_stop_search(void);
#define BT_DEVICES 32
unsigned bluetooth_devices(void *out, unsigned capacity);
unsigned bluetooth_profile(void);

/* System UI only. A reply is valid for just one incoming connection. */
#define BT_PAIR_ONLY 8
unsigned bluetooth_offer(char address[18], bool *paired, bool *enabled);
/* CHANGED is called, on the worker's thread, when an offer (bluetooth_offer), a paired device
 * (bluetooth_paired_event) or a file (bluetooth_inbox) has come, a file has ended, and Bluetooth has
 * stopped. An offer that ends and the bytes of a file are not told. */
void bluetooth_set_listener(void (*changed)(void));
int bluetooth_answer(unsigned id, unsigned mode, const char *pin);
int bluetooth_connect(const char *address, const char *pin);
int bluetooth_share(const char *address, const char *pin, unsigned mode);
int bluetooth_disconnect(void);
void bluetooth_restore(void);
/* Pages the absent peers now, not at the end of their long back-off. Any thread. */
void bluetooth_screen_on(void);
void bluetooth_shutdown(void);

/* The apps store's library lookup (sdk/src/store.c), for the SSH server in the ssh package: open maps
 * library NAME and resolves N names into ADDRS, 0 or -errno (-ENOPKG: not installed). */
struct bluetooth_library_ops {
	int (*open)(const char *name, const char *const *names, unsigned n, void **addrs,
	        const void **handle);
	void (*close)(const void *handle);
};
void bluetooth_set_library_ops(const struct bluetooth_library_ops *ops);

/* NULL stops the server. */
int bluetooth_ssh(const char *password);
int bluetooth_ssh_control(unsigned action, char out[20]);
int bluetooth_bond(const char *address, bool remove);
int bluetooth_gamepad(int x, int y, unsigned buttons);
/* Return the number of saved addresses copied, each 18 bytes including NUL.
 * capacity is the total buffer size in bytes. */
unsigned bluetooth_bonds(char *out, unsigned capacity);

#define BT_PROFILES 9
#define BT_PUSH 10
/* Answers an incoming connection: it may send files this once, nothing else. */
#define BT_RECEIVE 11

/* Additional reported capabilities outside the selectable profiles. */
#define BT_HAS_PUSH (1u << 8)
#define BT_NO_PUSH (1u << 9)

/* Pass -1 to read, 0 to disable or 1 to enable automatic reconnection.
 * Returns the switch state or negative errno. Optional masks use bit N for
 * profile N, including bit zero for Join network. */
int bluetooth_preferences(const char *address, int automatic_mode, unsigned *last, unsigned *used,
                           unsigned *reported, char *name, unsigned size);
int bluetooth_find_profiles(const char *address);

/* Send one file to a paired Object Push receiver. Returns a positive
 * transfer ID. Poll for acknowledged progress (0..100) or negative errno. */
int bluetooth_send(const char *address, const char *path);
int bluetooth_transfer(unsigned id, bool cancel);

struct bluetooth_details {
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
void bluetooth_details(struct bluetooth_details *out);
int bluetooth_start(const char *address, unsigned mode, const char *path, unsigned session);

bool bluetooth_needs_pin(unsigned id);
int bluetooth_generate_pin(char pin[17]);

/* NULL leaves the name unchanged, "" restores the default. Visibility
 * -1 reads, 0 hides discovery, 1 enables it. Returns visibility or errno. */
int bluetooth_local(char name[64], const char *set, int visible);
/* Compatible codec mask in bits 0..1, preference in bits 2..3 (0 Auto,
 * 1 SBC, 2 AAC), Classic device category in bits 4..7. -1 reads. */
int bluetooth_options(const char *address, int codec);

bool bluetooth_paired_event(char peer[18]);

/* System UI only: the files that peers send. */
#define BT_INBOX_LOST      (-1) /* the link ended, or the peer broke off */
#define BT_INBOX_NO_SPACE  (-2)
#define BT_INBOX_ABORTED   (-3) /* by the peer */
#define BT_INBOX_UNSAVED   (-4) /* the card or the phone didn't take it */
#define BT_INBOX_CANCELLED (-5) /* by the user: not counted as failed */

struct bluetooth_inbox {
	bool active;               /* a file arrives */
	uint32_t got, length;      /* its bytes; LENGTH 0: the peer didn't say */
	uint32_t received, failed; /* files, since the phone started */
	int why;                   /* of the last one that failed */
	char name[124];            /* what arrives, or arrived last */
	char lost[124];            /* the last one that failed */
	char path[176];            /* the last one received */
};
void bluetooth_inbox(struct bluetooth_inbox *out);
/* Refuses the file that arrives, and the others of the peer's session. */
void bluetooth_inbox_cancel(void);

int bluetooth_mode(const char *address, int mode);

int bluetooth_speed(unsigned baud);
