/* SPDX-License-Identifier: MIT */
/* One worker owns H4 from reset through power-down. UI calls only touch the snapshot. */
#include "bluemoon.h"
#include "link.h"
#include "inbox.h"
#include "audio.h"
#include "speaker.h"
#include "rfcomm.h"
#include <platform/paths.h>
#include <platform/ssh.h>
#include <safefile/safefile.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PAN_FILE
#define PAN_FILE FW89_VAR_SETTINGS "/pan"
#endif
#include <platform/bluetooth.h>
#include <platform/board.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum {
	INQUIRY = 0x0401, CANCEL_INQUIRY = 0x0402, REMOTE_NAME = 0x0419, CANCEL_NAME = 0x041a,
	RESET = 0x0c03, WRITE_NAME = 0x0c13, WRITE_SCAN = 0x0c1a, INQUIRY_ACTIVITY = 0x0c1e, WRITE_CLASS = 0x0c24,
	WRITE_PAGE_TIMEOUT = 0x0c18, WRITE_ADDRESS = 0xfc06,
	UPDATE_BAUD = 0xff36, SLEEP_MODE = 0xff0c, READ_NAME = 0x0c14,
	START_LOCK = 0xfe37, STOP_LOCK = 0xfe38, READ_PATCH = 0xff22,
	READ_VERSION = 0x1001, READ_ADDRESS = 0x1009, READ_BUFFERS = 0x1005,
	INQUIRY_DONE = 1, RESULT = 2, CONNECTION_REQUEST = 4, NAME_DONE = 7, COMPLETE = 14, STATUS = 15,
	RESULT_RSSI = 0x22, EXTENDED_RESULT = 0x2f,
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct bluetooth_status snapshot;
static struct bt_request request;
struct bond {
	uint8_t version, local[6], remote[6], key[16];
};

static struct bond saved;
static bool restore;
static char password[20];
static bool keys_only, ssh_wanted, ssh_stopping;

/* Called with lock held. The SSH task must leave select before its stack can
 * be freed. Keep status available while waiting, serializing all SSH calls.
 * It may still run afterwards, while a shell's command does. */
static void stop_ssh(void) {
	ssh_wanted = false;
	if (ssh_stopping)
		return;
	ssh_stopping = true;
	pthread_mutex_unlock(&lock);
	platform_ssh_stop();
	pthread_mutex_lock(&lock);
	ssh_stopping = false;
}

#ifndef SSH_KEY_MODE
#define SSH_KEY_MODE FW89_VAR_SETTINGS "/ssh-key-only"
#endif

static void clear_password(void) {
	volatile char *p = password;
	for (unsigned i = 0; i < sizeof(password); i++)
		p[i] = 0;
}
static struct {
	uint8_t reports[16][3], current[3];
	unsigned head, tail;
} pad;
enum { DEFAULT_BAUD = 1625000, SAFE_BAUD = 921600, RESET_BAUD = 115200 };
enum { BLUEMOON_TRIES = 5, BLUEMOON_RESTARTS = 3 };
enum { IDLE_WAIT_MS = 60000 };
enum { MAX_MISSES = 6 }; /* an absent peer is paged every 21 minutes, and when the screen lights up */
enum { SEARCH_TRIES = 3, SEARCH_RETRY_MS = 1500 };
enum { COMMAND_MS = 2500, VERSION_MS = 500, BAUD_SETTLE_MS = 20 };
static unsigned benchmark_baud, active_baud, trial_baud;
static uint32_t listen_until;

#define BONDS_FILE PAN_FILE ".keys"
#define RADIO_FILE PAN_FILE ".enabled"
enum { MAX_BONDS = 64 };
static struct bond bonds[MAX_BONDS];

/* Keep the existing 29-byte key records readable. Check both addresses
 * before using preferences, even when a bond slot has been recycled. */
#define PEER_FILE PAN_FILE ".peers"
enum { AUTO_DISABLED = 1, PUSH_SUPPORTED = 2, PUSH_UNSUPPORTED = 4 };
struct preference {
	uint8_t local[6], remote[6];
	/* The old last byte held only 0..7. Keep the record size and offsets. */
	uint8_t last : 3, selected : 1, kind : 4;
	uint8_t used, reported, flags;
	/* Keep no_high in bit 31. Even one new connection per second takes eight years to reach bit 28. */
	uint32_t order : 28, speaker_last : 1, speaker_used : 1, speaker_reported : 1, no_high : 1;
	char name[sizeof(((struct bt_device *)0)->name)];
};
static struct preference prefs[MAX_BONDS];
static uint32_t order, retry_at[MAX_BONDS];
static uint8_t misses[MAX_BONDS];
static bool peer_paused[MAX_BONDS];
static bool user_ended[MAX_BONDS]; /* Disconnect on the phone, and no connection since */
static bool paused[MAX_BONDS], automatic, probing;
static uint8_t deferred_page[10], incoming_kind;
static bool page_waiting;
static unsigned transfer_id;
static int transfer_result;
/* One owner of the ACL. A confirmed switch reserves its successor until
 * the worker has closed the old link, including the disconnect event. */
static unsigned session;
static char peer_ip[16], gateway[16];
static struct {
	bool pending;
	uint8_t remote[6];
	unsigned mode;
	char path[sizeof(request.path)];
} next_service;

static void advance_session(void) {
	if (!++session)
		session++;
	peer_ip[0] = gateway[0] = 0;
}

static void start_next(const char *pin);

static void cancel_next(void) {
	if (next_service.pending && next_service.mode == BT_PUSH)
		transfer_result = -ECANCELED;
	memset(&next_service, 0, sizeof(next_service));
}
static uint8_t detected[BT_DEVICES][6];
static struct bt_device devices[BT_DEVICES];
static unsigned device_count, seen;
static uint8_t category[BT_DEVICES];
enum { CODECS = 3u << 3, PREFERRED = 3u << 5, HEADSET = 128 };

/* Read/write permissions are local choices, never SDP results. Reuse
 * a reserved bit without resizing existing peer records. */
enum { SBC_HIGH = 1u << BT_WRITE };

/* The three-bit last field and eight-bit masks are full. Store the three
 * speaker bits here so old preferences and every profile number stay valid. */
static unsigned last_mode(const struct preference *p) {
	return p->speaker_last ? BT_SPEAKER : p->last;
}

static void select_mode(struct preference *p, unsigned mode) {
	p->last = mode == BT_SPEAKER ? BT_AUDIO : mode;
	p->speaker_last = mode == BT_SPEAKER;
	p->selected = true;
}

static unsigned used_modes(const struct preference *p) {
	return p->used | (p->speaker_used ? 1u << BT_SPEAKER : 0);
}

static bool selectable(unsigned mode) {
	return mode <= BT_HEADPHONES || mode == BT_SPEAKER;
}

static unsigned codec_choice(const struct preference *p) {
	unsigned codec = (p->flags & PREFERRED) >> 5;
	return codec == 1 && (p->reported & SBC_HIGH) ? 3 : codec;
}

/* Its presence is the setting; the check is for a .tmp left by a power cut. */
static bool key_mode_valid(const char *path, void *ctx) {
	(void)ctx;
	struct stat st;
	return !stat(path, &st) && st.st_size == 1;
}

static bool valid_prefs(const char *path, void *ctx) {
	(void)ctx;
	struct stat st;
	return !stat(path, &st) && st.st_size == sizeof(prefs);
}

static void load_prefs(void) {
	order = 0;
	memset(prefs, 0, sizeof(prefs));
	safefile_recover(PEER_FILE, valid_prefs, NULL);
	if (!valid_prefs(PEER_FILE, NULL))
		return;
	int fd = open(PEER_FILE, O_RDONLY);
	if (fd < 0)
		return;
	if (read(fd, prefs, sizeof(prefs)) != sizeof(prefs))
		memset(prefs, 0, sizeof(prefs));
	close(fd);
	for (unsigned i = 0; i < MAX_BONDS; i++) {
		struct preference *p = prefs + i;
		if (bonds[i].version != 1 || memcmp(p->local, bonds[i].local, 6) ||
		    memcmp(p->remote, bonds[i].remote, 6) || p->kind > 10)
			*p = (struct preference){0};
		p->name[sizeof(p->name) - 1] = 0;
		if (p->order > order)
			order = p->order;
	}
}

static int store_pref(unsigned i, const struct preference *next) {
	struct preference old = prefs[i];
	if (!memcmp(&old, next, sizeof(old)))
		return 0;
	prefs[i] = *next;
	safefile_mkdirs(FW89_VAR_SETTINGS);
	int rc = safefile_replace(PEER_FILE, prefs, sizeof(prefs));
	if (rc) {
		printf("bluetooth: device settings not saved, %d\n", rc);
		prefs[i] = old;
	}
	return rc;
}

static struct preference preference(unsigned i) {
	struct preference p = prefs[i];
	memcpy(p.local, bonds[i].local, 6);
	memcpy(p.remote, bonds[i].remote, 6);
	for (unsigned j = 0; j < device_count; j++)
		if (!memcmp(detected[j], p.remote, 6) && devices[j].name[0])
			memcpy(p.name, devices[j].name, sizeof(p.name));
	return p;
}

static bool valid_bonds(const char *path, void *ctx) {
	(void)ctx;
	struct stat st;
	return stat(path, &st) == 0 && st.st_size == sizeof(bonds);
}

static void load_bonds(void) {
	memset(bonds, 0, sizeof(bonds));
	safefile_recover(BONDS_FILE, valid_bonds, NULL);
	if (!valid_bonds(BONDS_FILE, NULL))
		return;
	int fd = open(BONDS_FILE, O_RDONLY);
	if (fd < 0)
		return;
	if (read(fd, bonds, sizeof(bonds)) != sizeof(bonds))
		memset(bonds, 0, sizeof(bonds));
	close(fd);
}

static struct bond *find_bond(const uint8_t *remote, bool allocate) {
	struct bond *free_slot = NULL;
	for (unsigned i = 0; i < MAX_BONDS; i++) {
		struct bond *b = bonds + i;
		if (!b->version && !free_slot)
			free_slot = b;
		if (b->version == 1 && !memcmp(b->local, request.local, 6) &&
		    !memcmp(b->remote, remote, 6))
			return b;
	}
	return allocate ? free_slot : NULL;
}

static int save_bond(struct bond *slot, const struct bond *value) {
	if (!slot)
		return -ENOSPC;
	if (!memcmp(slot, value, sizeof(*slot)))
		return 0;
	struct bond previous = *slot;
	*slot = *value;
	safefile_mkdirs(FW89_VAR_SETTINGS);
	int rc = safefile_replace(BONDS_FILE, bonds, sizeof(bonds));
	if (rc)
		*slot = previous;
	return rc;
}

static void clear_autoconnect(void) {
	restore = false;
	memset(&saved, 0, sizeof(saved));
	if (unlink(PAN_FILE) && errno != ENOENT)
		puts("bluetooth: cannot remove PAN settings");
}

static unsigned device_kind(const uint8_t *cod) {
	unsigned major = cod[1] & 31, minor = cod[0] >> 2;
	if (major <= 3)
		return major;
	if (major == 4) {
		switch (minor) {
		case 1: case 6: return 4; /* headset or headphones */
		case 5: case 7: case 10: return 5; /* speaker or hi-fi */
		case 2: case 8: return 6; /* hands-free or car */
		}
	}
	if (major == 5)
		return minor & 32 ? 8 : minor & 16 ? 7 : minor == 1 || minor == 2 ? 9 : 0;
	return major == 6 && (minor & 32) ? 10 : 0;
}

static void remember(bool connected) {
	if (!request.bonded)
		return;
	struct bond b = {.version = 1};
	memcpy(b.local, request.local, 6);
	memcpy(b.remote, request.remote, 6);
	memcpy(b.key, request.key, 16);
	struct bond *slot = find_bond(b.remote, true);
	if (save_bond(slot, &b)) {
		puts("bluetooth: cannot save bond");
		return;
	}
	unsigned i = slot - bonds;
	struct preference p = preference(i);
	if (connected && request.mode == BT_HEADPHONES && request.codecs) {
		p.flags = (p.flags & ~CODECS) | ((request.codecs & 3) << 3);
		if (!(request.codecs & ((p.flags & PREFERRED) >> 5)))
			p.flags &= ~PREFERRED;
		if (request.codecs & SINK_SBC) {
			p.no_high = !(request.codecs & SINK_SBC_HIGH);
			if (p.no_high)
				p.reported &= ~SBC_HIGH;
		}
	}
	if (request.incoming && incoming_kind)
		p.kind = incoming_kind;
	for (unsigned j = 0; j < device_count; j++)
		if (category[j] && !memcmp(detected[j], b.remote, 6))
			p.kind = category[j];
	if (p.kind >= 4 && p.kind <= 6)
		p.flags |= HEADSET;
	if (connected && selectable(request.mode) && !request.push_only) {
		if (request.mode == BT_SPEAKER)
			p.speaker_used = true;
		else
			p.used |= 1u << request.mode;
		if (!p.order || p.order != order || last_mode(&p) != request.mode)
			p.order = ++order;
		select_mode(&p, request.mode);
	}
	if (store_pref(i, &p))
		puts("bluetooth: cannot save device settings");
	if (p.flags & AUTO_DISABLED)
		return;
	if (request.mode && (!saved.version || memcmp(saved.local, b.local, 6) ||
	                         memcmp(saved.remote, b.remote, 6)))
		return;
	if (!memcmp(&b, &saved, sizeof(b)))
		return;
	safefile_mkdirs(FW89_VAR_SETTINGS);
	if (safefile_replace(PAN_FILE, &b, sizeof(b)))
		puts("bluetooth: cannot save PAN settings");
	else
		saved = b;
}

static bool searched, stop_search, continuous;

bool bt_link_cancelled(void) {
	pthread_mutex_lock(&lock);
	bool cancel = snapshot.state == BT_STOPPING || snapshot.link == BT_DISCONNECTING ||
	              (automatic && snapshot.state == BT_SCANNING) ||
	              (probing && (snapshot.state != BT_READY || next_service.pending || page_waiting ||
	                           !find_bond(request.remote, false)));
	pthread_mutex_unlock(&lock);
	return cancel;
}

void bt_link_update(enum bt_link link, const char *ip) {
	pthread_mutex_lock(&lock);
	if (snapshot.link != BT_DISCONNECTING && snapshot.state == BT_READY) {
		if (link == BT_CONNECTED || ((request.incoming || request.mode == BT_PAIR_ONLY) && request.encrypted))
			remember(link == BT_CONNECTED);
		if (link == BT_CONNECTED) {
			request.established = true;
			request.peer_closed = false;
			struct bond *b = find_bond(request.remote, false);
			if (b)
				user_ended[b - bonds] = false;
		}
		snapshot.link = link;
		if (ip)
			snprintf(snapshot.ip, sizeof(snapshot.ip), "%s", ip);
	}
	pthread_mutex_unlock(&lock);
}

static bool pending(void) {
	pthread_mutex_lock(&lock);
	bool active = snapshot.link == BT_CONNECTING || snapshot.link == BT_DISCONNECTING;
	pthread_mutex_unlock(&lock);
	return active;
}

struct packet {
	uint8_t event;
	uint8_t len;
	uint8_t data[255];
};

/* How a found device listens for a page, beside DETECTED. */
static struct page_scan {
	uint8_t repetition;
	uint8_t clock[2]; /* offset */
} page_scans[BT_DEVICES];

bool bluetooth_supported(void) {
	return platform_bt_present();
}

/* A speculative page is not evidence that a saved peer is nearby.
 * Keep it private and let foreground requests take its slot. Lock held. */
static bool background_page(void) {
	return automatic && snapshot.link != BT_CONNECTED;
}

void bluetooth_status(struct bluetooth_status *out) {
	pthread_mutex_lock(&lock);
	if (!ssh_stopping)
		snapshot.ssh = platform_ssh_running();
	*out = snapshot;
	if (background_page()) {
		out->link = BT_DISCONNECTED;
		out->peer[0] = 0;
	}
	unsigned capacity = sizeof(out->devices) / sizeof(out->devices[0]);
	out->count = device_count < capacity ? device_count : capacity;
	memcpy(out->devices, devices, out->count * sizeof(*devices));
	pthread_mutex_unlock(&lock);
}

unsigned bluetooth_devices(void *out, unsigned capacity) {
	pthread_mutex_lock(&lock);
	unsigned count = device_count < capacity ? device_count : capacity;
	if (out)
		memcpy(out, devices, count * sizeof(*devices));
	pthread_mutex_unlock(&lock);
	return count;
}

unsigned bluetooth_profile(void) {
	pthread_mutex_lock(&lock);
	unsigned mode = snapshot.link == BT_CONNECTED ? request.mode : 0;
	pthread_mutex_unlock(&lock);
	return mode;
}

static enum bt_state state(void) {
	pthread_mutex_lock(&lock);
	enum bt_state s = snapshot.state;
	pthread_mutex_unlock(&lock);
	return s;
}

static uint32_t now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec * 1000u + (uint32_t)t.tv_nsec / 1000000u;
}

/* Lock held, after a change the idle worker has to see: it waits for events, not for a poll. */
static bool asked;

static void unlock_and_wake(void) {
	asked = true;
	pthread_mutex_unlock(&lock);
	platform_bt_kick();
}

static void (*listener)(void);

void bluetooth_set_listener(void (*changed)(void)) {
	pthread_mutex_lock(&lock);
	listener = changed;
	pthread_mutex_unlock(&lock);
}

/* Lock not held. */
static void tell(void) {
	pthread_mutex_lock(&lock);
	void (*changed)(void) = listener;
	pthread_mutex_unlock(&lock);
	if (changed)
		changed();
}

static void pause_ms(unsigned ms) {
	struct timespec delay = {.tv_nsec = ms * 1000000L};
	nanosleep(&delay, NULL);
}

static void address(char out[18], const uint8_t *a) {
	snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
}

static int read_bytes(uint8_t *p, size_t size, uint32_t deadline, bool closing) {
	while (size) {
		if (!closing && state() == BT_STOPPING)
			return -ECANCELED;
		if ((int32_t)(now() - deadline) >= 0)
			return -ETIMEDOUT;
		int n = platform_bt_read(p, size);
		if (n < 0)
			return n;
		if (!n) {
			platform_bt_wait(size, 20);
			continue;
		}
		size -= n;
		p += n;
	}
	return 0;
}

static bool idle(void) {
	return snapshot.state == BT_READY &&
	       (snapshot.link == BT_DISCONNECTED || snapshot.link == BT_LINK_ERROR);
}

static unsigned generation, offer_id, approved;
static char offer_pin[17];
static bool pin_request;
static char paired_peer[18];

static void clear_offer(void) {
	offer_id = approved = 0;
	pin_request = false;
	memset(offer_pin, 0, sizeof(offer_pin));
}

static void prepare_service(unsigned mode, const char *pin, const struct bond *b);

static bool incoming_mode(unsigned mode) {
	return (mode >= BT_BROWSE && mode <= BT_AUDIO) || mode == BT_SPEAKER;
}

/* A mode selected in Settings is effective even if the host connects
 * after the listening screen expires. Keep successful profile history separate. */
static void select_incoming(const struct bond *b, unsigned mode) {
	if (!b || !incoming_mode(mode))
		return;
	unsigned i = b - bonds;
	struct preference p = preference(i);
	if (last_mode(&p) == mode && p.selected)
		return;
	select_mode(&p, mode);
	if (store_pref(i, &p))
		puts("bluetooth: cannot save selected mode");
}

/* A user rejection applies to one address, including unpaired hosts.
 * A deliberate connection from Settings clears only that address. */
static struct {
	uint8_t addr[6];
	uint32_t until;
} quiet[MAX_BONDS];

static bool muted(const uint8_t *remote, bool clear) {
	uint32_t t = now();
	for (unsigned i = 0; i < MAX_BONDS; i++)
		if (!memcmp(quiet[i].addr, remote, 6)) {
			if (!clear && (int32_t)(quiet[i].until - t) > 0)
				return true;
			memset(&quiet[i], 0, sizeof(quiet[i]));
		}
	return false;
}

static void silence_peer(const uint8_t *remote) {
	uint32_t t = now();
	unsigned slot = 0;
	for (unsigned i = 0; i < MAX_BONDS; i++) {
		if (!memcmp(quiet[i].addr, remote, 6)) {
			slot = i;
			break;
		}
		if (!quiet[i].until || (int32_t)(quiet[i].until - t) <= 0 ||
		    (int32_t)(quiet[i].until - quiet[slot].until) < 0)
			slot = i;
	}
	memcpy(quiet[slot].addr, remote, 6);
	quiet[slot].until = t + 300000u;
}

static bool accept_peer(const uint8_t *remote, bool search) {
	pthread_mutex_lock(&lock);
	if (muted(remote, false)) {
		pthread_mutex_unlock(&lock);
		return false;
	}
	bool accept = snapshot.state == BT_READY && snapshot.link == BT_LISTENING &&
	              (int32_t)(listen_until - now()) > 0 && !memcmp(remote, request.remote, 6);
	struct bond *b = find_bond(remote, false);
	const struct preference *pref = b ? &prefs[b - bonds] : NULL;
	unsigned mode = pref ? last_mode(pref) : BT_PAIR_ONLY;
	bool selected = pref && (pref->selected || (used_modes(pref) & (1u << mode)));
	bool headphones = selected && mode == BT_HEADPHONES;
	if ((idle() || (search && snapshot.state == BT_SCANNING && !next_service.pending)) &&
	    !(headphones && user_ended[b - bonds])) {
		snapshot.state = BT_READY;
		/* Only a saved mode can bypass the service picker. */
		automatic = headphones;
		request.paged = headphones;
		request.incoming = request.unsolicited = !headphones;
		request.mode = BT_PAIR_ONLY;
		request.push_only = false;
		if (headphones) {
			paused[b - bonds] = peer_paused[b - bonds] = false;
			prepare_service(BT_HEADPHONES, "", b);
		} else if (selected && incoming_mode(mode)) {
			prepare_service(mode, "", b);
			request.unsolicited = false;
		}
		memcpy(request.remote, remote, 6);
		address(snapshot.peer, remote);
		snapshot.link_error = 0;
		accept = true;
	}
	if (accept) {
		incoming_kind = device_kind(remote + 6);
		advance_session();
		snapshot.link = BT_CONNECTING;
	}
	pthread_mutex_unlock(&lock);
	return accept;
}

/* Reuse the authenticated pairing ACL. Publish the saved bond immediately
 * and leave the worker available for a queued user action or incoming page. */
bool bt_begin_probe(void) {
	pthread_mutex_lock(&lock);
	struct bond *b = find_bond(request.remote, false);
	bool start = b && snapshot.state == BT_READY && snapshot.link == BT_CONFIGURING &&
	             !(prefs[b - bonds].flags & HEADSET) && !memcmp(b->key, request.key, 16);
	if (start) {
		if (request.incoming)
			address(paired_peer, request.remote);
		probing = true;
		request.mode = BT_PROFILES;
		snapshot.link = BT_DISCONNECTED;
	}
	pthread_mutex_unlock(&lock);
	if (start)
		tell();
	return start;
}

bool bt_defer_page(const uint8_t *addr) {
	pthread_mutex_lock(&lock);
	bool defer = addr[9] == 1 && probing && !next_service.pending && !page_waiting && snapshot.state == BT_READY;
	if (defer) {
		memcpy(deferred_page, addr, sizeof(deferred_page));
		page_waiting = true;
	}
	pthread_mutex_unlock(&lock);
	return defer;
}

/* Caller holds lock. Choosing an incoming service precedes any PIN
 * exchange and can also happen on a connection with a saved key. */
static bool prompt_allowed(void) {
	return snapshot.state == BT_READY && (snapshot.link == BT_CONNECTING || snapshot.link == BT_PAIRING);
}

static void prompt_start(bool pin) {
	pthread_mutex_lock(&lock);
	if (prompt_allowed()) {
		if (!++generation)
			generation++;
		offer_id = generation;
		pin_request = pin;
	}
	pthread_mutex_unlock(&lock);
	tell();
}

void bt_prompt_start(void) {
	prompt_start(false);
}

void bt_pin_start(void) {
	prompt_start(true);
}

bool bluetooth_needs_pin(unsigned id) {
	pthread_mutex_lock(&lock);
	bool needed = id && id == offer_id && pin_request;
	pthread_mutex_unlock(&lock);
	return needed;
}

unsigned bluetooth_offer(char addr[18], bool *paired, bool *enabled) {
	pthread_mutex_lock(&lock);
	*enabled = snapshot.state == BT_READY || snapshot.state == BT_SCANNING || snapshot.state == BT_STARTING;
	unsigned id = prompt_allowed() ? offer_id : 0;
	if (id) {
		memcpy(addr, snapshot.peer, 18);
		*paired = find_bond(request.remote, false) != NULL;
	}
	pthread_mutex_unlock(&lock);
	return id;
}

static bool valid_pin(const char *pin) {
	return pin && strlen(pin) <= 16 && strspn(pin, "0123456789") == strlen(pin);
}

int bluetooth_answer(unsigned id, unsigned mode, const char *pin) {
	pthread_mutex_lock(&lock);
	int rc = 0;
	if (!id || id != offer_id || !prompt_allowed())
		rc = -ENOENT;
	else if (!pin) {
		silence_peer(request.remote);
		clear_offer();
		snapshot.link = BT_DISCONNECTING;
	} else if ((!pin_request && mode != BT_PAIR_ONLY && mode != BT_RECEIVE && !incoming_mode(mode)) ||
	           !valid_pin(pin) || (pin_request && !*pin))
		rc = -EINVAL;
	else if (!find_bond(request.remote, true))
		rc = -ENOSPC;
	else {
		offer_id = 0;
		approved = pin_request ? BT_PAIR_ONLY : mode;
		memcpy(offer_pin, pin, strlen(pin) + 1);
	}
	unlock_and_wake();
	return rc;
}

static void prepare_service(unsigned mode, const char *pin, const struct bond *b) {
	request.push_only = mode == BT_RECEIVE;
	request.mode = request.push_only ? BT_BROWSE : mode;
	request.preferred = b ? codec_choice(&prefs[b - bonds]) : 0;
	request.bonded = b && !*pin;
	if (request.bonded)
		memcpy(request.key, b->key, sizeof(request.key));
	memcpy(request.pin, pin, strlen(pin) + 1);
	memset(&pad, 0, sizeof(pad));
	pad.head = 1;
	listen_until = now() + 5 * 60 * 1000;
}

bool bt_prompt_take(void) {
	pthread_mutex_lock(&lock);
	bool ready = approved && prompt_allowed();
	if (ready) {
		if (pin_request)
			memcpy(request.pin, offer_pin, sizeof(request.pin));
		else {
			struct bond *b = find_bond(request.remote, false);
			select_incoming(b, approved);
			prepare_service(approved, offer_pin, b);
			request.unsolicited = false;
		}
		clear_offer();
	}
	pthread_mutex_unlock(&lock);
	return ready;
}

static void expire_listener(void) {
	pthread_mutex_lock(&lock);
	if (snapshot.link == BT_LISTENING && (int32_t)(now() - listen_until) >= 0) {
		memset(request.pin, 0, sizeof(request.pin));
		request.incoming = false;
		request.bonded = false;
		memset(request.key, 0, sizeof(request.key));
		snapshot.link = BT_DISCONNECTED;
	}
	pthread_mutex_unlock(&lock);
}

static int refuse_page(const uint8_t *remote) {
	uint8_t reject[] = {1, 0x0a, 0x04, 7, 0, 0, 0, 0, 0, 0, 0x0f};
	memcpy(reject + 4, remote, 6);
	return platform_bt_write(reject, sizeof(reject));
}

enum reception { RX_COMMAND, RX_IDLE, RX_SEARCH };

/* The rest of an ACL frame after its type and handle. Outside a link it is a late one of the link
   that ended: bt_link_run() waits only so long for the disconnection. */
static int drop_acl(uint32_t deadline, bool closing) {
	uint8_t part[64], len[2] = {0};
	int rc = read_bytes(len, sizeof(len), deadline, closing);
	size_t left = len[0] | (size_t)len[1] << 8;
	while (!rc && left) {
		size_t n = left < sizeof(part) ? left : sizeof(part);
		rc = read_bytes(part, n, deadline, closing);
		left -= n;
	}
	return rc;
}

static int receive(struct packet *p, uint32_t deadline, bool closing, enum reception kind) {
	uint8_t h[3];
	int rc;
again:
	/* Only interrupt discovery between complete H4 frames. */
	if (kind == RX_SEARCH) {
		for (;;) {
			pthread_mutex_lock(&lock);
			bool stop = stop_search || snapshot.state == BT_STOPPING;
			pthread_mutex_unlock(&lock);
			if (stop)
				return -EINTR;
			rc = platform_bt_read(h, 1);
			if (rc < 0)
				return rc;
			if (rc)
				break;
			if ((int32_t)(now() - deadline) >= 0)
				return -ETIMEDOUT;
			platform_bt_wait(1, 20);
		}
	} else if (kind == RX_IDLE) {
		rc = platform_bt_read(h, 1);
		if (rc <= 0)
			return rc < 0 ? rc : -EAGAIN;
	}
	unsigned have = kind != RX_COMMAND;
	rc = read_bytes(h + have, sizeof(h) - have, deadline, closing);
	if (rc)
		return rc;
	if (h[0] == 2) {
		rc = drop_acl(deadline, closing);
		if (rc)
			return rc;
		if (kind == RX_IDLE)
			return -EAGAIN;
		goto again;
	}
	if (h[0] != 4) {
		uint8_t more[16];
		int n = platform_bt_read(more, sizeof(more));
		printf("bluetooth: not an H4 event: %02x %02x %02x +", h[0], h[1], h[2]);
		for (int i = 0; i < n; i++)
			printf(" %02x", more[i]);
		printf("\n");
		return -EPROTO;
	}
	p->event = h[1];
	p->len = h[2];
	rc = read_bytes(p->data, p->len, deadline, closing);
	if (!rc && p->event == CONNECTION_REQUEST && p->len == 10) {
		if (kind != RX_COMMAND && p->data[9] == 1 && accept_peer(p->data, kind == RX_SEARCH))
			return 0;
		rc = refuse_page(p->data);
	}
	return rc;
}

static int command_within(unsigned op, const uint8_t *params, uint8_t len, struct packet *reply,
        unsigned timeout_ms) {
	uint8_t cmd[259] = {1, op & 255, op >> 8, len};
	if (len)
		memcpy(cmd + 4, params, len);
	int rc = platform_bt_write(cmd, 4u + len);
	bool closing = op == WRITE_SCAN && params[0] == 0;
	uint32_t deadline = now() + (closing ? 300 : timeout_ms);
	while (!rc) {
		rc = receive(reply, deadline, closing, RX_COMMAND);
		if (rc)
			break;
		bool status = reply->event == STATUS;
		if (!status && reply->event != COMPLETE)
			continue;
		if (reply->len < 4) {
			printf("bluetooth: cmd %04x short event %u len %u\n", op, reply->event, reply->len);
			return -EPROTO;
		}
		const uint8_t *a = reply->data + (status ? 2 : 1);
		if ((a[0] | ((unsigned)a[1] << 8)) == op) {
			uint8_t code = reply->data[status ? 0 : 3];
			if (code)
				printf("bluetooth: cmd %04x %s hci status 0x%02x\n", op,
				       status ? "command-status" : "complete", code);
			return code ? -EIO : 0;
		}
		if (!closing) /* a page or a search ends with the radio */
			printf("bluetooth: cmd %04x got reply for %04x\n", op, a[0] | ((unsigned)a[1] << 8));
	}
	if (rc)
		printf("bluetooth: cmd %04x failed %d\n", op, rc);
	return rc;
}

static int command(unsigned op, const uint8_t *params, uint8_t len, struct packet *reply) {
	return command_within(op, params, len, reply, COMMAND_MS);
}

/* Informational: a controller that refuses it still starts. */
static void version(char *out, size_t size) {
	struct packet p;
	snprintf(out, size, "unknown");
	if (command_within(READ_VERSION, NULL, 0, &p, VERSION_MS) || p.event != COMPLETE || p.len != 12)
		return;
	const uint8_t *v = p.data + 4;
	snprintf(out, size, "hci=%u rev=0x%04x lmp=%u sub=0x%04x mfr=%u", v[0], v[1] | v[2] << 8, v[3],
	         v[6] | v[7] << 8, v[4] | v[5] << 8);
}

/* The board's name in capitals: the local name is "FW89 <EL71|E71|S75|...>". */
static const char *local_name(const char *board) {
	static char name[8];
	for (size_t i = 0; i < sizeof(name) - 1 && board[i]; i++)
		name[i] = (char)(board[i] >= 'a' && board[i] <= 'z' ? board[i] - 'a' + 'A' : board[i]);
	name[strlen(board) < sizeof(name) - 1 ? strlen(board) : sizeof(name) - 1] = '\0';
	return name;
}

/* Logs one line with the result, for the release image's dmesg.log. */
static int switch_baud(unsigned baud) {
	struct packet p;
	uint8_t rate[] = {baud, baud >> 8, baud >> 16, baud >> 24};
	int rc = command(UPDATE_BAUD, rate, sizeof(rate), &p);
	if (rc)
		return rc;
	if (p.event != COMPLETE || p.len != 4)
		return -EPROTO;
	rc = platform_bt_set_baud(baud);
	/* The controller changes its own rate only after its reply. On the owner's S75 a command sent
	 * at once was lost in 12 of 19 starts. */
	if (!rc)
		usleep(BAUD_SETTLE_MS * 1000u);
	return rc;
}

static int benchmark(unsigned baud) {
	struct packet p;
	uint8_t pattern[248];
	unsigned start = now();
	for (unsigned i = 0; i < 32; i++) {
		for (unsigned j = 0; j < sizeof(pattern); j++)
			pattern[j] = 'A' + (i + j) % 26;
		int rc = command(WRITE_NAME, pattern, sizeof(pattern), &p);
		if (!rc)
			rc = command(READ_NAME, NULL, 0, &p);
		if (rc)
			return rc;
		if (p.event != COMPLETE || p.len != 252 || memcmp(p.data + 4, pattern, sizeof(pattern)))
			return -EPROTO;
	}
	printf("bluetooth: benchmark baud=%u bytes=%u ms=%u\n", baud, 32u * 2 * 248, (unsigned)(now() - start));
	return 0;
}

static const uint8_t phone_class[] = {4, 2, 0x12}; /* a phone with Object Transfer and Networking */
static const uint8_t gamepad_class[] = {8, 5, 0};

#define LOCAL_FILE PAN_FILE ".identity"
static struct identity {
	char name[64];
	uint8_t hidden;
} identity;
static bool dirty_identity;

static bool identity_valid(const char *path, void *ctx) {
	struct identity next;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	bool valid = read(fd, &next, sizeof(next)) == sizeof(next) && !next.name[63] && next.hidden <= 1;
	close(fd);
	if (valid && ctx)
		*(struct identity *)ctx = next;
	return valid;
}

static void read_identity(void) {
	memset(&identity, 0, sizeof(identity));
	safefile_recover(LOCAL_FILE, identity_valid, NULL);
	identity_valid(LOCAL_FILE, &identity);
}

static void identity_name(char *name, size_t size) {
	if (identity.name[0])
		snprintf(name, size, "%s", identity.name);
	else
		snprintf(name, size, "FW89 %s", local_name(platform_board_name()));
}

int bluetooth_local(char name[64], const char *set, int visible) {
	if ((set && (strlen(set) >= sizeof(identity.name) || strpbrk(set, "\r\n") ||
	    (*set && strspn(set, " \t") == strlen(set)))) || visible < -1 || visible > 1)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	int rc = 0;
	if (set || visible >= 0) {
		struct identity next = identity;
		if (set) {
			memset(next.name, 0, sizeof(next.name));
			strcpy(next.name, set);
		}
		if (visible >= 0)
			next.hidden = !visible;
		safefile_mkdirs(FW89_VAR_SETTINGS);
		rc = safefile_replace(LOCAL_FILE, &next, sizeof(next));
		if (!rc) {
			identity = next;
			dirty_identity = true;
		}
	}
	if (name)
		identity_name(name, 64);
	if (!rc)
		rc = !identity.hidden;
	unlock_and_wake();
	return rc;
}

static bool script_failed; /* since power-on: the next try goes without it */

/* TI's service pack and the stock's radio settings (doc/hw/bluetooth.md, "Service pack"). An error
 * between the locks can leave half a pack in the controller: it needs a reset. */
static int send_script(void) {
	size_t size;
	const uint8_t *p = platform_bt_script(&size), *end = p + size;
	if (!p || script_failed) {
		printf("bluetooth: service pack %s\n", p ? "left out, it failed" : "none in this build");
		return 0;
	}
	struct packet r;
	uint32_t start = now();
	unsigned sent = 0, refused = 0;
	bool locked = false;
	while (p < end) {
		unsigned op = p[0] | p[1] << 8;
		int rc = command(op, p + 3, p[2], &r);
		if (rc == -EIO && op == START_LOCK) {
			puts("bluetooth: the service pack is for another controller version");
			return 0;
		}
		if (rc && (rc != -EIO || locked)) {
			printf("bluetooth: service pack failed at command %u, %d\n", sent, rc);
			script_failed = true;
			return rc;
		}
		refused += rc != 0;
		locked = op == START_LOCK || (locked && op != STOP_LOCK);
		sent++;
		p += 3 + p[2];
	}
	unsigned ms = now() - start;
	bool known = !command(READ_PATCH, NULL, 0, &r) && r.event == COMPLETE && r.len >= 10;
	const uint8_t *v = r.data + 4;
	printf("bluetooth: service pack commands=%u refused=%u ms=%u traps=%03x version=%u.%u package=%u build=%u\n",
	       sent, refused, ms, known ? v[0] | v[1] << 8 : 0, known ? v[2] : 0, known ? v[3] : 0,
	       known ? v[4] : 0, known ? v[5] : 0);
	return 0;
}

static bool address_failed; /* since power-on: the next try goes without it */

/* The stock gives the controller the phone's factory address at each start (doc/hw/bluetooth.md,
 * "Factory address"). *source tells the log whose address is in use, never the address itself. */
static int send_address(const char **source) {
	uint8_t factory[6], address[6];
	struct packet r;
	*source = "controller";
	if (address_failed || !platform_bt_address(factory))
		return 0;
	for (unsigned i = 0; i < sizeof(address); i++)
		address[i] = factory[5 - i];
	int rc = command(READ_ADDRESS, NULL, 0, &r);
	if (rc)
		return rc == -EIO ? 0 : rc;
	if (r.event != COMPLETE || r.len != 10)
		return -EPROTO;
	bool same = !memcmp(r.data + 4, address, sizeof(address));
	if (!same) {
		rc = command(WRITE_ADDRESS, address, sizeof(address), &r);
		address_failed = rc && rc != -EIO;
		if (rc)
			return address_failed ? rc : 0;
	}
	printf("bluetooth: factory address, the controller had %s\n", same ? "the same" : "another");
	*source = "factory";
	return 0;
}

/* After the service pack, as the stock: the ROM has six buffers of 339 bytes. */
static int read_buffers(void) {
	struct packet r;
	request.acl_size = request.acl_packets = 0;
	int rc = command(READ_BUFFERS, NULL, 0, &r);
	if (rc)
		return rc == -EIO ? 0 : rc;
	if (r.event != COMPLETE || r.len != 11)
		return -EPROTO;
	unsigned size = r.data[4] | r.data[5] << 8, packets = r.data[7] | r.data[8] << 8;
	printf("bluetooth: buffers %u of %u bytes\n", packets, size);
	if (size >= 27 && packets) {
		request.acl_size = size;
		request.acl_packets = packets;
	}
	return 0;
}

/* The SGOLD phones' controller, once it has its configuration; version 0: it hasn't, or the phone
 * has the BRF6150. */
static struct bluemoon bluemoon;
static struct platform_bluemoon bluemoon_config;

static bool stopping(void) {
	return state() == BT_STOPPING;
}

static int setup(unsigned baud, bool probe) {
	struct packet p;
	const bool moon = bluemoon.version != 0;
	static uint8_t name[248];
	uint8_t inquiry_scan;
	const char *step = "hci-reset";
	char addr[18] = "", ver[64] = "";
	const char *source = "";
	pthread_mutex_lock(&lock);
	read_identity();
	memset(name, 0, sizeof(name));
	identity_name((char *)name, sizeof(name));
	inquiry_scan = identity.hidden ? 2 : 3;
	dirty_identity = false;
	pthread_mutex_unlock(&lock);
	int rc = command(RESET, NULL, 0, &p);
	printf("bluetooth: hci reset %d\n", rc);
	if (!rc && moon) {
		step = "bluemoon";
		rc = bluemoon_tune(&bluemoon_config, stopping);
		source = "factory";
	}
	if (!rc && baud != RESET_BAUD && !moon) {
		step = "baud";
		rc = switch_baud(baud);
	}
	if (!rc && probe) {
		step = "benchmark";
		rc = benchmark(baud);
	}
	if (!rc && !moon) {
		step = "service-pack";
		rc = send_script();
	}
	if (!rc && !moon) {
		step = "factory-address";
		rc = send_address(&source);
	}
	if (!rc) {
		step = "read-buffers";
		rc = read_buffers();
	}
	if (!rc) {
		version(ver, sizeof(ver));
		step = "read-address";
		rc = command(READ_ADDRESS, NULL, 0, &p);
	}
	if (!rc && (p.event != COMPLETE || p.len != 10)) {
		printf("bluetooth: read address event %u len %u\n", p.event, p.len);
		rc = -EPROTO;
	}
	if (!rc) {
		address(addr, p.data + 4);
		pthread_mutex_lock(&lock);
		memcpy(snapshot.address, addr, sizeof(addr));
		memcpy(request.local, p.data + 4, 6);
		pthread_mutex_unlock(&lock);
		step = "write-name";
		rc = command(WRITE_NAME, name, sizeof(name), &p);
	}
	if (!rc) {
		step = "write-class";
		rc = command(WRITE_CLASS, phone_class, sizeof(phone_class), &p);
	}
	if (!rc) {
		/* Listen for inquiries for 11.25 ms every 640 ms. A controller that
		 * declines custom timing can still use its default scan interval. */
		const uint8_t activity[] = {0, 4, 0x12, 0};
		step = "inquiry-activity";
		rc = command(INQUIRY_ACTIVITY, activity, sizeof(activity), &p);
		if (rc == -EIO)
			rc = 0;
	}
	if (!rc) {
		/* 10 s in slots of 0.625 ms, as the stock; the controller's own 5.12 s miss a device
		 * that listens rarely. */
		const uint8_t timeout[] = {0x80, 0x3e};
		step = "page-timeout";
		rc = command(WRITE_PAGE_TIMEOUT, timeout, sizeof(timeout), &p);
		if (rc == -EIO)
			rc = 0;
	}
	if (!rc) {
		step = "write-scan";
		rc = command(WRITE_SCAN, &inquiry_scan, 1, &p);
	}
	const char *sleep = "-";
	request.may_sleep = request.kept_awake = false;
	if (!rc && !moon) {
		/* The stock's own setting: sleep and deep sleep on. Without it the phone can't sleep
		 * either (doc/hw/bluetooth.md, "Controller sleep"), but Bluetooth works. */
		const uint8_t on[] = {1, 1};
		int err = command(SLEEP_MODE, on, sizeof(on), &p);
		request.may_sleep = !err;
		sleep = !err ? "on" : err == -EIO ? "refused" : "failed";
		if (err != -EIO && err != -ETIMEDOUT) {
			step = "sleep-mode";
			rc = err;
		}
	}
	printf("bluetooth: setup %d\n", rc);
	if (rc)
		printf("bluetooth: start failed board=%s step=%s error=%d\n", platform_board_name(), step, rc);
	else {
		pthread_mutex_lock(&lock);
		active_baud = baud;
		pthread_mutex_unlock(&lock);
		printf("bluetooth: controller ready board=%s address=%s %s baud=%u sleep=%s\n",
		       platform_board_name(), source, ver, baud, sleep);
	}
	return rc;
}

static int cancel_search(const uint8_t *addr) {
	struct packet p;
	int rc = command(addr ? CANCEL_NAME : CANCEL_INQUIRY, addr, addr ? 6 : 0, &p);
	/* The controller may have finished just before our cancel. */
	return rc == -EIO ? 0 : rc;
}

/* Called with lock held. A failed or blank reply must not erase a usable name. */
static void save_name(const uint8_t *remote, const uint8_t *data, size_t len) {
	char name[sizeof(devices[0].name)] = {0};
	size_t n = 0;
	while (n < sizeof(name) - 1 && n < len && data[n]) {
		uint8_t c = data[n];
		name[n++] = c < 32 || c == 127 ? ' ' : (char)c;
	}
	/* Back up to the start of a UTF-8 character cut by the byte limit. */
	while (n && n < len && (data[n] & 0xc0) == 0x80)
		n--;
	while (n && name[n - 1] == ' ')
		n--;
	if (!n)
		return;
	memset(name + n, 0, sizeof(name) - n);
	for (unsigned j = 0; j < device_count; j++)
		if (!memcmp(detected[j], remote, 6))
			memcpy(devices[j].name, name, sizeof(name));
	struct bond *b = find_bond(remote, false);
	if (b && strcmp(prefs[b - bonds].name, name)) {
		struct preference p = preference(b - bonds);
		memcpy(p.name, name, sizeof(name));
		if (store_pref(b - bonds, &p))
			puts("bluetooth: cannot save device name");
	}
}

bool bt_name_missing(void) {
	pthread_mutex_lock(&lock);
	struct bond *b = find_bond(request.remote, false);
	bool missing = !b || !prefs[b - bonds].name[0];
	for (unsigned i = 0; missing && i < device_count; i++)
		if (!memcmp(detected[i], request.remote, 6) && devices[i].name[0])
			missing = false;
	pthread_mutex_unlock(&lock);
	return missing;
}

void bt_name_received(const uint8_t *name, size_t len) {
	pthread_mutex_lock(&lock);
	save_name(request.remote, name, len);
	pthread_mutex_unlock(&lock);
}

static void found(const struct packet *p) {
	/* Standard results have three repetition/reserved bytes. RSSI replaces one. */
	unsigned stride = p->event == EXTENDED_RESULT ? 254 : 14;
	if (!p->len || 1u + p->data[0] * stride != p->len)
		return;
	for (unsigned i = 0; i < p->data[0]; i++) {
		const uint8_t *r = p->data + 1 + i * stride;
		pthread_mutex_lock(&lock);
		unsigned j = 0;
		while (j < device_count && memcmp(detected[j], r, 6))
			j++;
		struct page_scan scan = {.repetition = r[6] < 3 ? r[6] : 1};
		memcpy(scan.clock, r + (p->event == RESULT ? 12 : 11), 2);
		if (j < seen) {
			page_scans[j] = scan;
		} else if (seen < BT_DEVICES) {
			/* Keep the current inquiry first, then earlier results in
			 * recency order. Evict only the oldest when full. */
			struct bt_device saved_device = {0};
			if (j < device_count)
				saved_device = devices[j];
			else if (device_count < BT_DEVICES)
				device_count++;
			else
				j--;
			unsigned n = seen++;
			memmove(devices + n + 1, devices + n, (j - n) * sizeof(*devices));
			memmove(detected + n + 1, detected + n, (j - n) * sizeof(*detected));
			memmove(category + n + 1, category + n, j - n);
			memmove(page_scans + n + 1, page_scans + n, (j - n) * sizeof(*page_scans));
			const uint8_t *cod = r + (p->event == RESULT ? 9 : 8);
			category[n] = device_kind(cod);
			devices[n] = saved_device;
			page_scans[n] = scan;
			address(devices[n].address, r);
			memcpy(detected[n], r, 6);
		}
		/* Extended inquiry results can include a complete local name,
		 * even in a later report for an already listed address. */
		if (p->event == EXTENDED_RESULT && j < device_count) {
			for (unsigned off = 14; off < stride && r[off]; off += 1u + r[off]) {
				if (off + r[off] >= stride)
					break;
				if (r[off + 1] == 0x09) {
					save_name(r, r + off + 2, r[off] - 1);
					break;
				}
			}
		}
		pthread_mutex_unlock(&lock);
	}
}

static int resolve(unsigned i, uint32_t until) {
	uint8_t req[10];
	pthread_mutex_lock(&lock);
	memcpy(req, detected[i], 6);
	req[6] = page_scans[i].repetition;
	req[7] = 0;
	req[8] = page_scans[i].clock[0];
	req[9] = page_scans[i].clock[1] | 0x80;
	pthread_mutex_unlock(&lock);
	struct packet p;
	int rc = command(REMOTE_NAME, req, sizeof(req), &p);
	if (rc == -EIO)
		return 0; /* Controller declined the lookup. Keep the address. */
	uint32_t deadline = now() + 6500;
	if ((int32_t)(deadline - until) > 0)
		deadline = until;
	while (!rc) {
		rc = receive(&p, deadline, false, RX_SEARCH);
		if (rc == -EINTR || rc == -ETIMEDOUT ||
		    (!rc && p.event == CONNECTION_REQUEST && pending()))
			return cancel_search(req);
		if (rc || p.event != NAME_DONE || p.len < 7 || memcmp(p.data + 1, req, 6))
			continue;
		if (p.data[0])
			return 0;
		pthread_mutex_lock(&lock);
		save_name(req, p.data + 7, p.len - 7);
		pthread_mutex_unlock(&lock);
		break;
	}
	return rc;
}

static int inquiry(unsigned *cursor) {
	/* Repeat searches get twice as many 1.28 s inquiry periods. */
	uint8_t periods = searched ? 16 : 8;
	searched = true;
	const uint8_t giac[] = {0x33, 0x8b, 0x9e, periods, 0};
	struct packet p;
	int rc = command(INQUIRY, giac, sizeof(giac), &p);
	uint32_t deadline = now() + periods * 1280u + 4000;
	while (!rc) {
		rc = receive(&p, deadline, false, RX_SEARCH);
		if (rc == -EINTR || (!rc && p.event == CONNECTION_REQUEST && pending()))
			return cancel_search(NULL);
		if (rc == -ETIMEDOUT) {
			puts("bluetooth: the inquiry did not end");
			rc = cancel_search(NULL);
			return rc ? rc : -EAGAIN;
		}
		if (rc)
			break;
		if (p.event == RESULT || p.event == RESULT_RSSI || p.event == EXTENDED_RESULT)
			found(&p);
		if (p.event == INQUIRY_DONE) {
			if (p.len != 1 || p.data[0]) {
				printf("bluetooth: inquiry ended len %u status 0x%02x\n", p.len, p.data[0]);
				return -EAGAIN;
			}
			pthread_mutex_lock(&lock);
			unsigned count = seen;
			pthread_mutex_unlock(&lock);
			printf("bluetooth: inquiry found %u\n", count);
			/* A missing peer must not tie up Settings for minutes. */
			uint32_t until = now() + 10000;
			for (unsigned n = 0; n < count && (int32_t)(until - now()) > 0; n++) {
				unsigned i = *cursor;
				*cursor = (i + 1) % count;
				pthread_mutex_lock(&lock);
				bool stop = stop_search || snapshot.state != BT_SCANNING;
				bool named = devices[i].name[0];
				pthread_mutex_unlock(&lock);
				if (stop)
					break;
				if (named)
					continue;
				rc = resolve(i, until);
				if (rc)
					break;
			}
			break;
		}
	}
	return rc;
}

/* A search the controller gave up is tried again after a pause, and costs only the search. */
static int discover(void) {
	unsigned cursor = 0, failed = 0;
	for (;;) {
		int rc = inquiry(&cursor);
		if (rc == -EAGAIN) {
			if (++failed == SEARCH_TRIES)
				return 0;
			struct packet p;
			uint32_t deadline = now() + SEARCH_RETRY_MS;
			do
				rc = receive(&p, deadline, false, RX_SEARCH);
			while (!rc && state() == BT_SCANNING);
			if (rc != -ETIMEDOUT)
				return rc == -EINTR ? 0 : rc;
			continue;
		}
		failed = 0;
		pthread_mutex_lock(&lock);
		bool again = continuous && !stop_search && snapshot.state == BT_SCANNING;
		pthread_mutex_unlock(&lock);
		if (rc || !again)
			return rc;
	}
}

/* Only the H4 worker changes the advertised class. Keep receiving pages
 * while the controller applies the change, including a page from Android. */
static int advertise(unsigned *advertised) {
	pthread_mutex_lock(&lock);
	unsigned mode = snapshot.link == BT_LISTENING &&
	                (request.mode == BT_GAMEPAD || request.mode == BT_SPEAKER) ? request.mode : 0;
	pthread_mutex_unlock(&lock);
	if (mode == *advertised)
		return 0;
	uint8_t packet[] = {1, WRITE_CLASS & 255, WRITE_CLASS >> 8, 3, 0, 0, 0};
	static const uint8_t speaker_class[] = {0x14, 4, 0x34}; /* loudspeaker, rendering, transfer, audio */
	memcpy(packet + 4, mode == BT_SPEAKER ? speaker_class :
	                   mode == BT_GAMEPAD ? gamepad_class : phone_class, 3);
	*advertised = mode;
	return platform_bt_write(packet, sizeof(packet));
}

/* A device that a search found answers a page sooner with what the search learned. */
static void set_page_scan(void) {
	request.repetition = request.clock = 0;
	pthread_mutex_lock(&lock);
	for (unsigned i = 0; i < device_count; i++)
		if (!memcmp(detected[i], request.remote, 6)) {
			request.repetition = page_scans[i].repetition;
			request.clock = 0x8000 | page_scans[i].clock[0] | page_scans[i].clock[1] << 8;
		}
	pthread_mutex_unlock(&lock);
}

static bool outgoing(unsigned i) {
	const struct preference *p = prefs + i;
	return bonds[i].version == 1 && !memcmp(bonds[i].local, request.local, 6) &&
	       !paused[i] && !peer_paused[i] && !(p->flags & AUTO_DISABLED) && p->used &&
	       (p->last == BT_JOIN || p->last == BT_HEADPHONES);
}

/* One ACL. Try each eligible device once before retrying an absent peer.
 * No repeated inquiry is necessary for a known Classic address. */
static void reconnect(void) {
	pthread_mutex_lock(&lock);
	if (idle() && !benchmark_baud) {
		uint32_t t = now();
		unsigned best = MAX_BONDS;
		for (unsigned i = 0; i < MAX_BONDS; i++) {
			if (!outgoing(i) || (retry_at[i] && (int32_t)(t - retry_at[i]) < 0))
				continue;
			if (best == MAX_BONDS || prefs[i].order > prefs[best].order)
				best = i;
		}
		if (best < MAX_BONDS) {
			struct bond *b = bonds + best;
			advance_session();
			prepare_service(prefs[best].last, "", b);
			memcpy(request.remote, b->remote, 6);
			address(snapshot.peer, request.remote);
			request.incoming = request.unsolicited = false;
			automatic = true;
			snapshot.link_error = 0;
			snapshot.link = BT_CONNECTING;
		}
	}
	pthread_mutex_unlock(&lock);
}

void bluetooth_screen_on(void) {
	pthread_mutex_lock(&lock);
	bool due = false;
	if (idle())
		for (unsigned i = 0; i < MAX_BONDS; i++)
			if (misses[i] && outgoing(i)) {
				retry_at[i] = now();
				due = true;
			}
	if (due)
		unlock_and_wake();
	else
		pthread_mutex_unlock(&lock);
}

/* How long the idle worker may wait for the controller: until the listener ends or the next
 * outgoing attempt. Anything else comes with unlock_and_wake(). */
static unsigned idle_wait(void) {
	pthread_mutex_lock(&lock);
	uint32_t t = now();
	/* A command's wait may have taken the wake-up of a request that came meanwhile. */
	int32_t wait = asked ? 0 : IDLE_WAIT_MS;
	if (snapshot.link == BT_LISTENING && (int32_t)(listen_until - t) < wait)
		wait = (int32_t)(listen_until - t);
	if (idle() && !benchmark_baud)
		for (unsigned i = 0; i < MAX_BONDS; i++)
			if (outgoing(i) && (int32_t)(retry_at[i] - t) < wait)
				wait = (int32_t)(retry_at[i] - t);
	pthread_mutex_unlock(&lock);
	return wait > 1 ? (unsigned)wait : 1;
}

/* A failed rate switch can leave the two UARTs out of sync. Reset
 * both ends before falling back. Trials never change the boot rate. */
static int open_transport(unsigned baud, bool verify) {
	int rc = platform_bt_open();
	if (rc) {
		printf("bluetooth: start failed board=%s step=transport error=%d\n", platform_board_name(), rc);
		return rc;
	}
	return setup(baud, verify);
}

/* FC1E changes both ends of the UART. Only edit the RAM copy of block 218. */
static int start_bluemoon(unsigned trial) {
	struct platform_bluemoon factory = bluemoon_config;
	if (trial) {
		bluemoon_config.baud = trial;
		bluemoon_config.uart[10] = trial == 460800 ? 0x1b : trial == 230400 ? 0x37 : 0x70;
	}
	int rc = -EIO;
	for (unsigned i = 0; i < BLUEMOON_TRIES && rc && state() != BT_STOPPING; i++) {
		rc = platform_bt_open();
		if (rc) {
			printf("bluetooth: start failed board=%s step=transport error=%d\n", platform_board_name(), rc);
			return rc;
		}
		rc = bluemoon_start(&bluemoon_config, stopping, &bluemoon);
		if (!rc)
			rc = setup(bluemoon.baud, trial != 0);
		if (rc)
			platform_bt_close();
		if (rc && trial && i + 1 >= BLUEMOON_TRIES - 2) {
			printf("bluetooth: trial baud=%u failed, restoring %u\n", trial, factory.baud);
			bluemoon_config = factory;
			trial = 0;
		}
	}
	return rc;
}

static int start_transport(unsigned trial) {
	bluemoon.version = 0;
	int moon = platform_bt_bluemoon(&bluemoon_config);
	if (!moon)
		return start_bluemoon(trial);
	if (moon != -ENODEV) {
		printf("bluetooth: no usable bluemoon configuration in the EEPROM (%d)\n", moon);
		return moon;
	}
	if (trial) {
		int rc = open_transport(trial, true);
		if (!rc || state() == BT_STOPPING)
			return rc;
		printf("bluetooth: trial baud=%u failed, restoring default\n", trial);
		platform_bt_close();
	}
	script_failed = false;
	int rc = open_transport(DEFAULT_BAUD, false);
	if (script_failed && state() != BT_STOPPING) {
		puts("bluetooth: retry after reset without the service pack");
		platform_bt_close();
		rc = open_transport(DEFAULT_BAUD, false);
	}
	if (rc && state() != BT_STOPPING) {
		puts("bluetooth: retry after reset at 921600");
		platform_bt_close();
		rc = open_transport(SAFE_BAUD, false);
	}
	if (rc && state() != BT_STOPPING) {
		puts("bluetooth: retry after reset at 115200");
		platform_bt_close();
		rc = open_transport(RESET_BAUD, false);
	}
	return rc;
}

static void *worker(void *arg) {
	(void)arg;
#ifdef __NuttX__
	pthread_setname_np(pthread_self(), "bluetooth");
#endif
	printf("bluetooth: power on\n");
	unsigned advertised = 0;
	unsigned restarts = 0; /* a BlueMoon has no lower rate to fall back to */
	int rc = benchmark_baud ? open_transport(benchmark_baud, true) : start_transport(0);
	while (!rc) {
		pthread_mutex_lock(&lock);
		if (snapshot.state != BT_STOPPING) {
			if (restore && !memcmp(saved.local, request.local, 6)) {
				/* Migrate the old single PAN preference on first boot. */
				struct bond *b = find_bond(saved.remote, true);
				if (b && (!b->version || !memcmp(b->key, saved.key, 16)) &&
				    !used_modes(&prefs[b - bonds]) && !save_bond(b, &saved)) {
					struct preference p = preference(b - bonds);
					p.used = 1u << BT_JOIN;
					p.order = ++order;
					store_pref(b - bonds, &p);
				}
			}
			if (snapshot.state == BT_SCANNING)
				for (unsigned i = 0; i < seen; i++) {
					struct bond *b = find_bond(detected[i], false);
					if (b) {
						retry_at[b - bonds] = 0;
						misses[b - bonds] = 0;
					}
				}
			restore = false;
			snapshot.state = BT_READY;
			if (next_service.pending)
				start_next("");
		}
		pthread_mutex_unlock(&lock);
		while (state() == BT_READY) {
			pthread_mutex_lock(&lock);
			asked = false;
			pthread_mutex_unlock(&lock);
			expire_listener();
			reconnect();
			if (pending()) {
				request.established = request.peer_closed = false;
				request.encrypted = request.served = false;
				set_page_scan();
				int result = bt_link_run(&request);
				if (request.kept_awake && state() == BT_READY) {
					/* The peer may page again at once, and command() would reject it. The
					 * loop below takes the answer. */
					const uint8_t on[] = {1, SLEEP_MODE & 255, SLEEP_MODE >> 8, 2, 1, 1};
					request.kept_awake = false;
					platform_bt_write(on, sizeof(on));
				}
				pthread_mutex_lock(&lock);
				stop_ssh();
				clear_password();
				clear_offer();
				if (request.unsolicited) {
					request.unsolicited = false;
					result = 0;
				}
				bool called = request.calling;
				request.calling = false;
				if (called && !request.served && result != -EACCES && !next_service.pending &&
				        snapshot.link != BT_DISCONNECTING && snapshot.state == BT_READY) {
					request.incoming = true;
					request.paged = false;
					listen_until = now() + 5 * 60 * 1000;
					snapshot.link = BT_LISTENING;
					pthread_mutex_unlock(&lock);
					continue;
				}
				if (!probing && request.incoming && result == -ECONNRESET) {
					/* Desktop pairing and SDP may use a separate ACL. Never
					 * extend the window or reuse a PIN on reconnection. */
					if (request.mode != BT_PAIR_ONLY && request.encrypted && request.bonded && !request.served &&
					    snapshot.link != BT_DISCONNECTING && snapshot.state == BT_READY &&
					    (int32_t)(listen_until - now()) > 0) {
						memset(request.pin, 0, sizeof(request.pin));
						snapshot.link = BT_LISTENING;
						pthread_mutex_unlock(&lock);
						continue;
					}
					result = 0;
				}
				struct bond *b = find_bond(request.remote, false);
				if (b && request.established && request.peer_closed && snapshot.link != BT_DISCONNECTING) {
					/* Only suppress outgoing background pages until the next power cycle. */
					peer_paused[b - bonds] = true;
					if (result == -ECONNRESET)
						result = 0;
				}
				if (b && request.incoming && request.mode == BT_PAIR_ONLY && request.encrypted &&
				    !result && snapshot.link != BT_DISCONNECTING && !memcmp(b->key, request.key, 16))
					address(paired_peer, request.remote);
				if (b && request.mode == BT_PROFILES && !result && request.served) {
					struct preference p = preference(b - bonds);
					p.reported = (request.profiles & ~SBC_HIGH) | (p.reported & SBC_HIGH);
					p.speaker_reported = !!(request.profiles & (1u << BT_SPEAKER));
					p.flags &= ~(PUSH_SUPPORTED | PUSH_UNSUPPORTED);
					if (request.profiles & BT_HAS_PUSH)
						p.flags |= PUSH_SUPPORTED;
					result = store_pref(b - bonds, &p);
				}
				if (probing) {
					probing = false;
					request.mode = BT_PAIR_ONLY;
					result = 0;
				}
				if (request.mode == BT_PUSH) {
					if (b && (request.served || result == -ENOTSUP)) {
						struct preference p = preference(b - bonds);
						p.flags &= ~(PUSH_SUPPORTED | PUSH_UNSUPPORTED);
						p.flags |= request.served ? PUSH_SUPPORTED : PUSH_UNSUPPORTED;
						store_pref(b - bonds, &p);
					}
					transfer_result = request.served ? 100 : result ? result : -ECANCELED;
					request.path[0] = 0;
					result = 0;
				} else if (b && !request.incoming && request.mode != BT_PROFILES) {
					unsigned i = b - bonds;
					if (result == -EACCES || (!automatic && result && snapshot.link != BT_CONNECTED))
						paused[i] = true;
					/* Leave the single slot free longer after repeated misses.
					 * An established link still gets a quick retry. */
					bool connected = snapshot.link == BT_CONNECTED;
					if (connected || !automatic)
						misses[i] = 0;
					retry_at[i] = now() + (connected ? 3000u : 20000u << misses[i]);
					if (automatic && !connected && misses[i] < MAX_MISSES)
						misses[i]++;
				}
				/* Absence is routine during a background reconnect. */
				if (automatic && result != -EACCES)
					result = 0;
				automatic = false;
				request.incoming = request.paged = false;
				request.bonded = false;
				memset(request.key, 0, sizeof(request.key));
				memset(request.pin, 0, sizeof(request.pin));
				if (snapshot.link == BT_DISCONNECTING)
					result = 0;
				snapshot.link = result ? BT_LINK_ERROR : BT_DISCONNECTED;
				snapshot.link_error = result;
				snapshot.ip[0] = 0;
				if (next_service.pending && snapshot.state == BT_READY)
					start_next("");
				else if (request.mode == BT_PROFILES)
					request.mode = BT_PAIR_ONLY;
				bool page = page_waiting;
				page_waiting = false;
				/* The next service may be for the device that pages. */
				if (page && snapshot.link == BT_CONNECTING && !memcmp(deferred_page, request.remote, 6)) {
					request.paged = true;
					page = false;
				}
				bool paired = paired_peer[0];
				pthread_mutex_unlock(&lock);
				if (paired)
					tell();
				if (page && !accept_peer(deferred_page, false))
					refuse_page(deferred_page);
				if (state() == BT_STOPPING)
					break;
				continue;
			}
			pthread_mutex_lock(&lock);
			bool update = dirty_identity;
			static char local[248];
			uint8_t scan = identity.hidden ? 2 : 3;
			if (update) {
				memset(local, 0, sizeof(local));
				identity_name(local, sizeof(local));
				dirty_identity = false;
			}
			pthread_mutex_unlock(&lock);
			if (update) {
				struct packet reply;
				if (command(WRITE_NAME, (const uint8_t *)local, sizeof(local), &reply) ||
				    command(WRITE_SCAN, &scan, 1, &reply))
					puts("bluetooth: identity update failed");
			}
			rc = advertise(&advertised);
			if (rc)
				break;
			struct packet p;
			rc = receive(&p, now() + 500, false, RX_IDLE);
			if (!rc && p.event == COMPLETE && p.len >= 4 && p.data[3])
				printf("bluetooth: idle command %02x%02x status %02x\n",
				       p.data[2], p.data[1], p.data[3]);
			if (rc == -EAGAIN) {
				rc = 0;
				platform_bt_wait_idle(1, idle_wait());
			} else if (rc) {
				break;
			}
		}
		if (!rc && state() == BT_SCANNING)
			rc = discover();
		/* A latched UART error, also a controller that didn't wake for a write,
		 * survives link teardown, and after a byte that starts no frame the stream
		 * has lost its place, as after a reply that never came. Start a fresh H4 stream at a lower rate, never
		 * replaying the failed operation. After the lowest rate it is an error. */
		if ((rc == -EIO || rc == -EPROTO || rc == -ETIMEDOUT) && !benchmark_baud) {
			pthread_mutex_lock(&lock);
			unsigned retry = 0;
			const bool moon = bluemoon.version != 0;
			if ((snapshot.state == BT_READY || snapshot.state == BT_SCANNING) &&
			    (moon ? restarts++ < BLUEMOON_RESTARTS : active_baud > RESET_BAUD)) {
				retry = moon ? bluemoon.baud : active_baud > DEFAULT_BAUD ? DEFAULT_BAUD :
				        active_baud > SAFE_BAUD ? SAFE_BAUD : RESET_BAUD;
				snapshot.state = BT_STARTING;
				active_baud = 0;
			}
			pthread_mutex_unlock(&lock);
			if (retry) {
				platform_bt_dump("uart-recovery");
				printf("bluetooth: reset after error %d, retry at %u\n", rc, retry);
				platform_bt_close();
				advertised = 0;
				rc = moon ? start_transport(0) : open_transport(retry, false);
				continue;
			}
		}
		if (rc || state() == BT_STOPPING)
			break;
		pthread_mutex_lock(&lock);
		unsigned trial = trial_baud;
		trial_baud = 0;
		pthread_mutex_unlock(&lock);
		if (trial) {
			advertised = 0;
			platform_bt_close();
			rc = start_transport(trial);
		}
	}
	if (rc && rc != -ECANCELED) {
		printf("bluetooth: stopped with error %d\n", rc);
		platform_bt_dump("service");
	}
	if (!rc || rc == -ECANCELED) {
		struct packet p;
		const uint8_t off = 0;
		command(WRITE_SCAN, &off, 1, &p);
	}
	platform_bt_close();
	pthread_mutex_lock(&lock);
	active_baud = trial_baud = 0;
	device_count = 0;
	paired_peer[0] = 0;
	memset(category, 0, sizeof(category));
	searched = false;
	cancel_next();
	clear_offer();
	request.unsolicited = false;
	memset(devices, 0, sizeof(devices));
	memset(request.pin, 0, sizeof(request.pin));
	request.incoming = false;
	request.bonded = false;
	memset(request.key, 0, sizeof(request.key));
	if (snapshot.state == BT_STOPPING)
		snapshot = (struct bluetooth_status){0};
	else {
		snapshot.state = BT_ERROR;
		snapshot.error = rc;
	}
	pthread_mutex_unlock(&lock);
	tell();
	return NULL;
}

static int enable(bool on, bool shutdown, unsigned probe, bool user) {
	if (!bluetooth_supported())
		return -ENOTSUP;
	pthread_mutex_lock(&lock);
	int err = 0;
	if (!on && !shutdown)
		clear_autoconnect();
	if (snapshot.state == BT_OFF || snapshot.state == BT_ERROR) {
		snapshot = (struct bluetooth_status){0};
		if (on) {
			keys_only = safefile_recover(SSH_KEY_MODE, key_mode_valid, NULL) >= 0;
			benchmark_baud = probe;
			automatic = false;
			memset(peer_paused, 0, sizeof(peer_paused));
			memset(paused, 0, sizeof(paused));
			memset(user_ended, 0, sizeof(user_ended));
			memset(retry_at, 0, sizeof(retry_at));
			memset(misses, 0, sizeof(misses));
			snapshot.state = BT_STARTING;
			pthread_t thread;
			pthread_attr_t attr;
			pthread_attr_init(&attr);
			pthread_attr_setstacksize(&attr, 32768);
			err = pthread_create(&thread, &attr, worker, NULL);
			pthread_attr_destroy(&attr);
			if (err) {
				snapshot.state = BT_ERROR;
				snapshot.error = -err;
			} else {
				pthread_detach(thread);
			}
		}
	} else if (!on) {
		snapshot.state = BT_STOPPING;
	} else if (probe || snapshot.state == BT_STOPPING) {
		err = EBUSY;
	}
	if (user && !err) {
		uint8_t value = on;
		safefile_mkdirs(FW89_VAR_SETTINGS);
		if (safefile_replace(RADIO_FILE, &value, sizeof(value)))
			puts("bluetooth: cannot save radio state");
	}
	unlock_and_wake();
	return -err;
}

static bool read_bond(const char *path, struct bond *b) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	bool valid = read(fd, b, sizeof(*b)) == sizeof(*b) && b->version == 1;
	close(fd);
	return valid;
}

static bool bond_valid(const char *tmp, void *ctx) {
	(void)ctx;
	struct bond b;
	return read_bond(tmp, &b);
}

static bool radio_valid(const char *path, void *ctx) {
	struct stat st;
	uint8_t value;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	bool valid = !fstat(fd, &st) && st.st_size == 1 && read(fd, &value, 1) == 1 && value <= 1;
	close(fd);
	if (valid && ctx)
		*(bool *)ctx = value;
	return valid;
}

void bluetooth_restore(void) {
	if (!bluetooth_supported())
		return;
	struct bond b;
	pthread_mutex_lock(&lock);
	load_bonds();
	load_prefs();
	pthread_mutex_unlock(&lock);
	bool pan = safefile_recover(PAN_FILE, bond_valid, NULL) >= 0 && read_bond(PAN_FILE, &b);
	bool on = pan; /* Older installs only stored the outgoing PAN preference. */
	safefile_recover(RADIO_FILE, radio_valid, NULL);
	radio_valid(RADIO_FILE, &on);
	if (pan && on) {
		pthread_mutex_lock(&lock);
		saved = b;
		restore = snapshot.state == BT_OFF;
		pthread_mutex_unlock(&lock);
	}
	if (on)
		enable(true, false, 0, false);
}

int bluetooth_enable(bool on) {
	return enable(on, false, 0, true);
}

int bluetooth_speed(unsigned baud) {
	pthread_mutex_lock(&lock);
	int rc = 0;
	if (!baud)
		rc = snapshot.state == BT_READY || snapshot.state == BT_SCANNING ? active_baud : 0;
	else if (baud != RESET_BAUD && (bluemoon.version ? baud != 230400 && baud != 460800
	                                                : baud < SAFE_BAUD || baud > 3250000))
		rc = -ERANGE;
	else if (!idle() || probing || benchmark_baud || next_service.pending)
		rc = -EBUSY;
	else if (baud != active_baud) {
		trial_baud = baud;
		snapshot.state = BT_STARTING;
		snapshot.link = BT_DISCONNECTED;
		snapshot.link_error = 0;
		snapshot.peer[0] = 0;
	}
	unlock_and_wake();
	return rc;
}

int bluetooth_benchmark(unsigned baud) {
	if (baud < 115200 || baud > 3250000)
		return -ERANGE;
	return enable(true, false, baud, false);
}

static int begin_search(bool repeat) {
	if (!bluetooth_supported())
		return -ENOTSUP;
	pthread_mutex_lock(&lock);
	int err = 0;
	if (snapshot.state != BT_READY ||
	    next_service.pending || (!background_page() && snapshot.link != BT_DISCONNECTED &&
	                             snapshot.link != BT_LINK_ERROR))
		err = -EBUSY;
	else {
		snapshot.link = BT_DISCONNECTED;
		snapshot.link_error = 0;
		snapshot.peer[0] = 0;
		seen = device_count = 0;
		continuous = repeat;
		stop_search = false;
		snapshot.state = BT_SCANNING;
	}
	unlock_and_wake();
	return err;
}

int bluetooth_discover(void) {
	return begin_search(false);
}

int bluetooth_search(void) {
	return begin_search(true);
}

int bluetooth_stop_search(void) {
	pthread_mutex_lock(&lock);
	int rc = snapshot.state == BT_SCANNING ? 0 : -EALREADY;
	if (!rc)
		stop_search = true;
	pthread_mutex_unlock(&lock);
	return rc;
}

/* Caller holds lock. A paired device need not be discoverable again. */
static const uint8_t *lookup_peer(const char *addr) {
	for (unsigned i = 0; i < device_count; i++)
		if (!strcmp(addr, devices[i].address))
			return detected[i];
	for (unsigned i = 0; i < MAX_BONDS; i++) {
		char name[18];
		if (bonds[i].version != 1 || memcmp(bonds[i].local, request.local, 6))
			continue;
		address(name, bonds[i].remote);
		if (!strcmp(addr, name))
			return bonds[i].remote;
	}
	return NULL;
}

unsigned bluetooth_bonds(char *out, unsigned capacity) {
	unsigned count = 0;
	pthread_mutex_lock(&lock);
	if (snapshot.state == BT_READY || snapshot.state == BT_SCANNING) {
		for (unsigned i = 0; i < MAX_BONDS && (!out || count < capacity / 18); i++) {
			if (bonds[i].version != 1 || memcmp(bonds[i].local, request.local, 6))
				continue;
			if (out)
				address(out + 18 * count, bonds[i].remote);
			count++;
		}
	}
	pthread_mutex_unlock(&lock);
	return count;
}

/* Caller holds lock. Never overwrite a request in use by bt_link_run. */
static void start_next(const char *pin) {
	unsigned mode = next_service.mode;
	muted(next_service.remote, true);
	struct bond *b = find_bond(next_service.remote, false);
	advance_session();
	memcpy(request.remote, next_service.remote, sizeof(request.remote));
	address(snapshot.peer, request.remote);
	prepare_service(mode, pin, mode == BT_PAIR_ONLY ? NULL : b);
	if (b && selectable(mode))
		paused[b - bonds] = user_ended[b - bonds] = false;
	request.unsolicited = automatic = false;
	request.calling = mode == BT_SPEAKER && request.bonded;
	request.incoming = incoming_mode(mode) && !request.calling;
	if (request.bonded)
		select_incoming(b, mode);
	if (mode == BT_PUSH)
		strcpy(request.path, next_service.path);
	snapshot.link = request.incoming ? BT_LISTENING : BT_CONNECTING;
	snapshot.link_error = 0;
	memset(&next_service, 0, sizeof(next_service));
}

/* A NULL pin requests the system prompt when the controller asks for
 * digits. The older SDK calls use an empty string for saved bonds only. */
static int connect_peer(const char *addr, const char *pin, unsigned mode, const char *path,
                        unsigned replace) {
	if (!bluetooth_supported())
		return -ENOTSUP;
	if (!addr || (pin && !valid_pin(pin)) || (mode > BT_PUSH && mode != BT_SPEAKER) ||
	    (mode == BT_PUSH && (!path || path[0] != '/' || strlen(path) >= sizeof(request.path))))
		return -EINVAL;
	pthread_mutex_lock(&lock);
	const uint8_t *remote = lookup_peer(addr);
	struct bond *b = remote ? find_bond(remote, false) : NULL;
	int rc = 0;
	bool scanning = snapshot.state == BT_SCANNING && !pin;
	if ((!scanning && snapshot.state != BT_READY) || next_service.pending ||
	    (!scanning && !idle() && !background_page() && (!replace || replace != session || request.mode == BT_PUSH)))
		rc = -EBUSY;
	else if (!remote || (!pin && !b && mode >= BT_PROFILES))
		rc = -ENOENT;
	else if (pin && !*pin && !b)
		rc = -EINVAL;
	else if (!b && !find_bond(remote, true))
		rc = -ENOSPC;
	else {
		next_service.pending = true;
		memcpy(next_service.remote, remote, 6);
		next_service.mode = mode;
		if (mode == BT_PUSH) {
			strcpy(next_service.path, path);
			if (++transfer_id > INT32_MAX)
				transfer_id = 1;
			transfer_result = 0;
			rc = transfer_id;
		}
		if (scanning)
			stop_search = true;
		else if (probing || background_page())
			snapshot.link = BT_DISCONNECTING;
		else if (idle())
			start_next(pin ? pin : "");
		else {
			struct bond *old = find_bond(request.remote, false);
			if (old && mode != BT_PUSH)
				paused[old - bonds] = true;
			snapshot.link = BT_DISCONNECTING;
		}
	}
	unlock_and_wake();
	return rc;
}

int bluetooth_bond(const char *addr, bool remove) {
	if (!addr)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	int result = -EBUSY;
	bool disconnect = remove && snapshot.state == BT_READY &&
	                  (snapshot.link == BT_CONNECTED || background_page()) &&
	                  !next_service.pending && !strcmp(addr, snapshot.peer);
	if (idle() || disconnect || background_page()) {
		const uint8_t *remote = lookup_peer(addr);
		struct bond *b = remote ? find_bond(remote, false) : NULL;
		result = b != NULL;
		if (b && remove) {
			bool preferred = !memcmp(saved.remote, b->remote, 6);
			unsigned i = b - bonds;
			result = store_pref(i, &(struct preference){0});
			if (!result)
				result = save_bond(b, &(struct bond){0});
			peer_paused[i] = false;
			paused[i] = user_ended[i] = false;
			retry_at[i] = 0;
			misses[i] = 0;
			if (!result && preferred)
				clear_autoconnect();
			if (!result && disconnect)
				snapshot.link = BT_DISCONNECTING;
		}
	}
	unlock_and_wake();
	return result;
}

int bluetooth_connect(const char *addr, const char *pin) {
	return pin ? connect_peer(addr, pin, BT_JOIN, NULL, 0) : -EINVAL;
}

int bluetooth_share(const char *addr, const char *pin, unsigned mode) {
	if (mode < BT_BROWSE || !selectable(mode))
		return -EINVAL;
	return pin ? connect_peer(addr, pin, mode, NULL, 0) : -EINVAL;
}

int bluetooth_preferences(const char *addr, int automatic_mode, unsigned *last, unsigned *used,
                          unsigned *reported, char *name, unsigned size) {
	if (!addr || automatic_mode < -1 || automatic_mode > 1)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	const uint8_t *remote = lookup_peer(addr);
	struct bond *b = remote ? find_bond(remote, false) : NULL;
	int rc = -ENOENT;
	if (b) {
		unsigned i = b - bonds;
		struct preference p = preference(i);
		rc = 0;
		if (automatic_mode >= 0) {
			p.flags = (p.flags & ~AUTO_DISABLED) | (automatic_mode ? 0 : AUTO_DISABLED);
			rc = store_pref(i, &p);
			if (!rc && !automatic_mode && !memcmp(saved.remote, b->remote, 6))
				clear_autoconnect();
			if (!rc && automatic_mode) {
				paused[i] = user_ended[i] = false;
				misses[i] = 0;
				retry_at[i] = now() + 3000;
			}
		}
		if (last)
			*last = last_mode(&p);
		if (used)
			*used = used_modes(&p);
		if (reported)
			*reported = (p.reported & ~SBC_HIGH) | (p.speaker_reported ? 1u << BT_SPEAKER : 0) |
		            (p.flags & PUSH_SUPPORTED ? BT_HAS_PUSH : 0) |
			            (p.flags & PUSH_UNSUPPORTED ? BT_NO_PUSH : 0);
		if (name && size)
			snprintf(name, size, "%s", p.name);
		if (!rc)
			rc = !(p.flags & AUTO_DISABLED);
	}
	unlock_and_wake();
	return rc;
}

int bluetooth_find_profiles(const char *addr) {
	return connect_peer(addr, "", BT_PROFILES, NULL, 0);
}

int bluetooth_gamepad(int x, int y, unsigned buttons) {
	if (x < -1 || x > 1 || y < -1 || y > 1 || buttons > 255)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	int rc = -ENOTCONN;
	if (snapshot.link == BT_CONNECTED && request.mode == BT_GAMEPAD) {
		pad.current[0] = x;
		pad.current[1] = y;
		pad.current[2] = buttons;
		if (pad.head - pad.tail == 16)
			pad.tail++;
		memcpy(pad.reports[pad.head++ % 16], pad.current, 3);
		rc = 0;
	}
	unlock_and_wake();
	return rc;
}

bool bt_pad_next(uint8_t report[3]) {
	pthread_mutex_lock(&lock);
	bool have = pad.tail != pad.head;
	if (have)
		memcpy(report, pad.reports[pad.tail++ % 16], 3);
	pthread_mutex_unlock(&lock);
	return have;
}

void bt_pad_current(uint8_t report[3]) {
	pthread_mutex_lock(&lock);
	memcpy(report, pad.current, 3);
	pthread_mutex_unlock(&lock);
}

static int generate_password(void) {
	static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
	uint8_t random[16];
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0)
		return -errno;
	ssize_t n = read(fd, random, sizeof(random));
	close(fd);
	if (n != sizeof(random))
		return -EIO;
	memcpy(password, "Fw!7", 4);
	for (size_t i = 0; i < sizeof(random) - 1; i++)
		password[i + 4] = alphabet[random[i] & 31];
	password[19] = 0;
	memset(random, 0, sizeof(random));
	return 0;
}

int bluetooth_ssh_control(unsigned action, char out[20]) {
	pthread_mutex_lock(&lock);
	int rc = 0;
	if (ssh_stopping) {
		rc = -EBUSY;
	} else if (action == BT_SSH_STOP) {
		stop_ssh();
		if (platform_ssh_running())
			rc = -EBUSY;
	} else if (snapshot.state != BT_READY || snapshot.link != BT_CONNECTED || !snapshot.ip[0]) {
		rc = -ENOTCONN;
	} else if (action == BT_SSH_KEYS_ONLY) {
		rc = keys_only;
	} else if (action == BT_SSH_FAILED) {
		rc = ssh_wanted && !platform_ssh_running();
	} else if (action == BT_SSH_SHOW) {
		if (!out || keys_only || !password[0])
			rc = -ENOENT;
		else
			memcpy(out, password, sizeof(password));
	} else if (platform_ssh_running()) {
		rc = -EBUSY;
	} else if (action == BT_SSH_TOGGLE_PASSWORD) {
		if (keys_only) {
			if (unlink(SSH_KEY_MODE) && errno != ENOENT)
				rc = -errno;
		} else {
			safefile_mkdirs(FW89_VAR_SETTINGS);
			rc = safefile_replace(SSH_KEY_MODE, "1", 1);
		}
		if (!rc) {
			keys_only = !keys_only;
			clear_password();
		}
	} else if (action == BT_SSH_GENERATE && !keys_only) {
		rc = generate_password();
	} else if (action == BT_SSH_START) {
		if (!keys_only && !password[0])
			rc = generate_password();
		if (!rc)
			rc = platform_ssh_start(snapshot.ip, keys_only ? NULL : password);
		ssh_wanted = !rc;
	} else {
		rc = -EINVAL;
	}
	pthread_mutex_unlock(&lock);
	return rc;
}

/* Keep the existing SDK slot. Credentials are now generated on the phone. */
int bluetooth_ssh(const char *legacy) {
	return legacy ? -EINVAL : bluetooth_ssh_control(BT_SSH_STOP, NULL);
}

int bluetooth_disconnect(void) {
	if (!bluetooth_supported())
		return -ENOTSUP;
	pthread_mutex_lock(&lock);
	if (snapshot.link != BT_DISCONNECTED && snapshot.link != BT_LINK_ERROR)
		silence_peer(request.remote);
	struct bond *b = find_bond(request.remote, false);
	if (b) {
		paused[b - bonds] = true;
		if (snapshot.link == BT_CONFIGURING || snapshot.link == BT_CONNECTED)
			user_ended[b - bonds] = true;
	}
	cancel_next();
	if (!request.mode)
		clear_autoconnect();
	if (snapshot.link == BT_LINK_ERROR) {
		snapshot.link = BT_DISCONNECTED;
		snapshot.link_error = 0;
	} else if (snapshot.link != BT_DISCONNECTED) {
		snapshot.link = BT_DISCONNECTING;
	}
	unlock_and_wake();
	return 0;
}

void bluetooth_shutdown(void) {
	if (enable(false, true, 0, false) == 0) {
		for (unsigned i = 0; i < 100 && state() == BT_STOPPING; i++)
			pause_ms(10);
	}
}

int bluetooth_send(const char *address, const char *path) {
	if (!path || *path != '/')
		return -EINVAL;
	if (strlen(path) >= sizeof(request.path))
		return -ENAMETOOLONG;
	return connect_peer(address, "", BT_PUSH, path, 0);
}

void bt_push_progress(int progress) {
	pthread_mutex_lock(&lock);
	transfer_result = progress;
	pthread_mutex_unlock(&lock);
}

int bluetooth_transfer(unsigned id, bool cancel) {
	pthread_mutex_lock(&lock);
	int rc = id && id == transfer_id ? transfer_result : -ENOENT;
	if (rc >= 0 && rc < 100) {
		if (next_service.pending && next_service.mode == BT_PUSH) {
			if (cancel)
				cancel_next();
		} else if (request.mode != BT_PUSH || snapshot.state != BT_READY)
			rc = -ECANCELED;
		else if (cancel)
			snapshot.link = BT_DISCONNECTING;
	}
	if (cancel)
		unlock_and_wake();
	else
		pthread_mutex_unlock(&lock);
	return rc;
}

void bt_network_info(const char *peer, const char *router) {
	pthread_mutex_lock(&lock);
	snprintf(peer_ip, sizeof(peer_ip), "%s", peer);
	snprintf(gateway, sizeof(gateway), "%s", router);
	pthread_mutex_unlock(&lock);
}

void bluetooth_details(struct bluetooth_details *out) {
	pthread_mutex_lock(&lock);
	memset(out, 0, sizeof(*out));
	if (snapshot.state == BT_READY && snapshot.peer[0] && !background_page()) {
		out->mode = request.mode;
		if (!idle())
			out->session = session;
		struct bond *b = find_bond(request.remote, false);
		if (b)
			memcpy(out->name, prefs[b - bonds].name, sizeof(out->name));
		for (unsigned i = 0; i < device_count; i++)
			if (!strcmp(devices[i].address, snapshot.peer) && devices[i].name[0])
				memcpy(out->name, devices[i].name, sizeof(out->name));
		if (snapshot.link == BT_LISTENING) {
			int32_t left = listen_until - now();
			out->seconds = left > 0 ? (left + 999) / 1000 : 0;
		}
		if (snapshot.link == BT_CONNECTED) {
			memcpy(out->peer_ip, peer_ip, sizeof(peer_ip));
			memcpy(out->gateway, gateway, sizeof(gateway));
			if (request.mode == BT_SPEAKER)
				out->rate = speaker_rate();
			else if (request.mode == BT_AUDIO || request.mode == BT_HEADPHONES)
				avdtp_format(&out->rate, &out->aac, &out->kbps);
			if (request.mode == BT_BROWSE || request.mode == BT_WRITE)
				out->get_percent = rfcomm_get_percent();
		}
	}
	pthread_mutex_unlock(&lock);
}

int bluetooth_start(const char *addr, unsigned mode, const char *path, unsigned replace) {
	return connect_peer(addr, NULL, mode, path, replace);
}

int bluetooth_generate_pin(char pin[17]) {
	unsigned value;
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0)
		return -errno;
	ssize_t n = read(fd, &value, sizeof(value));
	close(fd);
	if (n != sizeof(value))
		return -EIO;
	snprintf(pin, 17, "%06u", value % 1000000);
	return 0;
}

int bluetooth_options(const char *addr, int codec) {
	if (!addr || codec < -3 || codec > 3)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	const uint8_t *remote = lookup_peer(addr);
	struct bond *b = remote ? find_bond(remote, false) : NULL;
	int rc = remote ? 0 : -ENOENT;
	if (remote)
		for (unsigned i = 0; i < device_count; i++)
			if (!memcmp(detected[i], remote, 6))
				rc = category[i] << 4;
	if (b) {
		unsigned i = b - bonds;
		struct preference p = preference(i);
		if (codec == -2) {
			rc = codec_choice(&p);
		} else if (codec == -3) {
			unsigned known = (p.flags & CODECS) >> 3;
			rc = 1 | known << 1;
			if (known & SINK_SBC)
				rc |= !p.no_high << 3;
		} else if (codec >= 0) {
			int base = codec == 3 ? 1 : codec;
			if (base && !((p.flags >> 3) & base))
				rc = -ENOTSUP;
			else {
				p.flags = (p.flags & ~PREFERRED) | (base << 5);
				p.reported = (p.reported & ~SBC_HIGH) | (codec == 3 ? SBC_HIGH : 0);
				int result = store_pref(i, &p);
				if (result)
					rc = result;
			}
		}
		if (rc >= 0 && codec >= -1) {
			if (!rc && p.kind)
				rc = p.kind << 4;
			if ((p.flags & HEADSET) && !rc)
				rc = 4 << 4;
			rc |= (p.flags & (CODECS | PREFERRED)) >> 3;
		}
	} else if (codec != -1)
		rc = -ENOENT;
	pthread_mutex_unlock(&lock);
	return rc;
}

/* The files that arrive, from the worker to the UI. The bytes go by themselves: the worker has
 * them with every packet, and must not wait for the lock then. */
static struct bluetooth_inbox arriving;
static atomic_uint arrived;
static atomic_bool inbox_cancel;

void bt_inbox_start(const char *name, uint32_t length) {
	pthread_mutex_lock(&lock);
	arriving.active = true;
	arriving.length = length;
	arrived = 0;
	snprintf(arriving.name, sizeof(arriving.name), "%s", name);
	pthread_mutex_unlock(&lock);
	tell();
}

void bt_inbox_got(uint32_t got) {
	arrived = got;
}

void bt_inbox_end(const char *path, int why) {
	pthread_mutex_lock(&lock);
	arriving.active = false;
	if (!why) {
		arriving.received++;
		snprintf(arriving.path, sizeof(arriving.path), "%s", path);
	} else if (why != BT_INBOX_CANCELLED) {
		arriving.failed++;
		arriving.why = why;
		snprintf(arriving.lost, sizeof(arriving.lost), "%s", path);
	}
	pthread_mutex_unlock(&lock);
	tell();
}

bool bt_inbox_cancelled(void) {
	return atomic_exchange(&inbox_cancel, false);
}

void bluetooth_inbox(struct bluetooth_inbox *out) {
	pthread_mutex_lock(&lock);
	arriving.got = arrived;
	*out = arriving;
	pthread_mutex_unlock(&lock);
}

void bluetooth_inbox_cancel(void) {
	pthread_mutex_lock(&lock);
	arriving.active = false;
	inbox_cancel = true;
	unlock_and_wake();
}

bool bluetooth_paired_event(char peer[18]) {
	pthread_mutex_lock(&lock);
	bool ready = paired_peer[0] && idle();
	if (ready) {
		memcpy(peer, paired_peer, sizeof(paired_peer));
		paired_peer[0] = 0;
	}
	pthread_mutex_unlock(&lock);
	return ready;
}

int bluetooth_mode(const char *addr, int mode) {
	if (!addr || mode < -1 || (mode >= 0 && !selectable(mode)))
		return -EINVAL;
	pthread_mutex_lock(&lock);
	const uint8_t *remote = lookup_peer(addr);
	struct bond *b = remote ? find_bond(remote, false) : NULL;
	int rc = -ENOENT;
	if (b) {
		unsigned i = b - bonds;
		struct preference p = preference(i);
		rc = 0;
		if (mode >= 0) {
			bool changed = last_mode(&p) != (unsigned)mode || (!p.selected && !used_modes(&p));
			select_mode(&p, mode);
			rc = store_pref(i, &p);
			if (!rc && changed)
				paused[i] = true; /* Mode selection alone never starts a connection. */
		}
		if (!rc) {
			if (p.selected || used_modes(&p))
				rc = last_mode(&p);
			else if (p.flags & HEADSET)
				rc = BT_HEADPHONES;
			else if (!p.speaker_reported && (p.reported & ~SBC_HIGH) == (1u << BT_JOIN))
				rc = BT_JOIN;
			else
				rc = BT_PAIR_ONLY;
		}
	}
	pthread_mutex_unlock(&lock);
	return rc;
}
