/* SPDX-License-Identifier: MIT */
#include <fw89/system/bluetooth.h>
#include <fw89/system/ssh.h>
#include <fw89/bluetooth.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef FW89_SDK_BLUETOOTH
#include <audiod/headset.h>
#include <bluetooth/audio.h>
#include <bluetooth/service.h>

_Static_assert((int)FW89_BT_SPEAKER == (int)BT_SPEAKER, "Bluetooth profiles");
_Static_assert((int)FW89_SSH_KEYS_ONLY == (int)BT_SSH_KEYS_ONLY, "SSH actions");
#endif

bool fw89_bluetooth_is_supported(void) {
#ifdef FW89_SDK_BLUETOOTH
	return bluetooth_supported();
#else
	return false;
#endif
}

void fw89_bluetooth_get_radio_status(struct fw89_bluetooth_radio_status *out) {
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
	*out = (struct fw89_bluetooth_radio_status){0};
#endif
}

int fw89_bluetooth_set_enabled(bool on) {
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

int fw89_bluetooth_start_search(void) {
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

int fw89_bluetooth_send_gamepad_state(int x, int y, unsigned buttons) {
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

int fw89_bluetooth_source_get(struct fw89_bluetooth_source *out) {
	memset(out, 0, sizeof(*out));
#ifdef FW89_SDK_BLUETOOTH
	_Static_assert((int)FW89_BLUETOOTH_SOURCE_TEXT_SIZE == (int)BT_SENDER_TEXT, "Sender's texts");
	struct bt_sender from;
	bt_sender_get(&from);
	if (!from.connected)
		return -ENOTCONN;
	struct bluetooth_details details;
	bluetooth_details(&details);
	if (details.name[0]) {
		memcpy(out->device_name, details.name, sizeof(out->device_name));
	} else {
		struct bluetooth_status status;
		bluetooth_status(&status);
		memcpy(out->device_name, status.peer, sizeof(status.peer));
	}
	out->active = bt_sender_state() >= 0;
	out->can_control = from.reachable;
	out->can_seek = from.reachable && from.seeks;
	out->playing = from.plays;
	out->position_known = from.timed;
	out->song_number = from.number;
	out->song_count = from.count;
	out->duration_ms = from.duration;
	out->position_ms = from.position;
	memcpy(out->title, from.title, sizeof(out->title));
	memcpy(out->artist, from.artist, sizeof(out->artist));
	memcpy(out->album, from.album, sizeof(out->album));
	memcpy(out->genre, from.genre, sizeof(out->genre));
	return 0;
#else
	return -ENOTCONN;
#endif
}

int fw89_sender_key(int key) {
#ifdef FW89_SDK_BLUETOOTH
	static const uint8_t sent[] = {[FW89_SENDER_PLAY] = BT_PLAY,
	        [FW89_SENDER_PAUSE] = BT_PAUSE,
	        [FW89_SENDER_NEXT] = BT_NEXT,
	        [FW89_SENDER_PREV] = BT_PREVIOUS,
	        [FW89_SENDER_FORWARD] = BT_FORWARD,
	        [FW89_SENDER_REWIND] = BT_REWIND,
	        [FW89_SENDER_SEEK_END] = BT_SEEK_END};
	if (key < 0 || key >= (int)sizeof(sent))
		return -EINVAL;
	return bt_sender_key(sent[key]);
#else
	(void)key;
	return -ENOTCONN;
#endif
}

/* Protocol values are persistent. Keep the SDK enum independent of the radio's mode numbers. */
static const uint8_t service_modes[] = {
        [FW89_BLUETOOTH_SERVICE_USE_TETHERING] = FW89_BT_JOIN,
        [FW89_BLUETOOTH_SERVICE_FILES_READ_ONLY] = FW89_BT_BROWSE,
        [FW89_BLUETOOTH_SERVICE_FILES_READ_WRITE] = FW89_BT_WRITE,
        [FW89_BLUETOOTH_SERVICE_LOCAL_NETWORK] = FW89_BT_LOCAL,
        [FW89_BLUETOOTH_SERVICE_PC_AS_GATEWAY] = FW89_BT_REVERSE,
        [FW89_BLUETOOTH_SERVICE_GAMEPAD] = FW89_BT_GAMEPAD,
        [FW89_BLUETOOTH_SERVICE_AUDIO_TO_PC] = FW89_BT_AUDIO,
        [FW89_BLUETOOTH_SERVICE_HEADPHONES] = FW89_BT_HEADPHONES,
        [FW89_BLUETOOTH_SERVICE_PHONE_AS_SPEAKER] = FW89_BT_SPEAKER,
        [FW89_BLUETOOTH_SERVICE_PAIR_ONLY] = FW89_BT_PAIR_ONLY,
        [FW89_BLUETOOTH_SERVICE_FIND_SERVICES] = FW89_BT_PROFILES,
        [FW89_BLUETOOTH_SERVICE_SEND_FILE] = FW89_BT_PUSH};

static unsigned service_for(unsigned mode) {
	for (unsigned i = 1; i < sizeof(service_modes); i++)
		if (service_modes[i] == mode)
			return i;
	return FW89_BLUETOOTH_SERVICE_NONE;
}

int fw89_bluetooth_start_service(const char *addr, enum fw89_bluetooth_service service, unsigned session) {
	if (!addr || !*addr || service <= FW89_BLUETOOTH_SERVICE_NONE ||
	        service >= FW89_BLUETOOTH_SERVICE_SEND_FILE)
		return -EINVAL;
	return fw89_bluetooth_start(addr, service_modes[service], NULL, session);
}

int fw89_bluetooth_send_file(const char *addr, const char *path, unsigned session) {
	if (!addr || !*addr || !path || !*path)
		return -EINVAL;
	return fw89_bluetooth_start(addr, FW89_BT_PUSH, path, session);
}

int fw89_bluetooth_transfer_percent(unsigned id) {
	return fw89_bluetooth_transfer(id, false);
}

int fw89_bluetooth_cancel_transfer(unsigned id) {
	return fw89_bluetooth_transfer(id, true);
}

int fw89_bluetooth_source_control(enum fw89_bluetooth_source_action action) {
	return fw89_sender_key((int)action);
}

int fw89_bluetooth_get_name(char *buf, size_t size) {
	char name[64] = {0};
	if (!buf || !size)
		return -EINVAL;
	int err = fw89_bluetooth_local(name, NULL, -1);
	if (err < 0)
		return err;
	if (strlen(name) >= size)
		return -ENOSPC;
	strcpy(buf, name);
	return 0;
}

bool fw89_bluetooth_is_visible(void) {
	char name[64];
	return fw89_bluetooth_local(name, NULL, -1) > 0;
}

void fw89_bluetooth_get_connection(struct fw89_bluetooth_connection *out) {
	if (!out)
		return;
	struct fw89_bluetooth_radio_status status;
	struct fw89_bluetooth_details details;
	fw89_bluetooth_get_radio_status(&status);
	fw89_bluetooth_details(&details);
	static const uint8_t states[] = {FW89_BLUETOOTH_DISCONNECTED, FW89_BLUETOOTH_CONNECTING,
	        FW89_BLUETOOTH_PAIRING, FW89_BLUETOOTH_CONFIGURING, FW89_BLUETOOTH_CONNECTED,
	        FW89_BLUETOOTH_DISCONNECTING, FW89_BLUETOOTH_CONNECTION_FAILED,
	        FW89_BLUETOOTH_WAITING_FOR_DEVICE};
	*out = (struct fw89_bluetooth_connection){.error = status.link_error, .session = details.session};
	out->state = (unsigned)status.link < sizeof(states) ? states[status.link] : FW89_BLUETOOTH_CONNECTION_FAILED;
	if (status.link == FW89_BT_DISCONNECTED)
		return;
	out->service = (uint8_t)service_for(details.mode);
	memcpy(out->address, status.peer, sizeof(out->address));
	memcpy(out->name, details.name, sizeof(out->name));
	memcpy(out->own_ip, status.ip, sizeof(out->own_ip));
	memcpy(out->peer_ip, details.peer_ip, sizeof(out->peer_ip));
	memcpy(out->gateway_ip, details.gateway, sizeof(out->gateway_ip));
	if (status.link == FW89_BT_LISTENING)
		out->waiting_seconds = details.seconds;
	else if (details.mode == FW89_BT_WRITE || details.mode == FW89_BT_BROWSE) {
		out->copied_percent = details.get_percent;
		out->copying = details.get_percent != 0;
	} else if (details.mode == FW89_BT_HEADPHONES || details.mode == FW89_BT_AUDIO ||
	           details.mode == FW89_BT_SPEAKER) {
		out->audio_kbps = details.kbps;
		out->audio_sample_rate_hz = details.rate;
		out->audio_codec = details.aac ? FW89_BLUETOOTH_CODEC_AAC : FW89_BLUETOOTH_CODEC_SBC;
	}
}

int fw89_bluetooth_get_found_devices(struct fw89_bluetooth_device *out, unsigned capacity) {
	if (!out && capacity)
		return -EINVAL;
	struct fw89_bt_device *list = capacity ? malloc(FW89_BT_DEVICES * sizeof(*list)) : NULL;
	if (capacity && !list)
		return -ENOMEM;
	unsigned n = fw89_bluetooth_devices(list, FW89_BT_DEVICES);
	for (unsigned i = 0; i < n && i < capacity; i++) {
		out[i].kind = FW89_BLUETOOTH_DEVICE_OTHER;
		memcpy(out[i].name, list[i].name, sizeof(out[i].name));
		memcpy(out[i].address, list[i].address, sizeof(out[i].address));
	}
	free(list);
	return (int)n;
}

int fw89_bluetooth_find_paired_device(const char *addr, struct fw89_bluetooth_paired_device *out) {
	if (!addr || !out || strlen(addr) >= sizeof(out->address))
		return -EINVAL;
	struct fw89_bluetooth_paired_device d = {.takes_files = -1};
	unsigned last = 0, used = 0, reported = 0;
	int rc = fw89_bluetooth_preferences(addr, -1, &last, &used, &reported, d.name, sizeof(d.name));
	if (rc < 0)
		return rc;
	strcpy(d.address, addr);
	d.auto_connect = rc != 0;
	d.takes_files = reported & FW89_BT_HAS_PUSH ? 1 : reported & FW89_BT_NO_PUSH ? 0 : -1;
	int mode = fw89_bluetooth_mode(addr, -1);
	if (mode >= 0 && mode != FW89_BT_PAIR_ONLY)
		d.preferred_service = (uint8_t)service_for((unsigned)mode);
	for (unsigned i = 1; i < FW89_BLUETOOTH_SERVICE_PAIR_ONLY; i++)
		if ((reported | used) & (1u << service_modes[i]))
			d.known_services |= (uint16_t)(1u << i);
	int codec = fw89_bluetooth_options(addr, -2), codecs = fw89_bluetooth_options(addr, -3);
	d.codec = codec < 0 ? 0 : (uint8_t)codec;
	d.codecs = codecs < 0 ? 0 : (uint8_t)codecs;
	*out = d;
	return 0;
}

int fw89_bluetooth_get_paired_devices(struct fw89_bluetooth_paired_device *out, unsigned capacity) {
	if (!out && capacity)
		return -EINVAL;
	if (!capacity)
		return (int)fw89_bluetooth_bonds(NULL, 0);
	char addresses[64][18];
	unsigned n = fw89_bluetooth_bonds(addresses[0], sizeof(addresses));
	for (unsigned i = 0; i < n && i < capacity; i++) {
		int err = fw89_bluetooth_find_paired_device(addresses[i], &out[i]);
		if (err)
			return err;
	}
	return (int)n;
}

void fw89_bluetooth_get_status(struct fw89_bluetooth_status *out) {
	if (!out)
		return;
	struct fw89_bluetooth_radio_status status;
	fw89_bluetooth_get_radio_status(&status);
	out->state = (uint8_t)status.state;
	out->error = status.error;
	memcpy(out->address, status.address, sizeof(out->address));
}
