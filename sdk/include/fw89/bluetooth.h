/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_STRUCT_V_BLUETOOTH_STATUS 1
struct fw89_bluetooth_status {
	uint8_t state; /* enum fw89_bluetooth_state */
	int error;
	char address[18];
};

/* All requests are asynchronous. A negative errno means the request was rejected. */
bool fw89_bluetooth_is_supported(void);
void fw89_bluetooth_get_status(struct fw89_bluetooth_status *out);

/* Repeat inquiry and retry missing names until stopped or connecting. */
int fw89_bluetooth_start_search(void);
int fw89_bluetooth_stop_search(void);
/* Newest scan first. The original status keeps its eight-device ABI. */
#define FW89_BT_DEVICES 32

/* Authorize a device for five minutes, or initiate an outgoing headset connection. */
enum fw89_bt_share {
	FW89_BT_BROWSE = 1, FW89_BT_WRITE, FW89_BT_LOCAL, FW89_BT_REVERSE, FW89_BT_GAMEPAD, FW89_BT_AUDIO,
	FW89_BT_HEADPHONES, FW89_BT_SPEAKER = 12
};

int fw89_bluetooth_disconnect(void);

enum fw89_ssh_action {
	FW89_SSH_STOP, FW89_SSH_START, FW89_SSH_SHOW, FW89_SSH_GENERATE,
	FW89_SSH_TOGGLE_PASSWORD, FW89_SSH_KEYS_ONLY,
	FW89_SSH_FAILED /* 1 if it ended by itself since its start */
};
int fw89_bluetooth_send_gamepad_state(int x, int y, unsigned buttons);

/* Additional reported capabilities outside the selectable profiles. */
#define FW89_BT_HAS_PUSH (1u << 8)
#define FW89_BT_NO_PUSH (1u << 9)

#define FW89_BT_JOIN 0
#define FW89_BT_PAIR_ONLY 8
#define FW89_BT_PROFILES 9
#define FW89_BT_PUSH 10

/* 2 (0.66): seconds is get_percent while the file server is connected, 0 there before.
 * 3 (0.74): and kbps, what goes out now, while audio is connected. */


/* The phone that uses this one as its speaker (FW89_BT_SPEAKER), and its player (SDK 0.102).
 * FW89_EVENT_BLUETOOTH_SOURCE tells of every change; in between, the position goes on by itself. */
#define FW89_BLUETOOTH_SOURCE_TEXT_SIZE     128
#define FW89_STRUCT_V_BLUETOOTH_SOURCE 1
struct fw89_bluetooth_source {
	bool active;    /* play, pause, next and previous are for it: it was the last to play, or nothing
	                 has played here since it connected */
	bool can_control; /* fw89_sender_key() reaches it */
	bool can_seek;    /* and it hasn't refused to can_seek */
	bool playing;
	bool position_known;             /* position_ms is known */
	uint32_t song_number, song_count; /* the song's place in its list, 0 when unknown */
	uint32_t duration_ms;   /* 0 when unknown */
	uint32_t position_ms;
	char device_name[64]; /* its name, or its address */
	/* As it reported them, "" when unknown. */
	char title[FW89_BLUETOOTH_SOURCE_TEXT_SIZE], artist[FW89_BLUETOOTH_SOURCE_TEXT_SIZE], album[FW89_BLUETOOTH_SOURCE_TEXT_SIZE];
	char genre[FW89_BLUETOOTH_SOURCE_TEXT_SIZE];
};
/* 0, or -ENOTCONN while the phone is nobody's speaker. */
int fw89_bluetooth_source_get(struct fw89_bluetooth_source *out);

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

enum fw89_bluetooth_state {
	FW89_BLUETOOTH_OFF,
	FW89_BLUETOOTH_STARTING,
	FW89_BLUETOOTH_READY,
	FW89_BLUETOOTH_SEARCHING,
	FW89_BLUETOOTH_STOPPING,
	FW89_BLUETOOTH_FAILED
};
enum fw89_bluetooth_connection_state {
	FW89_BLUETOOTH_DISCONNECTED,
	FW89_BLUETOOTH_WAITING_FOR_DEVICE,
	FW89_BLUETOOTH_CONNECTING,
	FW89_BLUETOOTH_PAIRING,
	FW89_BLUETOOTH_CONFIGURING,
	FW89_BLUETOOTH_CONNECTED,
	FW89_BLUETOOTH_DISCONNECTING,
	FW89_BLUETOOTH_CONNECTION_FAILED
};

#define FW89_STRUCT_V_BLUETOOTH_CONNECTION 1
struct fw89_bluetooth_connection {
	uint8_t state;   /* enum fw89_bluetooth_connection_state */
	uint8_t service; /* enum fw89_bluetooth_service */
	int error;
	unsigned session; /* a new number per connection */
	char address[18]; /* the other device */
	char name[64];
	char own_ip[16], peer_ip[16], gateway_ip[16];
	unsigned waiting_seconds; /* left while waiting for the device */
	bool copying;
	unsigned copied_percent; /* valid while copying */
	unsigned audio_kbps;     /* 0: unknown */
	unsigned audio_sample_rate_hz;
	uint8_t audio_codec; /* enum fw89_bluetooth_codec */
};

enum fw89_bluetooth_device_kind {
	FW89_BLUETOOTH_DEVICE_OTHER,
	FW89_BLUETOOTH_DEVICE_COMPUTER,
	FW89_BLUETOOTH_DEVICE_PHONE,
	FW89_BLUETOOTH_DEVICE_NETWORK,
	FW89_BLUETOOTH_DEVICE_HEADPHONES,
	FW89_BLUETOOTH_DEVICE_SPEAKER,
	FW89_BLUETOOTH_DEVICE_CAR,
	FW89_BLUETOOTH_DEVICE_KEYBOARD,
	FW89_BLUETOOTH_DEVICE_MOUSE,
	FW89_BLUETOOTH_DEVICE_GAMEPAD,
	FW89_BLUETOOTH_DEVICE_PRINTER
};
#define FW89_STRUCT_V_BLUETOOTH_DEVICE 1
struct fw89_bluetooth_device { /* one the search found */
	char address[18];
	char name[64];
	uint8_t kind; /* enum fw89_bluetooth_device_kind */
};

#define FW89_STRUCT_V_BLUETOOTH_PAIRED_DEVICE 1
struct fw89_bluetooth_paired_device {
	char address[18];
	char name[64];
	uint8_t kind; /* enum fw89_bluetooth_device_kind */
	bool auto_connect;
	int8_t takes_files;        /* 1 yes, 0 no, -1 not known */
	uint8_t preferred_service; /* enum fw89_bluetooth_service, or NONE */
	uint16_t known_services;   /* 1 << enum fw89_bluetooth_service */
	uint8_t codec;             /* enum fw89_bluetooth_codec, the one chosen */
	uint8_t codecs;            /* 1 << enum fw89_bluetooth_codec, those it can play */
};
enum fw89_bluetooth_codec {
	FW89_BLUETOOTH_CODEC_AUTOMATIC,
	FW89_BLUETOOTH_CODEC_SBC,
	FW89_BLUETOOTH_CODEC_AAC,
	FW89_BLUETOOTH_CODEC_SBC_HIGH
};

enum fw89_bluetooth_service {
	FW89_BLUETOOTH_SERVICE_NONE,
	FW89_BLUETOOTH_SERVICE_USE_TETHERING,
	FW89_BLUETOOTH_SERVICE_FILES_READ_ONLY,
	FW89_BLUETOOTH_SERVICE_FILES_READ_WRITE,
	FW89_BLUETOOTH_SERVICE_LOCAL_NETWORK,
	FW89_BLUETOOTH_SERVICE_PC_AS_GATEWAY,
	FW89_BLUETOOTH_SERVICE_GAMEPAD,
	FW89_BLUETOOTH_SERVICE_AUDIO_TO_PC,
	FW89_BLUETOOTH_SERVICE_HEADPHONES,
	FW89_BLUETOOTH_SERVICE_PHONE_AS_SPEAKER,
	FW89_BLUETOOTH_SERVICE_PAIR_ONLY,
	FW89_BLUETOOTH_SERVICE_FIND_SERVICES,
	FW89_BLUETOOTH_SERVICE_SEND_FILE /* only reported, see fw89_bluetooth_send_file() */
};

#define FW89_BLUETOOTH_MAX_FOUND_DEVICES 32

enum fw89_bluetooth_source_action {
	FW89_BLUETOOTH_SOURCE_PLAY,
	FW89_BLUETOOTH_SOURCE_PAUSE,
	FW89_BLUETOOTH_SOURCE_NEXT,
	FW89_BLUETOOTH_SOURCE_PREVIOUS,
	FW89_BLUETOOTH_SOURCE_FAST_FORWARD, /* goes on until SEEK_END */
	FW89_BLUETOOTH_SOURCE_REWIND,
	FW89_BLUETOOTH_SOURCE_SEEK_END
};

int fw89_bluetooth_cancel_transfer(unsigned transfer_id);

int fw89_bluetooth_find_paired_device(const char *address, struct fw89_bluetooth_paired_device *out);

void fw89_bluetooth_get_connection(struct fw89_bluetooth_connection *out);

int fw89_bluetooth_get_found_devices(struct fw89_bluetooth_device *out, unsigned capacity);

int fw89_bluetooth_get_name(char *buffer, size_t size);

int fw89_bluetooth_get_paired_devices(struct fw89_bluetooth_paired_device *out, unsigned capacity);

bool fw89_bluetooth_is_visible(void);

int fw89_bluetooth_send_file(const char *address, const char *path, unsigned replaced_session);

int fw89_bluetooth_source_control(enum fw89_bluetooth_source_action action);

int fw89_bluetooth_start_service(const char *address, enum fw89_bluetooth_service service, unsigned replaced_session);

int fw89_bluetooth_transfer_percent(unsigned transfer_id);

#ifdef __cplusplus
}
#endif
