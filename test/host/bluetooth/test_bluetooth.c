/* SPDX-License-Identifier: MIT */
#include <fw89/system/bluetooth.h>
#include <fw89/system/ssh.h>
#include <stdio.h>
#include <fw89/bluetooth.h>
#include <platform/bluetooth.h>
#include <platform/board.h>
#include <bluetooth/pan.h>
#include <assert.h>
#include <pthread.h>
#include <bluetooth/service.h>
#include <unistd.h>
#include <platform/ssh.h>
#include <errno.h>
#include <glob.h>
#include <storaged/storaged.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <time.h>
#include "audio.h"

void storaged_files_changed(void) {}
static struct storaged_card test_card = {.state = STORAGED_MOUNTED, .id = 1};
void storaged_get(struct storaged_card *card) {
	*card = test_card;
}
#include "sdp.h"
#include "rfcomm.h"
#include "inbox.h"
#include <obex/packet.h>

time_t rtc_local(time_t utc);
time_t rtc_local(time_t utc) {
	return utc;
}

static const char *model = "s66";
bool dsp_sbc_analyze(const int16_t *pcm, const int16_t *history,
                     int16_t *bands, unsigned *cookie) {
	(void)history;
	(void)cookie;
	(void)pcm;
	(void)bands;
	return false;
}

static atomic_int mode, closed, incoming, key_replies, pin_rejections;
static atomic_bool refuse_name;
static atomic_bool rx_fault;
/* 1: the controller answers no wake-up until its next reset, 2: nor any reset. */
static atomic_int asleep, opens;
static atomic_bool failed;
static atomic_int denied, rounds;
/* Another device's page, now or while the phone reads a peer's services. */
static atomic_bool stranger, stranger_during_probe, refusing;
/* 1: the phone's own page fails after the peer's was accepted, 2: before, 3: at once. */
static atomic_int crossing, paging, audio_opened;
static atomic_bool disconnect_on_name;
static atomic_int remote_reason;
static atomic_bool incoming_during_probe;
static uint8_t buf[4096];
static atomic_int online;
static bool ssh, ssh_busy; /* ssh_busy: a shell's command outlasts the stop */
static size_t at, end;
static unsigned baud, requested_baud;
static uint8_t controller_name[248];
static atomic_int switches, pad_class, cancelled;
static bool scanned;
static _Atomic unsigned scan_enable;
static atomic_int elapsed, sleep_modes;
static atomic_bool refuse_sleep, refuse_sniff, nudge;
static atomic_int sniffs, unsniffs, failed_inquiries, silent_inquiries, silent_names;
static atomic_int page_scan; /* the last page's repetition mode and clock offset */
static atomic_int paused; /* encryption, by the peer */
static atomic_bool resume;
static atomic_int policies[2]; /* everything allowed; only the role switch */
/* 1: an ACL frame without a link, 2: bytes that start no frame, 3: the frame before the next
   command's reply. */
static atomic_int stray;

int __real_clock_gettime(clockid_t clock, struct timespec *t);
static _Thread_local unsigned packet_ms;

int __wrap_clock_gettime(clockid_t clock, struct timespec *t) {
	if (packet_ms && clock == CLOCK_MONOTONIC) {
		t->tv_sec = packet_ms / 1000;
		t->tv_nsec = (packet_ms % 1000) * 1000000;
		return 0;
	}
	int rc = __real_clock_gettime(clock, t);
	if (!rc && clock == CLOCK_MONOTONIC)
		t->tv_sec += elapsed;
	return rc;
}

enum {
	REAUTH = 9, REAUTH_FAILED, REAUTH_WRONG_HANDLE, REAUTH_PIN, REAUTH_WRONG_PEER,
	REMOTE_ENCRYPT, MANY_DEVICES, EARLY_KEY, PAN_DISCOVERY, LOST_KEY, MISSED_PAGE, REFUSED,
};

int platform_bt_set_baud(uint32_t rate) {
	assert(at == end && baud == 115200 && rate == requested_baud);
	baud = rate;
	switches++;
	return mode == 7 ? -EIO : 0;
}

bool platform_ssh_running(void) { return ssh; }
void platform_ssh_stop(void) {
	struct bluetooth_status current;
	bluetooth_status(&current);
	ssh = ssh_busy;
}
int platform_ssh_start(const char *ip, const char *password) {
	assert(!strcmp(ip, "192.168.44.2") && strlen(password) == 19 && !strncmp(password, "Fw!7", 4));
	ssh = true;
	return 0;
}

int bt_pan_start(const uint8_t local[6], const uint8_t remote[6], uint16_t mtu) {
	assert(local[0] == 1 && remote[0] == 10 && mtu == 1691);
	online = 1;
	return 0;
}
int bt_pan_host(const uint8_t local[6], const uint8_t remote[6], uint16_t mtu, int reverse) {
	(void)reverse;
	return bt_pan_start(local, remote, mtu);
}

int bt_pan_next(uint8_t *out, size_t n) {
	(void)out;
	(void)n;
	return 0;
}
void bt_pan_addresses(char peer[16], char gateway[16]) {
	peer[0] = 0;
	strcpy(gateway, "192.168.44.1");
}
int bt_pan_ipv4(char ip[16]) {
	assert(online);
	strcpy(ip, "192.168.44.2");
	return 1;
}
void bt_pan_stop(void) {
	online = 0;
}
int bt_pan_receive(const uint8_t *sdu, size_t len) {
	assert(len == 4 && sdu[0] == 0x11 && sdu[3] == 0x44);
	return 0;
}

const char *platform_board_name(void) {
	return model;
}

static pthread_mutex_t kick_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t kick_cond = PTHREAD_COND_INITIALIZER;
static bool kicked;
static atomic_uint longest_wait;

uint64_t cpu_time_us(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000u + t.tv_nsec / 1000u;
}
void platform_bt_kick(void) {
	pthread_mutex_lock(&kick_lock);
	kicked = true;
	pthread_cond_signal(&kick_cond);
	pthread_mutex_unlock(&kick_lock);
}

/* The fake controller's events come without an interrupt: a long wait looks for them every 20 ms, but
   a request must end it by its kick. */
void platform_bt_wait(size_t count, unsigned ms) {
	assert(count);
	if (end - at >= count)
		return;
	if (ms > longest_wait)
		longest_wait = ms;
	if (ms > 20)
		ms = 20;
	struct timespec until;
	clock_gettime(CLOCK_REALTIME, &until);
	until.tv_nsec += ms * 1000000L;
	until.tv_sec += until.tv_nsec / 1000000000L;
	until.tv_nsec %= 1000000000L;
	pthread_mutex_lock(&kick_lock);
	if (!kicked)
		pthread_cond_timedwait(&kick_cond, &kick_lock, &until);
	kicked = false;
	pthread_mutex_unlock(&kick_lock);
}

void platform_bt_wait_idle(size_t count, unsigned ms) {
	platform_bt_wait(count, ms);
}

void platform_bt_wait_sound(size_t count, unsigned ms) {
	platform_bt_wait(count, ms);
}

static const uint8_t *script;
static size_t script_size;
static unsigned script_commands, script_fails; /* the n-th of them, from 1 */

const uint8_t *platform_bt_script(size_t *size) {
	*size = script_size;
	return script;
}

bool platform_bt_present(void) {
	return strcmp(model, "s66") != 0;
}

/* 0: a BlueMoon that never greets, else no BlueMoon. */
static int bluemoon = -ENODEV;

int platform_bt_bluemoon(struct platform_bluemoon *out) {
	memset(out, 0, sizeof(*out));
	return bluemoon;
}

int platform_bt_open(void) {
	baud = requested_baud = 115200;
	at = end = 0;
	scanned = false;
	opens++;
	if (asleep == 2)
		return -ETIMEDOUT;
	asleep = 0;
	failed = false;
	return 0;
}

void platform_bt_dump(const char *why) {
	(void)why;
}

void platform_bt_close(void) {
	closed++;
}

static void event(uint8_t type, const uint8_t *data, size_t len) {
	if (at == end)
		at = end = 0;
	assert(end + 3 + len <= sizeof(buf));
	buf[end++] = 4;
	buf[end++] = type;
	buf[end++] = len;
	memcpy(buf + end, data, len);
	end += len;
}

static void acl(const uint8_t *bytes, size_t size, uint8_t flags) {
	assert(end + 5 + size < sizeof(buf));
	buf[end++] = 2;
	buf[end++] = 1;
	buf[end++] = flags;
	buf[end++] = size;
	buf[end++] = 0;
	memcpy(buf + end, bytes, size);
	end += size;
}

static void pan_configure(void) {
	uint8_t config[] = {24,0,1,0, 3,1,8,0, 65,0,64,0,0,0,0,0,
	                    4,8,8,0, 64,0,0,0,1,2,155,6};
	acl(config, 12, 0x20);
	acl(config + 12, sizeof(config) - 12, 0x10);
}

/* The phone's EEPROM, and what the controller did with its address. */
static const uint8_t factory_be[] = {2, 0x11, 0x22, 0x33, 0x44, 0x55}, factory_le[] = {0x55, 0x44, 0x33, 0x22, 0x11, 2};
static bool has_factory, address_set, address_refused;
static unsigned address_writes, page_timeouts;

bool platform_bt_address(uint8_t address[6]) {
	if (has_factory)
		memcpy(address, factory_be, 6);
	return has_factory;
}

int platform_bt_write(const uint8_t *data, size_t size) {
	int three = 3;
	if (asleep) {
		failed = true;
		return -EIO;
	}
	if (data[0] == 1 && atomic_compare_exchange_strong(&stray, &three, 0))
		acl((const uint8_t[200]){4, 4, 4}, 200, 0x20);
	if (data[0] == 2) {
		if (mode == PAN_DISCOVERY && size >= 10 && data[7] == 66) {
			/* Public browse lists exactly one record, the PANU role. */
			uint8_t reply[] = {7,0,1,0,16,0,13, 0x36,0,10,0x35,8,9,0,1,0x35,3,0x19,0x11,0x15,0};
			assert(size == 9 + sizeof(reply) && !memcmp(data + 9, reply, sizeof(reply)));
			pan_configure();
			return 0;
		}
		assert(size >= 13 && data[7] == 1);
		if (data[9] == 2) {
			if (data[13] == 1) {
				/* Refusing the automatic SDP channel must leave the bond intact. */
				assert(data[10] == 21 && data[15] == 65);
				if (atomic_exchange(&incoming_during_probe, false)) {
					incoming = 1;
					return 0;
				}
				if (atomic_exchange(&stranger_during_probe, false)) {
					stranger = true;
					return 0;
				}
				uint8_t reject[] = {12,0,1,0, 3,21,8,0, 0,0,0,0,2,0,0,0};
				acl(reject, sizeof(reject), 0x20);
				return 0;
			}
			if (data[13] == 0x19) {
				audio_opened++;
				return 0;
			}
			assert(data[13] == 15);
			if (mode == REFUSED) { /* without channel ids, as some stacks refuse */
				uint8_t refuse[] = {12,0,1,0, 3,1,8,0, 0,0,0,0,4,0,0,0};
				acl(refuse, sizeof(refuse), 0x20);
				return 0;
			}
			if (mode == PAN_DISCOVERY) {
				uint8_t open[] = {8,0,1,0, 2,9,4,0, 1,0,66,0};
				acl(open, sizeof(open), 0x20);
				return 0;
			}
			if (mode >= REAUTH && mode <= REAUTH_WRONG_PEER) {
				/* Linux requests authentication again while accepting BNEP. */
				uint8_t pending[] = {12,0,1,0, 3,1,8,0, 65,0,64,0,1,0,1,0};
				acl(pending, sizeof(pending), 0x20);
				if (mode == REAUTH_FAILED || mode == REAUTH_WRONG_HANDLE) {
					event(6, (uint8_t[]){mode == REAUTH_FAILED ? 5 : 0,
					                     mode == REAUTH_WRONG_HANDLE ? 2 : 1, 0}, 3);
					return 0;
				}
				uint8_t addr[] = {10,20,30,40,50,60};
				if (mode == REAUTH_WRONG_PEER)
					addr[0]++;
				event(mode == REAUTH_PIN ? 22 : 23, addr, sizeof(addr));
				if (mode != REAUTH)
					return 0;
			}
			pan_configure();
		} else if (mode == PAN_DISCOVERY && data[9] == 4 && data[10] == 10) {
			/* The first answer to our configuration is "pending". */
			uint8_t config[] = {28,0,1,0, 5,10,6,0,65,0,0,0,4,0, 4,3,4,0,65,0,0,0,
			                    5,10,6,0,65,0,0,0,0,0};
			uint8_t browse[] = {18,0,65,0, 6,0,1,0,13, 0x35,3,0x19,0x10,2, 0xff,0xff,0x35,3,9,0,1,0};
			acl(config, sizeof(config), 0x20);
			acl(browse, sizeof(browse), 0x20);
		} else if (data[9] == 4) {
			uint8_t done[] = {10,0,1,0, 5,2,6,0, 64,0,0,0,0,0};
			acl(done, sizeof(done), 0x20);
			if (mode == 4)
				acl(done, 2, 0x10);
		}
		return 0;
	}
	assert(size >= 4 && data[0] == 1 && size == 4u + data[3]);
	uint8_t done[] = {1, data[1], data[2], 0, 1, 2, 3, 4, 5, 6};
	if (address_set)
		memcpy(done + 4, factory_le, 6);
	uint8_t status[] = {0, 1, data[1], data[2]};
	switch (data[1] | (data[2] << 8)) {
	case 0x0c13:
		assert(size == 4 + sizeof(controller_name));
		memcpy(controller_name, data + 4, sizeof(controller_name));
		event(14, done, 4);
		break;
	case 0x0c14: {
		uint8_t reply[252];
		memcpy(reply, done, 4);
		memcpy(reply + 4, controller_name, sizeof(controller_name));
		if (baud == 3250000)
			reply[250] ^= 1;
		event(14, reply, sizeof(reply));
		break;
	}
	case 0x0c1e:
		assert(size == 8 && !memcmp(data + 4, (uint8_t[]){0,4,18,0}, 4));
		event(14, done, 4);
		break;
	case 0x0c24:
		assert(size == 7);
		pad_class = data[4] == 8 && data[5] == 5 && !data[6];
		/* A phone that takes files: senders leave out one that doesn't say so. */
		assert(pad_class || (data[4] == 4 && data[5] == 2 && data[6] == 0x12));
		event(14, done, 4);
		break;
	case 0xff36:
		assert(size == 8 && !data[7]);
		requested_baud = data[4] | data[5] << 8 | data[6] << 16;
		assert(requested_baud == 921600 || requested_baud == 1625000 || requested_baud == 3250000);
		assert(baud == 115200);
		if (mode == 8)
			event(15, status, sizeof(status));
		else
			event(14, done, 4);
		break;
	case 0xfe37: case 0xff05: case 0xfe38: case 0xff56:
		done[3] = ++script_commands == script_fails ? 0x12 : 0;
		event(14, done, 4);
		break;
	case 0x1005:
		event(14, (uint8_t[]){1, 0x05, 0x10, 0, 339 & 255, 339 >> 8, 64, 6, 0, 4, 0}, 11);
		break;
	case 0xff22:
		event(14, (uint8_t[]){1, 0x22, 0xff, 0, 7, 0, 4, 27, 3, 4}, 10);
		break;
	case 0xff0c:
		assert(size == 6 && data[4] == 1 && data[5] == 1);
		sleep_modes++;
		done[3] = refuse_sleep;
		event(14, done, 4);
		break;
	case 0x080d:
		assert(size == 8 && data[4] == 1 && !data[5] && (data[6] == 15 || data[6] == 1) && !data[7]);
		policies[data[6] == 1]++;
		event(14, done, 6);
		break;
	case 0x0803:
		assert(size == 14 && data[4] == 1);
		sniffs++;
		status[0] = refuse_sniff;
		event(15, status, sizeof(status));
		if (!refuse_sniff)
			event(20, (uint8_t[]){0, 1, 0, 2, 0x20, 3}, 6);
		break;
	case 0x0804:
		assert(size == 6 && data[4] == 1);
		unsniffs++;
		event(15, status, sizeof(status));
		event(20, (uint8_t[]){0, 1, 0, 0, 0, 0}, 6);
		break;
	case 0x0405:
		assert(size == 17 && !data[13]);
		page_scan = data[12] << 16 | data[15] << 8 | data[14];
		/* fall through */
	case 0x0409: {
		uint8_t complete[] = {0,1,0,10,20,30,40,50,60,1,0};
		uint8_t failed_page[] = {0x0b,0,0,10,20,30,40,50,60,1,0};
		memcpy(complete + 3, data + 4, 6);
		event(15, status, sizeof(status));
		if (crossing && data[1] == 5) {
			paging++;
			if (crossing == 3)
				event(3, failed_page, sizeof(failed_page));
			break;
		}
		if (crossing == 2)
			event(3, failed_page, sizeof(failed_page));
		if (mode == MISSED_PAGE) {
			struct bluetooth_status status;
			struct bluetooth_details details;
			bluetooth_status(&status);
			bluetooth_details(&details);
			assert(status.link == BT_DISCONNECTED && !status.peer[0] && !status.count);
			assert(!details.session && !details.name[0]);
			complete[0] = 0x0b;
			mode = 0;
		}
		if (mode != EARLY_KEY && mode != LOST_KEY)
			event(3, complete, sizeof(complete));
		if (crossing == 1)
			event(3, failed_page, sizeof(failed_page));
		if (data[1] == 9)
			event(mode == LOST_KEY ? 22 : 23, complete + 3, 6);
		break;
	}
	case 0x0411:
		event(15, status, sizeof(status));
		event(23, (uint8_t[]){10,20,30,40,50,60}, 6);
		break;
	case 0x040e:
		assert((mode == EARLY_KEY || mode == LOST_KEY) && size == 10 && data[4] == 10);
		pin_rejections++;
		event(3, (uint8_t[]){5,0,0,10,20,30,40,50,60,1,0}, 11);
		break;
	case 0x040c:
	case 0x040b: {
		struct fw89_bluetooth_radio_status status;
		fw89_bluetooth_get_radio_status(&status);
		assert(status.link != FW89_BT_PAIRING);
		key_replies++;
		if (data[1] == 0x0c) {
			event(22, data + 4, 6);
			break;
		}
		assert(data[3] == 22 && data[10] == 42);
		if (mode == EARLY_KEY)
			event(3, (uint8_t[]){0,1,0,10,20,30,40,50,60,1,0}, 11);
		else if (mode == REMOTE_ENCRYPT)
			event(8, (uint8_t[]){0,1,0,1}, 4);
		else
			event(6, (uint8_t[]){mode == 6 ? 5 : 0,1,0}, 3);
		break;
	}
	case 0x040d: {
		struct fw89_bluetooth_radio_status status;
		fw89_bluetooth_get_radio_status(&status);
		assert(status.link == FW89_BT_PAIRING);
		event(24, (uint8_t[23]){10,20,30,40,50,60,42}, 23);
		assert(data[10] == 4 && !memcmp(data + 11, "0123", 4));
		if (mode == EARLY_KEY)
			event(3, (uint8_t[]){0,1,0,10,20,30,40,50,60,1,0}, 11);
		else
			event(6, (uint8_t[]){mode == 3 ? 5 : 0,1,0}, 3);
		break;
	}
	case 0x0413:
		assert(data[4] == 1 && !data[5] && data[6] == 1);
		event(8, (uint8_t[]){0,1,0,1}, 4);
		break;
	case 0x0406:
		/* A final fragment already buffered before the disconnect. */
		acl((uint8_t[]){1,2,3}, 3, 0x10);
		event(5, (uint8_t[]){0,1,0,0x13}, 4);
		break;
	case 0x0c18:
		assert(size == 6 && data[4] == 0x80 && data[5] == 0x3e);
		page_timeouts++;
		event(14, done, 4);
		break;
	case 0xfc06:
		address_writes++;
		assert(size == 10 && !memcmp(data + 4, factory_le, 6));
		done[3] = address_refused ? 0x12 : 0;
		address_set = !address_refused;
		event(14, done, 4);
		break;
	case 0x1009:
		assert(baud == ((mode == 7 || mode == 8) ? 115200u : requested_baud));
		event(14, done, sizeof(done));
		break;
	case 0x1001: {
		uint8_t version[] = {1, 1, 0x10, 0, 2, 0x34, 0x12, 2, 13, 0, 0x78, 0x56};
		event(14, version, sizeof(version));
		break;
	}
	case 0x0c1a:
		assert(size == 5);
		scan_enable = data[4];
		event(14, done, 4);
		break;
	case 0x040a:
		assert(size == 11 && data[10] == 0x0f);
		event(15, status, sizeof(status));
		uint8_t refused[11] = {data[10], [9] = 1};
		memcpy(refused + 3, data + 4, 6);
		event(3, refused, sizeof(refused));
		refusing = true;
		break;
	case 0x0401: {
		assert(data[7] == (scanned ? 16 : 8) && !data[8]);
		scanned = true;
		event(15, status, sizeof(status));
		if (mode == 1)
			break;
		if (failed_inquiries) {
			failed_inquiries--;
			event(1, (uint8_t[]){0x0c}, 1);
			break;
		}
		if (silent_inquiries) {
			silent_inquiries--;
			break;
		}
		uint8_t result[15] = {1, 10, 20, 30, 40, 50, 60, 2, [13] = 0x34, 0x12};
		if (rounds) {
			int round = rounds++;
			if (round >= 3)
				break;
			refuse_name = round == 1;
			result[1] = round == 1 ? 10 : 12;
		}
		if (mode == MANY_DEVICES) {
			for (int i = 11; i < 44; i++) {
				result[1] = i;
				event(2, result, sizeof(result));
			}
			uint8_t extended[255] = {1, 11, 20, 30, 40, 50, 60, 1, [15] = 255, 9};
			event(0x2f, extended, sizeof(extended)); /* Oversized field */
			extended[1] = 12;
			memcpy(extended + 15, (uint8_t[]){2, 1, 0, 4, 9, 'P', 'C', '2'}, 8);
			event(0x2f, extended, sizeof(extended));
		}
		event(2, result, 5);
		event(2, result, sizeof(result));
		event(2, result, sizeof(result));
		event(1, (uint8_t[]){0}, 1);
		break;
	}
	case 0x0402:
		cancelled++;
		event(14, done, 4);
		break;
	case 0x0419: {
		assert(size == 14);
		if (silent_names) {
			silent_names--;
			break;
		}
		if (disconnect_on_name) {
			event(15, status, sizeof(status));
			event(5, (uint8_t[]){0,1,0,0x13}, 4);
			break;
		}
		if (data[4] == 11 || refuse_name) {
			status[0] = 0x0c;
			event(15, status, sizeof(status));
			break;
		}
		event(15, status, sizeof(status));
		uint8_t name[255] = {0, 10, 20, 30, 40, 50, 60, 't', 'e', 's', 't'};
		name[1] = data[4];
		event(7, name, sizeof(name));
		break;
	}
	default:
		if (mode == 2)
			done[3] = 1;
		event(14, done, 4);
	}
	return 0;
}

int platform_bt_write_polled(const uint8_t *data, size_t size) {
	return platform_bt_write(data, size);
}

int platform_bt_read(uint8_t *out, size_t size) {
	assert(size);
	if (failed || atomic_exchange(&rx_fault, false))
		return -EIO;
	if (at == end) {
		at = end = 0;
		/* Counted once its events are read: a test may move the clock on it. */
		if (atomic_exchange(&refusing, false))
			denied++;
		int bytes = stray == 3 ? 0 : atomic_exchange(&stray, 0);
		if (bytes == 1) {
			acl((const uint8_t[200]){4, 4, 4}, 200, 0x20);
			*out = buf[at++];
			return 1;
		} else if (bytes == 2) {
			memset(buf, 0x55, end = 5);
			*out = buf[at++];
			return 1;
		}
		int reason = atomic_exchange(&remote_reason, 0);
		if (reason) {
			event(5, (uint8_t[]){0,1,0,reason}, 4);
		} else if (atomic_exchange(&nudge, false)) {
			acl((const uint8_t[]){1, 0, 77, 0, 0}, 5, 0x20);
		} else if (atomic_exchange(&stranger, false)) {
			event(4, (uint8_t[]){99,20,30,40,50,60,0,0,0,1}, 10);
		} else if (atomic_exchange(&incoming, 0)) {
			event(4, (uint8_t[]){10,20,30,40,50,60,0,0,0,1}, 10);
		} else if (online && mode == 5) {
			mode = 0;
			paused++;
			event(8, (uint8_t[]){0,1,0,0}, 4);
		} else if (atomic_exchange(&resume, false)) {
			event(8, (uint8_t[]){0,1,0,1}, 4);
		} else
			return 0;
	}
	*out = buf[at++];
	return 1;
}

static struct fw89_bluetooth_radio_status wait_for(enum fw89_bt_state state) {
	struct fw89_bluetooth_radio_status s;
	for (int i = 0; i < 300; i++) {
		fw89_bluetooth_get_radio_status(&s);
		if (s.state == state)
			return s;
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	}
	assert(0);
	return s;
}

static struct fw89_bluetooth_radio_status wait_link(enum fw89_bt_link link) {
	struct fw89_bluetooth_radio_status s;
	for (int i = 0; i < 300; i++) {
		fw89_bluetooth_get_radio_status(&s);
		if (s.link == link)
			return s;
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	}
	fprintf(stderr,"waiting for %d saw %d link error %d, state %d err %d, mode %d\n",link,s.link,s.link_error,s.state,s.error,mode);
	assert(0);
	return s;
}

static void test_refusal(void) {
	uint8_t out[20];
	assert(avdtp_refuse((uint8_t[]){0x50, 3, 4, 4}, out) == 4);
	assert(!memcmp(out, (uint8_t[]){0x53, 3, 0, 0x31}, 4));
	assert(avdtp_refuse((uint8_t[]){0x20, 6, 4}, out) == 3);
	assert(!memcmp(out, (uint8_t[]){0x23, 6, 0x31}, 3));
}

/* SBC High is offered only to a sink that takes more than SBC uses. */
static void test_sbc_choices(void) {
	static const struct { uint8_t min, max; unsigned supported; } sinks[] = {
		{2, 53, SINK_SBC | SINK_SBC_HIGH}, {2, 48, SINK_SBC | SINK_SBC_HIGH}, {2, 47, SINK_SBC}, {2, 35, SINK_SBC},
	};
	for (unsigned i = 0; i < sizeof(sinks) / sizeof(sinks[0]); i++) {
		struct avdtp_client client = {0};
		uint8_t out[20];
		assert(avdtp_discover(&client, out) == 2);
		assert(avdtp_response(&client, (uint8_t[]){0x12,1,12,8}, 4, out) == 3);
		assert(avdtp_response(&client, (uint8_t[]){0x22,2, 1,0,7,6,0,0,0xff,0xff,sinks[i].min,sinks[i].max}, 12, out) == 14);
		assert(client.supported == sinks[i].supported);
		avdtp_reset();
	}
}

static void test_headphone_codecs(void) {
	/* Inspect every compatible endpoint before choosing a codec. */
	struct avdtp_client client = {0};
	uint8_t out[20];
	const uint8_t caps[] = {0x22,2, 1,0,7,6,0,0,0xff,0xff,2,53};
	uint8_t aac[] = {0x42,2, 1,0,7,8,0,2,0x80,0,0x84,3,0xe8,0};
	assert(avdtp_discover(&client, out) == 2);
	assert(avdtp_response(&client, (uint8_t[]){0x12,1,12,8,16,8}, 6, out) == 3);
	assert(out[2] == 12);
	assert(avdtp_response(&client, caps, sizeof(caps), out) == 3);
	assert(out[2] == 16);
	aac[0] = 0x32;
	assert(avdtp_response(&client, aac, sizeof(aac), out) == 14);
	assert(client.supported == 7 && out[2] == 12 && out[3] == 4 && out[10] == 0x21);
	assert(avdtp_response(&client, (uint8_t[]){0x43,3,7,0x29}, 4, out) == 16);
	assert(out[2] == 16 && out[3] == 8 && !out[11] && out[12] == 0x84);
	assert(avdtp_response(&client, (uint8_t[]){0x53,3,7,0x29}, 4, out) == 16);
	assert(out[2] == 16 && out[13] == 1 && out[14] == 0xf4 && !out[15]);
	assert(avdtp_response(&client, (uint8_t[]){0x63,3,7,0x29}, 4, out) == -ENOTSUP);
	avdtp_reset();

	client = (struct avdtp_client){.preferred = 2};
	assert(avdtp_discover(&client, out) == 2);
	assert(avdtp_response(&client, (uint8_t[]){0x12,1,12,8,16,8}, 6, out) == 3);
	assert(avdtp_response(&client, caps, sizeof(caps), out) == 3);
	assert(avdtp_response(&client, aac, sizeof(aac), out) == 16);
	assert(client.supported == 7 && out[2] == 16 && out[3] == 8);
	assert(out[13] == 3 && out[14] == 0x6b && !out[15]); /* 224000 fixed */
	avdtp_reset();

	client = (struct avdtp_client){0};
	assert(avdtp_discover(&client, out) == 2);
	assert(avdtp_response(&client, (uint8_t[]){0x12,1,16,8}, 4, out) == 3);
	aac[0] = 0x22;
	aac[11] |= 128; /* MPEG-2 LC, VBR, 256000 bits/s */
	assert(avdtp_response(&client, aac, sizeof(aac), out) == 16);
	assert(out[2] == 16 && out[3] == 8);
	assert(out[10] == 0x80 && out[13] == 0x83 && out[14] == 0xe8 && !out[15]);
	assert(avdtp_response(&client, (uint8_t[]){0x32,3}, 2, out) == 3);
	assert(!avdtp_response(&client, (uint8_t[]){0x42,6}, 2, out));
	assert(avdtp_start(&client, out) == 3);
	assert(!avdtp_response(&client, (uint8_t[]){0x52,7}, 2, out));
	assert(bt_audio_rate() && !bt_sbc_rate());
	assert(!bt_aac_limit()); /* no MPEG-4 passthrough */
	assert(bt_audio_write_bands((int16_t[256]){0}, 256) == -ENOTCONN);
	avdtp_reset();
}

static void *mismatched_volume(void *unused) {
	(void)unused;
	uint8_t cmd[AVRCP_REPLY], out[AVRCP_REPLY];
	for (unsigned i = 0; i < 200; i++) {
		if (!avrcp_poll(cmd)) {
			nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
			continue;
		}
		assert(cmd[9] == 0x50 && cmd[13] == 76);
		cmd[0] |= 2;
		cmd[3] = 9;
		cmd[0] ^= 16;
		assert(!avrcp_command(cmd, 14, out));
		cmd[0] ^= 16;
		cmd[13] += 20;
		assert(!avrcp_command(cmd, 14, out));
		return NULL;
	}
	assert(0);
	return NULL;
}

static void *first_volume(void *cmd) {
	uint8_t out[AVRCP_REPLY];
	while (!avrcp_poll(cmd))
		nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
	((uint8_t *)cmd)[0] |= 2;
	((uint8_t *)cmd)[3] = 9;
	assert(!avrcp_command(cmd, 14, out));
	return NULL;
}

/* AAC frames wait for the first level only: a later one is asked for while they go on. */
static void test_volume_change(uint8_t *packet) {
	uint8_t cmd[AVRCP_REPLY], out[AVRCP_REPLY];
	pthread_t remote;
	assert(!pthread_create(&remote, NULL, first_volume, cmd));
	assert(!bt_audio_write_aac((uint8_t[]){1}, 1, 12, NULL));
	assert(!pthread_join(remote, NULL) && cmd[13] == 76);
	assert(avdtp_packet(packet, 672) > 12);
	/* Larger frames than the limit pass one by one, not for a second on end. */
	unsigned large = 0;
	while (!bt_audio_write_aac((uint8_t[1536]){0}, 1536, 12, NULL)) {
		while (avdtp_packet(packet, 672) > 0)
			;
		large++;
	}
	assert(large > 5 && large < 47 && !avdtp_packet(packet, 672));
	for (unsigned i = 0; i < 3; i++) {
		assert(!bt_audio_write_aac((uint8_t[]){1}, 1, 13 + i, NULL));
		assert(avdtp_packet(packet, 672) > 12);
		assert(avrcp_poll(cmd) == (i ? 0 : 14));
	}
	cmd[0] |= 2;
	cmd[3] = 9;
	assert(!avrcp_command(cmd, 14, out));
	/* The last level follows the answer to the first. */
	assert(!bt_audio_write_aac((uint8_t[]){1}, 1, 15, NULL));
	assert(avdtp_packet(packet, 672) > 12);
	assert(avrcp_poll(cmd) == 14 && cmd[13] == 95);
	/* A sink that stops answering cannot receive an unadjusted frame. */
	nanosleep(&(struct timespec){.tv_sec = 1, .tv_nsec = 50000000}, NULL);
	assert(bt_audio_write_aac((uint8_t[]){1}, 1, 15, NULL) == -ETIMEDOUT);
	assert(!avdtp_packet(packet, 672));
}

static size_t local_gain(const uint8_t **data, size_t bytes) {
	static const uint8_t quiet[] = {0x51, 0x12};
	assert(bt_aac_limit() == 327680); /* can take the Bluetooth lock */
	if (bytes != 2 || (*data)[0] != 0xff)
		return 0;
	*data = quiet;
	return sizeof(quiet);
}

static void test_local_gain(uint8_t *out) {
	assert(bt_audio_write_aac((uint8_t[]){1}, 1, 12, local_gain) == -ENOTSUP);
	assert(!avdtp_packet(out, 672));
	assert(!bt_audio_write_aac((uint8_t[]){0xff, 0xff}, 2, 12, local_gain));
	assert(avdtp_packet(out, 672) == 21);
	/* The 45-bit LATM header and length octet precede the adjusted data. */
	assert(((out[18] * 256 + out[19]) >> 3 & 255) == 0x51);
	assert(((out[19] * 256 + out[20]) >> 3 & 255) == 0x12);
}

static unsigned remote_level;

static int set_remote_level(unsigned level) {
	remote_level = level;
	return 0;
}

static void test_notification(void) {
	uint8_t cmd[AVRCP_REPLY], out[AVRCP_REPLY];
	uint8_t report[] = {0,0x11,0x0e,15,0x48,0,0,0x19,0x58,0x31,0,0,2,13,53};
	bt_volume_handler(set_remote_level);
	assert(avrcp_poll(cmd) == 18 && cmd[9] == 0x31 && cmd[13] == 13);
	report[0] = cmd[0] | 2;
	assert(!avrcp_command(report, sizeof(report), out));
	assert(!remote_level && !avrcp_poll(cmd));
	report[3] = 13;
	report[0] ^= 16;
	assert(!avrcp_command(report, sizeof(report), out));
	assert(!remote_level);
	report[0] ^= 16;
	assert(!avrcp_command(report, sizeof(report), out));
	assert(remote_level == 8 && avrcp_poll(cmd) == 18);
	assert(bt_audio_gain(12, 1234) == 32768 && !avrcp_poll(cmd));
	assert(bt_audio_gain(8, 1234) == 32768 && !avrcp_poll(cmd));
	report[14] = 127;
	assert(!avrcp_command(report, sizeof(report), out));
	assert(remote_level == 8);
	report[0] = cmd[0] | 2;
	report[3] = 10;
	assert(!avrcp_command(report, sizeof(report), out));
	assert(!avrcp_poll(cmd));
	/* Its own level goes on until it answers. Silence doesn't wait for it. */
	assert(bt_audio_gain(9, 1234) == 32768 && !bt_audio_gain(0, 0));
	assert(avrcp_poll(cmd) == 14 && cmd[9] == 0x50 && cmd[13] == 57);
	assert(bt_audio_gain(9, 1234) == 32768);
	cmd[0] |= 2;
	cmd[3] = 9;
	assert(!avrcp_command(cmd, 14, out));
	assert(bt_audio_gain(9, 1234) == 32768);
	/* No answer for a second: the player's level, until it comes after all. */
	assert(bt_audio_gain(5, 1234) == 32768 && avrcp_poll(cmd) == 14);
	elapsed += 2;
	assert(bt_audio_gain(5, 1234) == 1234 && !avrcp_poll(out));
	cmd[0] |= 2;
	cmd[3] = 9;
	assert(!avrcp_command(cmd, 14, out));
	assert(bt_audio_gain(5, 1234) == 32768);
	bt_volume_handler(NULL);
	avrcp_closed();
}

/* A decoded track: the headset reports 0 and stays silent until the source sets a level. */
static void test_initial_volume(void) {
	uint8_t cmd[AVRCP_REPLY], out[AVRCP_REPLY];
	uint8_t report[] = {0,0x11,0x0e,15,0x48,0,0,0x19,0x58,0x31,0,0,2,13,0};
	bt_volume_handler(set_remote_level);
	remote_level = 99;
	assert(bt_audio_gain(12, 1234) == 1234);
	assert(avrcp_poll(cmd) == 18 && cmd[9] == 0x31);
	assert(bt_audio_gain(12, 1234) == 1234 && !avrcp_poll(cmd));
	report[0] = cmd[0] | 2;
	assert(!avrcp_command(report, sizeof(report), out));
	assert(!avrcp_poll(cmd));
	assert(bt_audio_gain(12, 1234) == 1234);
	assert(avrcp_poll(cmd) == 14 && cmd[9] == 0x50 && cmd[13] == 76);
	assert(bt_audio_gain(12, 1234) == 1234 && !avrcp_poll(cmd));
	cmd[0] |= 2;
	cmd[3] = 9;
	cmd[13] = 72; /* the nearest of the headset's 16 steps */
	assert(!avrcp_command(cmd, 14, out));
	assert(bt_audio_gain(12, 1234) == 32768 && !avrcp_poll(cmd));
	assert(remote_level == 99);
	/* Stays at zero although asked for more. */
	assert(bt_audio_gain(1, 1234) == 32768);
	assert(avrcp_poll(cmd) == 14 && cmd[13] == 6);
	cmd[0] |= 2;
	cmd[3] = 9;
	cmd[13] = 0;
	assert(!avrcp_command(cmd, 14, out));
	assert(bt_audio_gain(1, 1234) == 1234 && !avrcp_poll(cmd));
	avrcp_closed();
	/* No volume events: nothing to set. */
	assert(avrcp_poll(cmd) == 18);
	report[0] = cmd[0] | 2;
	report[3] = 8;
	assert(!avrcp_command(report, sizeof(report), out));
	assert(bt_audio_gain(12, 1234) == 1234 && !avrcp_poll(cmd));
	remote_level = 0;
	bt_volume_handler(NULL);
	avrcp_closed();
}

static unsigned bitrate(void) {
	unsigned rate = 0, kbps = 0;
	bool aac;
	avdtp_format(&rate, &aac, &kbps);
	return rate ? kbps : 0;
}

static void test_aac_endpoints(void) {
	/* A 160 kbit/s MPEG-4 endpoint and a 256 kbit/s MPEG-2 endpoint. */
	const uint8_t low[] = {0x22,2, 1,0,7,8,0,2,0x40,1,4,0x82,0x71,0};
	const uint8_t high[] = {0x32,2, 1,0,7,8,0,2,0x80,1,4,0x83,0xe8,0};
	const uint8_t endpoints[] = {0x12,1,12,8,16,8};
	for (unsigned count = 1; count <= 2; count++) {
		for (unsigned direct = 0; direct <= 1; direct++) {
			struct avdtp_client client = {.preferred = 2};
			uint8_t out[20];
			bt_aac_source(direct ? 44100 : 0, direct ? 96000 : 0);
			assert(avdtp_discover(&client, out) == 2);
			assert(avdtp_response(&client, endpoints, 2 + 2 * count, out) == 3);
			int n = avdtp_response(&client, low, sizeof(low), out);
			if (count == 2) {
				assert(n == 3);
				n = avdtp_response(&client, high, sizeof(high), out);
			}
			assert(n == 16);
			if (direct)
				assert(out[2] == 12 && out[13] == 0x82 && out[14] == 0x71 && !out[15]);
			else if (count == 2)
				assert(out[2] == 16 && out[13] == 0x83);
			else
				assert(out[2] == 12 && out[13] == 1 && out[14] == 0xf4 && !out[15]);
			avdtp_reset();
		}
	}
	bt_aac_source(0, 0);
}

/* One complete LATM unit per RTP packet. The 45-bit header is followed by
 * one length byte plus another for each full 255 bytes of the access unit. */
static unsigned aac_packet(unsigned index) {
	uint8_t out[672];
	int n = avdtp_packet(out, sizeof(out));
	assert(n > 19 && n <= 672 && out[1] == 0xe0);
	assert(out[2] * 256u + out[3] == index);
	unsigned timestamp = ((unsigned)out[4] << 24) | (out[5] << 16) | (out[6] << 8) | out[7];
	assert(timestamp == index * 1024);
	return n - 19 - (n - 19) / 256;
}

static void test_aac_fixed(void) {
	/* A 192000-bit/s sink takes exactly 512 raw bytes per frame at 48 kHz. */
	uint8_t out[672];
	struct avdtp_client client = {.preferred = 2};
	const uint8_t caps[] = {0x22,2, 1,0,7,8,0,2,0x80,0,0x84,2,0xee,0};
	assert(avdtp_discover(&client, out) == 2);
	assert(avdtp_response(&client, (uint8_t[]){0x12,1,16,8}, 4, out) == 3);
	assert(avdtp_response(&client, caps, sizeof(caps), out) == 16);
	assert(out[13] == 2 && out[14] == 0xee && !out[15]);
	assert(avdtp_response(&client, (uint8_t[]){0x32,3}, 2, out) == 3);
	assert(!avdtp_response(&client, (uint8_t[]){0x42,6}, 2, out));
	assert(avdtp_start(&client, out) == 3);
	assert(!avdtp_response(&client, (uint8_t[]){0x52,7}, 2, out));
	for (unsigned i = 0; i < 3; i++) {
		assert(!bt_audio_write((int16_t[2048]){0}, 2048));
		assert(aac_packet(i) == 512);
		assert(bitrate() == 192);
	}
	avdtp_reset();
}

static void test_aac_packets(unsigned rate, unsigned limit) {
	const uint8_t config[] = {0,3,8,8, 1,0,7,8,0,2,0x40,rate == 44100,rate == 44100 ? 4 : 0x84,
	                          128 | (limit >> 16),limit >> 8,limit};
	uint8_t out[672];
	packet_ms = 10000;
	assert(avdtp_command(config, sizeof(config), out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,6,8}, 3, out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,7,8}, 3, out, true) == 2);
	int16_t pcm[2048];
	unsigned state = 42, count = 0, bytes = 0;
	while (count * 1024 < rate) {
		for (unsigned i = 0; i < 2048; i++) {
			state = state * 1664525u + 1013904223u;
			pcm[i] = state >> 16;
		}
		assert(!bt_audio_write(pcm, 2048));
		unsigned n = aac_packet(count++);
		assert(n <= 651 && n * rate <= limit * 128);
		bytes += n;
		packet_ms += 1024000 / rate;
	}
	assert(bitrate() == (bytes * rate / (count * 128) + 500) / 1000);
	if (limit == 327680) {
		assert(bitrate() > 140);
		/* A long queue alone is not evidence of a slow controller.
		 * Keep full quality under CPU load, with two isolated pauses
		 * and when frequent waits do not cost us any audio time. */
		assert(!bt_audio_write(pcm, 2048));
		assert(!bt_audio_write(pcm, 2048));
		for (unsigned i = 0; i < 72; i++) {
			assert(!bt_audio_write(pcm, 2048));
			assert(aac_packet(count++) > 315);
			packet_ms += i < 24 ? 29 : 1024000 / rate;
			if (i == 26 || i == 30) {
				packet_ms += 150;
				avdtp_starved(150000);
			} else if (i >= 48) {
				avdtp_starved(13000);
			}
		}
		assert(aac_packet(count++) > 315);
		assert(aac_packet(count++) > 315);
		/* Two buffers per packet at 70 ACL/s take 29 ms, including
		 * only 11 ms without credits. Also exercise a much slower link.
		 * The smaller budget must survive an idle encoder close. */
		assert(!bt_audio_write(pcm, 2048));
		assert(!bt_audio_write(pcm, 2048));
		for (unsigned i = 0; i < 24; i++) {
			assert(!bt_audio_write(pcm, 2048));
			unsigned n = aac_packet(count++);
			assert(i < (rate == 44100 ? 18u : 6u) || n <= 315);
			packet_ms += rate == 44100 ? 29 : 40;
			avdtp_starved(rate == 44100 ? 11000 : 37000);
		}
		assert(aac_packet(count++) <= 315);
		assert(aac_packet(count++) <= 315);
		packet_ms += 600;
		avdtp_wait();
		bool raised = false;
		for (unsigned i = 0; i < 45; i++) {
			/* At 48 kHz the producer sometimes delivers a pair of frames
			 * together. The link still drains one per packet on time. */
			if (rate != 48000 || i % 4 != 3)
				assert(!bt_audio_write(pcm, 2048));
			if (rate == 48000 && i % 4 == 2)
				assert(!bt_audio_write(pcm, 2048));
			unsigned n = aac_packet(count++);
			assert(i >= 20 || n <= 315);
			raised |= n > 315;
			packet_ms += 1024000 / rate;
			avdtp_idle(15000);
		}
		assert(raised);
		/* At 44.1 kHz the probe loses 20 ms in seven packets. At
		 * 48 kHz the deficit is below a frame even after 500 ms. */
		assert(!bt_audio_write(pcm, 2048));
		assert(!bt_audio_write(pcm, 2048));
		unsigned deadline = rate == 44100 ? 12 : 40;
		for (unsigned i = 0; i < deadline + 4; i++) {
			assert(!bt_audio_write(pcm, 2048));
			unsigned n = aac_packet(count++);
			assert(i < deadline || n <= 315);
			packet_ms += rate == 44100 ? 26 : 22;
			avdtp_starved(10000);
		}
		/* With the 48 kHz encoder busy even a healthy link can spend
		 * 30% of each frame waiting for credits. Try again within five
		 * seconds of real-time delivery even after repeated failures. */
		for (unsigned attempt = 0; attempt < 4; attempt++) {
			raised = false;
			for (unsigned i = 0; i * 1024000 < rate * 5300; i++) {
				assert(!bt_audio_write(pcm, 2048));
				packet_ms += 1024000 / rate;
				avdtp_starved(7000);
				if (aac_packet(count++) > 315) {
					raised = true;
					break;
				}
			}
			assert(raised);
			for (unsigned i = 0; i < 16; i++) {
				assert(!bt_audio_write(pcm, 2048));
				packet_ms += 35;
				avdtp_starved(24000);
				unsigned n = aac_packet(count++);
				assert(i < 10 || n <= 315);
			}
		}
		/* When one buffer per packet cannot keep up, stay there. */
		for (unsigned i = 0; i < 200; i++) {
			assert(!bt_audio_write(pcm, 2048));
			packet_ms += 30;
			avdtp_starved(10000);
			assert(aac_packet(count++) <= 315);
		}
	}
	avdtp_reset();
	packet_ms = 0;
}

static void test_passthrough(void) {
	const uint8_t caps[] = {0x22,2, 1,0,7,6,0,0,0xff,0xff,2,53};
	const uint8_t aac[] = {0x32,2, 1,0,7,8,0,2,0x40,1,0x84,0x85,0,0};
	static const unsigned cases[][4] = {
		/* source Hz, bits/s, preference, expected SetConfiguration size */
		{48000,128000,0,16}, {44100,256000,0,16}, {44100,400000,0,14},
		{0,0,0,14}, {44100,128000,1,14}, {0,0,2,16},
	};
	uint8_t out[672];
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		const unsigned *p = cases[i];
		struct avdtp_client client = {.preferred = p[2]};
		bt_aac_source(p[0], p[1]);
		assert(avdtp_discover(&client, out) == 2);
		assert(avdtp_response(&client, (uint8_t[]){0x12,1,12,8,16,8}, 6, out) == 3);
		assert(avdtp_response(&client, caps, sizeof(caps), out) == 3);
		assert(avdtp_response(&client, aac, sizeof(aac), out) == (int)p[3]);
		if (p[3] == 16) {
			assert(out[10] == 0x40 && out[11] == (p[0] == 48000 ? 0 : 1));
			assert(out[13] == 0x85);
		}
		avdtp_reset();
	}
	const uint8_t cfg[] = {0,3,8,8, 1,0,7,8,0,2,0x40,1,4,0x85,0,0};
	assert(avdtp_command(cfg, sizeof(cfg), out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,6,8}, 3, out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,7,8}, 3, out, true) == 2);
	test_initial_volume();
	test_notification();
	assert(bt_aac_limit() == 327680 && bitrate() == 128);
	assert(!avdtp_packet(out, sizeof(out)));
	pthread_t remote;
	assert(!pthread_create(&remote, NULL, mismatched_volume, NULL));
	assert(bt_audio_write_aac((uint8_t[]){1}, 1, 12, NULL) == -ENOTSUP);
	assert(!pthread_join(remote, NULL));
	assert(!avdtp_packet(out, sizeof(out)));
	test_local_gain(out);
	avrcp_closed();
	test_volume_change(out);
	test_local_gain(out);
	avrcp_closed();
	/* With no controller channel the first raw frame must never escape. */
	assert(bt_audio_write_aac((uint8_t[]){1}, 1, 12, NULL) == -ETIMEDOUT);
	assert(!avdtp_packet(out, sizeof(out)));
	test_local_gain(out);
	avdtp_reset();
}

static int question(unsigned type, unsigned pdu, unsigned what, uint8_t *out) {
	uint8_t p[18] = {0x70,0x11,0x0e,type,0x48,0,0,0x19,0x58,pdu,0,0,pdu == 0x31 ? 5 : 1,what};
	return avrcp_command(p, pdu == 0x31 ? 18 : pdu == 0x30 ? 13 : 14, out);
}

/* Every attribute that the sink asked for comes back, in its order. */
static void test_attributes(void) {
	uint8_t p[22 + 4 * 9] = {0x70, 0x11, 0x0e, 1, 0x48, 0, 0, 0x19, 0x58, 0x20, 0, 0, 9 + 4 * 9, [21] = 9};
	uint8_t out[AVRCP_REPLY];

	p[21] = 3;
	p[25] = 2;
	p[29] = 0x7f; /* there is none */
	p[33] = 7;
	assert(avrcp_command(p, 34, out) == 13 + 1 + 2 * 8);
	assert(out[3] == 12 && out[9] == 0x20 && out[12] == 17 && out[13] == 2);
	assert(!memcmp(out + 14, (uint8_t[]){0,0,0,2,0,106,0,0, 0,0,0,7,0,106,0,0}, 16));
	/* More than there are, a cut packet, and none named: all of them. */
	p[21] = 9;
	for (unsigned i = 0; i < 9; i++)
		p[25 + 4 * i] = 1 + i % 7;
	assert(avrcp_command(p, sizeof(p), out) == 13 + 1 + 7 * 8 && out[13] == 7);
	assert(avrcp_command(p, 28, out) == 13 + 1 + 8);
	p[21] = 0;
	assert(avrcp_command(p, 22, out) == 13 + 1 + 7 * 8 && out[13] == 7 && out[14 + 6 * 8 + 3] == 7);
}

static unsigned song_count;
static struct bt_song playing;
static unsigned songs_count(void) {
	return song_count;
}
static bool songs_now(struct bt_song *out) {
	*out = playing;
	return playing.title != NULL;
}

/* A sink's display: the song's texts, cut to one packet, and a word at each change. */
static void test_song(void) {
	static const struct bt_songs source = {songs_count, songs_now};
	uint8_t ask[22] = {0x70, 0x11, 0x0e, 1, 0x48, 0, 0, 0x19, 0x58, 0x20, 0, 0, 9};
	uint8_t out[AVRCP_REPLY];
	char text[200];

	bt_song_handler(&source);
	assert(avrcp_command(ask, sizeof(ask), out) == 13 + 1 + 7 * 8);
	assert(question(3, 0x31, 2, out) == 22 && out[3] == 15 && !avrcp_poll(out));
	song_count++; /* a new song, not read yet */
	assert(!avrcp_poll(out));
	playing = (struct bt_song){.title = "Песня", .artist = "A", .album = "", .genre = "Rock",
	        .duration_ms = 61000, .place = 2, .songs = 15};
	song_count++;
	assert(avrcp_poll(out) == 22 && out[0] == 0x72 && out[3] == 13 && out[9] == 0x31 && out[13] == 2);
	song_count++;
	assert(!avrcp_poll(out)); /* one answer for each registration */
	int n = avrcp_command(ask, sizeof(ask), out);
	assert(n == 13 + 1 + 7 * 8 + 10 + 1 + 0 + 1 + 2 + 4 + 5 && out[12] == n - 13 && !out[11]);
	const uint8_t want[] = "\0\0\0\1\0\152\0\12Песня\0\0\0\2\0\152\0\1A\0\0\0\3\0\152\0\0"
	                       "\0\0\0\4\0\152\0\1" "2\0\0\0\5\0\152\0\2" "15\0\0\0\6\0\152\0\4Rock"
	                       "\0\0\0\7\0\152\0\5" "61000";
	assert(!memcmp(out + 14, want, sizeof(want) - 1));

	/* Long ones end with a whole character and leave the packet its size. */
	for (unsigned i = 0; i < 198; i += 2)
		memcpy(text + i, "я", 2);
	text[198] = 0;
	playing.title = playing.artist = playing.album = playing.genre = text;
	n = avrcp_command(ask, sizeof(ask), out);
	assert(n > 255 && n <= AVRCP_REPLY && (out[11] << 8 | out[12]) == n - 13);
	assert(out[14 + 7] == 80 && (out[14 + 8 + 79] & 0xC0) == 0x80);
	avrcp_room(101);
	n = avrcp_command(ask, sizeof(ask), out);
	assert(n == 101 && out[14 + 7] == 30); /* and the place */
	avrcp_room(48);
	assert(avrcp_command(ask, sizeof(ask), out) == 13 + 1 + 7 * 8);
	avrcp_room(672);
	bt_song_handler(NULL);
	avrcp_closed();
}

/* A headset that muted itself asks how the player stands and waits for a change. */
static void test_player_status(void) {
	const uint8_t config[] = {0,3,4,8,1,0,7,6,0,0,0x22,0x15,2,53};
	const int16_t pcm[768] = {0};
	uint8_t out[672];
	assert(question(1, 0x10, 3, out) == 17 && out[0] == 0x72 && out[3] == 12);
	assert(!memcmp(out + 9, (uint8_t[]){0x10,0,0,4,3,2,1,2}, 8));
	assert(question(1, 0x10, 2, out) == 18 && !memcmp(out + 13, (uint8_t[]){2,1,0,0x19,0x58}, 5));
	assert(question(1, 0x10, 7, out) == 14 && out[3] == 10);
	assert(question(3, 0x31, 9, out) == 14 && out[3] == 10);
	assert(question(3, 0x31, 2, out) == 22 && out[3] == 15);
	assert(question(1, 0x20, 0, out) == 13 + 57 && out[3] == 12);
	test_attributes();
	assert(question(0, 0x50, 0, out) == 8 + 3 && out[3] == 8);
	assert(question(3, 0x31, 1, out) == 15 && out[3] == 15 && out[14] == 2);
	assert(!avrcp_poll(out));
	assert(avdtp_command(config, sizeof(config), out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,6,4}, 3, out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,7,4}, 3, out, true) == 2);
	assert(!avrcp_poll(out) && !bt_audio_write(pcm, 768));
	assert(avrcp_poll(out) == 15 && out[0] == 0x72 && out[3] == 13 && out[9] == 0x31);
	assert(out[13] == 1 && out[14] == 1);
	/* One answer for each registration. */
	elapsed += 2;
	assert(!avrcp_poll(out));
	assert(question(1, 0x30, 0, out) == 22 && out[13] == 0xff && out[21] == 2);
	assert(!bt_audio_write(pcm, 768));
	assert(question(3, 0x31, 1, out) == 15 && out[14] == 1 && !avrcp_poll(out));
	elapsed += 2;
	assert(avrcp_poll(out) == 15 && out[14] == 2);
	avdtp_reset();
	avrcp_closed();
}

/* The queue stays half full for SECONDS, STARVED ms of each without credits: the bitpool of the last
 * packet. */
static unsigned long_queue(unsigned seconds, unsigned starved) {
	const int16_t pcm[768] = {0};
	uint8_t out[672] = {0};
	while (avdtp_packet(out, sizeof(out)) > 0)
		;
	out[15] = 0;
	for (unsigned i = 0; i < 6; i++)
		assert(!bt_audio_write(pcm, 768));
	for (unsigned i = 0; i < seconds; i++) {
		elapsed += i != 0;
		avdtp_starved(i ? starved * 1000 : 0);
		assert(avdtp_packet(out, sizeof(out)) > 15);
		for (unsigned j = 0; j < out[12]; j++)
			assert(!bt_audio_write(pcm, 256));
	}
	return out[15];
}

static unsigned slow_link(unsigned seconds) {
	return long_queue(seconds, 900);
}

/* As a slow link, but every second carries more than a second of music. */
static unsigned filling_link(unsigned seconds) {
	const int16_t pcm[768] = {0};
	uint8_t out[672] = {0};
	long_queue(1, 0);
	for (unsigned i = 0; i < seconds; i++) {
		for (unsigned j = 0; j < 130; j++) {
			assert(avdtp_packet(out, sizeof(out)) > 15);
			for (unsigned k = 0; k < out[12]; k++)
				assert(!bt_audio_write(pcm, 256));
		}
		elapsed++;
		avdtp_starved(900000);
	}
	return avdtp_packet(out, sizeof(out)) > 15 ? out[15] : 0;
}

/* It keeps up for SECONDS. */
static unsigned good_link(unsigned seconds) {
	const int16_t pcm[768] = {0};
	uint8_t out[672] = {0}, last = 0;
	while (avdtp_packet(out, sizeof(out)) > 0)
		;
	for (unsigned i = 0; i < seconds; i++) {
		assert(!bt_audio_write(pcm, 768) && !bt_audio_write(pcm, 768));
		elapsed++;
		while (avdtp_packet(out, sizeof(out)) > 0)
			last = out[15];
	}
	return last;
}

static void start_sbc_clock(unsigned minimum) {
	const uint8_t config[] = {0,3,4,8,1,0,7,6,0,0,0x21,0x15,minimum,53};
	uint8_t out[672];
	packet_ms = 10000;
	assert(avdtp_command(config, sizeof(config), out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,6,4}, 3, out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,7,4}, 3, out, true) == 2);
}

static void fill_queue(void) {
	const int16_t pcm[768] = {0};
	uint8_t out[672];
	while (avdtp_packet(out, sizeof(out)) > 0)
		;
	for (unsigned i = 0; i < 6; i++)
		assert(!bt_audio_write(pcm, 768));
}

/* Keep 2304 stereo samples queued while the controller delivers PACKETS. */
static void congested(unsigned packets, unsigned ms, unsigned waited, unsigned pool) {
	const int16_t pcm[1536] = {0};
	uint8_t out[672];
	unsigned start = packet_ms;
	unsigned span = ms < 500 ? ms : 500;
	for (unsigned i = 0; i < packets; i++) {
		assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == pool);
		assert(!bt_audio_write(pcm, out[12] * 256));
		packet_ms = start + (i + 1) * span / packets;
	}
	packet_ms = start + ms; /* no more packets after the first 500 ms */
	avdtp_starved(waited * 1000);
}

/* At 44.1 kHz, 56 three-frame packets carry 487 ms of sound. */
static void test_brief_delay(void) {
	uint8_t out[672];
	start_sbc_clock(2);
	fill_queue();
	congested(56, 500, 260, 47);
	assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == 47 && bitrate() == 295);
	assert(avdtp_command((uint8_t[]){0,9,4}, 3, out, true) == 2);
	packet_ms += 500;
	assert(avdtp_command((uint8_t[]){0,7,4}, 3, out, true) == 2);
	fill_queue();
	congested(56, 500, 260, 47);
	assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == 47);
	/* Draining the queue also cancels the first observation. */
	fill_queue();
	congested(56, 500, 260, 47);
	congested(56, 500, 260, 47);
	assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == 33 && bitrate() == 218);
	avdtp_reset();
	packet_ms = 0;
}

/* A packet at a time, at the rate of the sound. */
static unsigned flowing(unsigned ms, unsigned idle_percent) {
	uint8_t out[672] = {0};
	const int16_t pcm[1536] = {0};
	unsigned start = packet_ms, frames = 0;
	while (avdtp_packet(out, sizeof(out)) > 0)
		;
	assert(!bt_audio_write(pcm, 1536));
	while (packet_ms - start < ms) {
		assert(avdtp_packet(out, sizeof(out)) > 15);
		frames += out[12];
		assert(!bt_audio_write(pcm, out[12] * 256));
		unsigned next = start + frames * 128 * 1000 / 44100;
		avdtp_idle((next - packet_ms) * 10 * idle_percent);
		packet_ms = next;
	}
	return out[15];
}

/* The E71 delivered only 28 five-frame packets in 550 ms after trying 25.
 * The last 5.36 s then had no wait at all, but stayed at 20. */
static void test_recovery_after_retry(void) {
	uint8_t out[672];
	start_sbc_clock(2);
	fill_queue();
	congested(44, 500, 423, 47);
	congested(33, 500, 423, 33);
	congested(33, 560, 489, 25);
	assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == 20);
	unsigned pool = 20;
	for (unsigned i = 0; i < 35 && pool == 20; i++)
		pool = flowing(100, 0);
	assert(pool == 25);
	fill_queue();
	congested(28, 550, 458, 25);
	assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == 20);
	assert(flowing(5360, 0) == 47 && bitrate() == 295);
	avdtp_reset();
	packet_ms = 0;
}

static void test_rate_recovery(void) {
	uint8_t out[672];
	start_sbc_clock(2);
	fill_queue();
	/* The last two intervals reproduce the 44.1 kHz headset trace. */
	congested(44, 500, 423, 47);
	congested(33, 500, 423, 33);
	congested(33, 560, 489, 25);
	assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == 20);
	assert(flowing(4000, 0) == 47 && bitrate() == 295);

	/* The top rate fails soon after a probe. Keep its backoff, but let
	 * the stronger link return from 25 to 33 without that penalty. */
	fill_queue();
	congested(44, 500, 423, 47);
	congested(33, 500, 423, 33);
	assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == 25);
	assert(flowing(1500, 0) == 33);
	/* A failed probe still gets 30 s of backoff without evidence of recovery. */
	packet_ms += 29000;
	assert(flowing(100, 0) == 33);
	packet_ms += 1000;
	assert(flowing(100, 0) == 47);
	avdtp_reset();
	packet_ms = 0;
}

static void test_controller_capacity(void) {
	uint8_t out[672];
	/* Two late returns on restart accounted for 282 of 300 ms. Nine packets
	 * carried only 78 ms, yet the following packets caught up at full rate. */
	start_sbc_clock(2);
	fill_queue();
	congested(6, 140, 130, 47);
	congested(3, 160, 152, 47);
	assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == 47);
	assert(flowing(700, 50) == 47);
	avdtp_reset();

	/* The same shortfall spread across many waits needs an early downshift. */
	start_sbc_clock(2);
	fill_queue();
	congested(9, 300, 0, 47);
	for (unsigned i = 0; i < 6; i++)
		avdtp_starved(47000);
	assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == 20);
	avdtp_reset();

	/* Same 217 ms of sound in 510 ms, but one late completion only costs one step. */
	start_sbc_clock(2);
	fill_queue();
	congested(25, 510, 453, 47);
	assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == 33);
	assert(flowing(700, 10) == 33); /* less than the extra quarter needed */
	assert(flowing(700, 50) == 47);
	avdtp_reset();

	/* Repeated waits in the E71 log, longest 139 ms. At 49 packets/s even
	 * five frames each would fall short. Respect a stricter sink minimum. */
	static const unsigned cases[][2] = {{2, 20}, {30, 33}};
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		start_sbc_clock(cases[i][0]);
		fill_queue();
		congested(25, 510, 0, 47);
		avdtp_starved(139000);
		avdtp_starved(120000);
		avdtp_starved(100000);
		avdtp_starved(94000);
		assert(avdtp_packet(out, sizeof(out)) > 15 && out[15] == cases[i][1]);
		assert(flowing(2000, 50) == 47);
		avdtp_reset();
	}
	packet_ms = 0;
}

static void test_slow_link(void) {
	const uint8_t config[] = {0,3,4,8,1,0,7,6,0,0,0x21,0x15,2,53};
	const int16_t pcm[768] = {0};
	uint8_t out[672];
	assert(avdtp_command(config, sizeof(config), out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,6,4}, 3, out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,7,4}, 3, out, true) == 2);
	/* A long queue that drains is no slow link. Then four, five and six frames a packet, and no less. */
	assert(good_link(30) == 47 && !slow_link(0) && good_link(1) == 47);
	/* Nor is one that waits for this thread, not for the radio. */
	assert(long_queue(30, 0) == 47 && good_link(1) == 47 && long_queue(30, 400) == 47);
	/* Nor one that fills the sink's buffer. */
	assert(good_link(1) == 47 && filling_link(5) == 47);
	assert(good_link(1) == 47 && bitrate() == 295 && slow_link(2) == 33 && bitrate() == 218);
	assert(good_link(10) == 33 && good_link(6) == 47);
	/* The rate comes back although the queue stays long. */
	assert(good_link(1) == 47 && slow_link(2) == 33 && long_queue(40, 0) == 47);
	good_link(1);
	assert(slow_link(20) == 20);
	/* Full packets only, until no more sound comes. */
	good_link(1);
	assert(!bt_audio_write(pcm, 768) && !avdtp_packet(out, sizeof(out)) && avdtp_wait() > 1);
	elapsed++;
	assert(avdtp_wait() == 1 && avdtp_packet(out, sizeof(out)) > 0 && out[12] == 3);
	/* Sparse sound cannot prove the link can carry a higher rate. Wait
	 * 15 seconds per step from the last congestion at the minimum. */
	assert(good_link(8) == 20 && good_link(8) == 25);
	assert(good_link(15) == 33 && good_link(15) == 47);
	avdtp_reset();
}

/* The SBC frame of a song's third 128 frames, sent as PCM after the first 256: as PCM, or as
 * subbands with the frames before the third (bt_audio_history()), without them, or with ones that
 * further subbands have made out of date. */
enum before { PCM, HISTORY, BANDS, OLD_HISTORY };
static void third_frame(enum before how, uint8_t *frame) {
	static const uint8_t config[] = {0,3,4,8,1,0,7,6,0,0,0x22,0x15,53,53};
	int16_t song[768];
	uint8_t out[672];

	for (unsigned i = 0; i < 768; i++)
		song[i] = (int16_t)((i / 2 * 5003 + i % 2 * 977) % 20011 - 10005);
	assert(avdtp_command(config, sizeof(config), out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,6,4}, 3, out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,7,4}, 3, out, true) == 2);
	assert(!(how == PCM ? bt_audio_write : bt_audio_write_bands)(song, 512));
	elapsed++;
	assert(avdtp_packet(out, sizeof(out)) == 13 + 2 * 118);
	if (how == HISTORY || how == OLD_HISTORY)
		bt_audio_history(song + 512 - 2 * BT_AUDIO_HISTORY);
	if (how == OLD_HISTORY) {
		assert(!bt_audio_write_bands(song, 256));
		elapsed++;
		assert(avdtp_packet(out, sizeof(out)) == 13 + 118);
	}
	assert(!bt_audio_write(song + 512, 256));
	elapsed++;
	assert(avdtp_packet(out, sizeof(out)) == 13 + 118);
	memcpy(frame, out + 13, 118);
	avdtp_reset();
}

static void test_sbc_packets(void) {
	/* Phone-initiated presets, including both ends of a narrower sink range. */
	static const unsigned cases[][4] = {
		{1, 2, 53, 47}, {3, 2, 53, 53}, {1, 50, 53, 50}, {3, 2, 45, 45}};
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		const unsigned *p = cases[i];
		struct avdtp_client client = {.preferred = p[0]};
		uint8_t caps[] = {0x22,2,1,0,7,6,0,0,0xff,0xff,p[1],p[2]};
		uint8_t packet[672];
		const int16_t samples[768] = {0};
		assert(avdtp_discover(&client, packet) == 2);
		assert(avdtp_response(&client, (uint8_t[]){0x12,1,12,8}, 4, packet) == 3);
		assert(avdtp_response(&client, caps, sizeof(caps), packet) == 14);
		assert(avdtp_response(&client, (uint8_t[]){0x32,3}, 2, packet) == 3);
		assert(!avdtp_response(&client, (uint8_t[]){0x42,6}, 2, packet));
		assert(avdtp_start(&client, packet) == 3);
		assert(!avdtp_response(&client, (uint8_t[]){0x52,7}, 2, packet));
		assert(!bt_audio_write(samples, 768));
		int n = avdtp_packet(packet, sizeof(packet));
		assert(n > 15 && n + 4 <= 339 && packet[15] == p[3]);
		assert(packet[12] == (p[3] > BITPOOL ? 2 : 3));
		avdtp_reset();
	}
	/* Stereo, 16 blocks, 8 subbands, bitpool 53 gives 118 bytes per frame. */
	const uint8_t config[] = {0,3,4,8,1,0,7,6,0,0,0x22,0x15,53,53};
	const int16_t pcm[1024] = {0};
	uint8_t out[672];
	assert(avdtp_command(config, sizeof(config), out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,6,4}, 3, out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,7,4}, 3, out, true) == 2);
	assert(!bt_audio_write(pcm, 1024));
	assert(avdtp_packet(out, 13 + 117) == -EMSGSIZE);
	assert(avdtp_packet(out, 13 + 3 * 118 - 1) == 13 + 2 * 118);
	assert(out[12] == 2 && out[3] == 0 && out[6] == 0 && out[7] == 0);
	assert(avdtp_packet(out, 13 + 118) == 13 + 118);
	assert(out[12] == 1 && out[3] == 1 && out[6] == 1 && out[7] == 0);
	assert(!avdtp_packet(out, sizeof(out)));
	elapsed++; /* no more came to fill the packet */
	assert(avdtp_packet(out, sizeof(out)) == 13 + 118);
	assert(out[12] == 1 && out[3] == 2 && out[6] == 1 && out[7] == 128);
	uint8_t silence[118];
	memcpy(silence, out + 13, sizeof(silence));
	assert(bt_sbc_rate() == bt_audio_rate());
	assert(bt_audio_write_bands(pcm, 255) == -EINVAL);
	assert(!bt_audio_write_bands(pcm, 512));
	assert(avdtp_packet(out, sizeof(out)) == 13 + 2 * 118);
	assert(!memcmp(silence, out + 13, 118) && !memcmp(silence, out + 131, 118));
	assert(!bt_audio_write(pcm, 256));
	elapsed++;
	assert(avdtp_packet(out, sizeof(out)) == 13 + 118);
	assert(!memcmp(silence, out + 13, 118));
	assert(!avdtp_packet(out, sizeof(out)));
	avdtp_reset();

	uint8_t whole[118], went_on[118], fresh[118], again[118];
	third_frame(PCM, whole);
	third_frame(HISTORY, went_on);
	third_frame(BANDS, fresh);
	third_frame(OLD_HISTORY, again);
	assert(!memcmp(went_on, whole, 118));
	assert(memcmp(fresh, whole, 118) && !memcmp(again, fresh, 118));

	const uint8_t joint[] = {0,3,4,8,1,0,7,6,0,0,0x11,0x15,2,53};
	assert(avdtp_command(joint, sizeof(joint), out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,6,4}, 3, out, false) == 2);
	assert(avdtp_command((uint8_t[]){0,7,4}, 3, out, true) == 2);
	assert(bt_audio_block_words() == 768);
	assert(!bt_audio_write(pcm, bt_audio_block_words()));
	assert(avdtp_packet(out, sizeof(out)) == 13 + 3 * 107);
	assert(out[12] == 3 && out[15] == 47);
	/* Stop draining the queue, as when the controller stops returning credits. */
	for (unsigned i = 0; i < 8; i++)
		assert(!bt_audio_write(pcm, 1024));
	/* The old sound goes, and the player hears of it only when the link stays that way. */
	assert(!bt_audio_write(pcm, 768));
	assert(!avdtp_packet(out, sizeof(out)));
	for (unsigned stalls = 1; stalls <= 10; stalls++) {
		for (unsigned i = 0; i < 8; i++)
			assert(!bt_audio_write(pcm, 1024));
		assert(bt_audio_write(pcm, 768) == (stalls == 10 ? -ETIMEDOUT : 0));
	}
	assert(!avdtp_packet(out, sizeof(out)));
	assert(!bt_audio_write(pcm, 768));
	assert(avdtp_packet(out, sizeof(out)) == 13 + 3 * 107);
	assert(!avdtp_packet(out, sizeof(out)));
	avdtp_reset();
}

/* What the UI would find when the service wakes it. */
static atomic_uint told, told_offer, told_paired;

static void on_change(void) {
	char address[18];
	bool paired, enabled;
	unsigned id = bluetooth_offer(address, &paired, &enabled);
	told++;
	if (id)
		told_offer = id;
	told_paired += bluetooth_paired_event(address);
}

static unsigned wait_offer(bool saved) {
	char address[18];
	bool paired, enabled;
	for (int i = 0; i < 300; i++) {
		unsigned id = bluetooth_offer(address, &paired, &enabled);
		if (id) {
			wait_link(bluetooth_needs_pin(id) ? FW89_BT_PAIRING : FW89_BT_CONNECTING);
			assert(enabled && paired == saved && !strcmp(address, "3C:32:28:1E:14:0A"));
			for (int n = 0; n < 300 && told_offer != id; n++)
				nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
			assert(told_offer == id);
			return id;
		}
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	}
	assert(0);
	return 0;
}

static void expect_denied(void) {
	int before = denied;
	incoming = 1;
	for (int i = 0; i < 100 && denied == before; i++)
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	assert(denied == before + 1);
}

static unsigned offer(bool saved) {
	incoming = 1;
	return wait_offer(saved);
}

/* Exercise our RFCOMM initiator against an independent, small-MTU receiver. */
static void remote_frame(struct rfcomm *r, uint8_t addr, uint8_t type, const uint8_t *data,
                         unsigned size, int expected) {
	uint8_t frame[32] = {addr, type, size * 2 + 1};
	assert(size <= sizeof(frame) - 4);
	if (size)
		memcpy(frame + 3, data, size);
	uint8_t crc = 0xff;
	for (int i = 0; i < (type == 0xef ? 2 : 3); i++) {
		crc ^= frame[i];
		for (int j = 0; j < 8; j++)
			crc = (crc >> 1) ^ (crc & 1 ? 0xe0 : 0);
	}
	frame[3 + size] = ~crc;
	assert(rfcomm_receive(r, frame, size + 4) == expected);
}

static void push_test(bool decline) {
	uint8_t attr[] = {0x35,24, 0x35,22, 9,0,4, 0x35,17, 0x35,3,0x19,1,0,
	                  0x35,5,0x19,0,3,8,12, 0x35,3,0x19,0,8};
	assert(bt_sdp_push_channel(attr, sizeof(attr)) == 12);
	assert(bt_sdp_push_channel(attr, sizeof(attr) - 1) < 0);
	assert(bt_sdp_push_channel((uint8_t[]){0x35,0}, 2) == -ENOTSUP);
	const char *file = "./тест.txt";
	uint8_t input[704], out[1050];
	for (unsigned i = 0; i < sizeof(input); i++)
		input[i] = i;
	FILE *f = fopen(file, "wb");
	assert(f && fwrite(input, 1, sizeof(input), f) == sizeof(input) && !fclose(f));
	struct rfcomm *r;
	assert(!rfcomm_push(&r, 12, file));
	assert(!unlink(file));
	assert(rfcomm_next(r, out, 1000) == 4 && out[0] == 3 && out[1] == 0x3f);
	remote_frame(r, 3, 0x73, NULL, 0, 0);
	assert(rfcomm_next(r, out, 1000) == 14 && out[3] == 0x83 && out[5] == 24);
	uint8_t pn[] = {0x81,17,24,0xe0,7,0,0x80,2,0,7};
	remote_frame(r, 1, 0xef, pn, sizeof(pn), 0);
	assert(rfcomm_next(r, out, 1000) == 4 && out[0] == 99 && out[1] == 0x3f);
	remote_frame(r, 99, 0x73, NULL, 0, 0);
	assert(rfcomm_next(r, out, 1000) == 8 && out[3] == 0xe3);
	assert(rfcomm_next(r, out, 1000) == 11 && out[3] == 0x80);
	uint8_t reply[] = {0xa0,0,12,0x10,0,1,0,0xcb,0,0,0,42};
	remote_frame(r, 97, 0xef, reply, 2, 0);
	remote_frame(r, 97, 0xef, reply + 2, sizeof(reply) - 2, 0);
	unsigned bytes = 0;
	while (bytes < sizeof(input)) {
		int n = rfcomm_next(r, out, 1000);
		assert(n > 10 && out[0] == 99 && !(out[2] & 1));
		const uint8_t *p = out + 4 + (out[1] == 0xff);
		unsigned len = n - (p - out) - 1;
		assert(len == obex_packet_length(p, len) && len <= 256);
		assert(p[3] == 0xcb && p[7] == 42);
		size_t off = 8;
		struct obex_hdr h;
		if (!bytes) {
			char name[64];
			assert(obex_hdr_next(p, len, &off, &h) == 1 && h.id == OBEX_HDR_NAME);
			assert(obex_utf16_to_utf8(h.data, h.len, name, sizeof(name)) > 0);
			assert(!strcmp(name, file + 2));
			assert(obex_hdr_next(p, len, &off, &h) == 1 && h.id == OBEX_HDR_LENGTH && h.value == sizeof(input));
		}
		assert(obex_hdr_next(p, len, &off, &h) == 1 && h.len && bytes + h.len <= sizeof(input));
		assert(!memcmp(input + bytes, h.data, h.len));
		bytes += h.len;
		bool last = bytes == sizeof(input);
		assert(h.id == (last ? 0x49 : 0x48) && *p == (last ? 0x82 : 2));
		assert(rfcomm_progress(r) < 100);
		remote_frame(r, 97, 0xef, (uint8_t[]){decline ? 0xc3 : last ? 0xa0 : 0x90,0,3},
		             3, decline ? -EPERM : 0);
		if (decline)
			break;
	}
	assert(rfcomm_progress(r) == (decline ? 0 : 100));
	rfcomm_close(r);
}

static unsigned presses, last_key;

static int on_press(enum bt_media_key key) {
	presses++;
	last_key = key;
	return 0;
}

static int queue_full(enum bt_media_key key) {
	(void)key;
	return -EAGAIN;
}

static void remote_test(void) {
	uint8_t p[] = {0xb0,0x11,0x0e,0,0x48,0x7c,0,0}, out[AVRCP_REPLY];
	const uint8_t keys[] = {0x41,0x42,0x44,0x45,0x46,0x4b,0x4c};
	bt_media_handler(on_press);
	for (unsigned i = 0; i < sizeof(keys); i++) {
		p[6] = keys[i];
		assert(avrcp_command(p, sizeof(p), out) == 8);
		assert(out[0] == 0xb2 && out[3] == 9 && out[6] == p[6]);
		assert(presses == i + 1 && last_key == p[6]);
		p[6] |= 128;
		assert(avrcp_command(p, sizeof(p), out) == 8);
		assert(out[3] == 9 && out[6] == p[6] && presses == i + 1);
	}
	p[6] = 0x48;
	assert(avrcp_command(p, sizeof(p), out) == 8 && out[3] == 8);
	p[6] = BT_PLAY;
	for (unsigned n = 0; n < sizeof(p); n++)
		avrcp_command(p, n, out);
	p[0] |= 2;
	assert(!avrcp_command(p, sizeof(p), out));
	assert(presses == sizeof(keys));
	p[0] = 0;
	bt_media_handler(queue_full);
	assert(avrcp_command(p, sizeof(p), out) == 8 && out[3] == 10);
	bt_media_handler(NULL);
}

static void reach(atomic_int *count, int value) {
	for (int i = 0; i < 300 && *count != value; i++)
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	assert(*count == value);
}

/* On an idle link, with the service on and connected to its saved network. */
static void test_idle_link(void) {
	assert(policies[0]);
	sniffs = unsniffs = 0;
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	longest_wait = 0;
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	assert(longest_wait > 500 && longest_wait <= 1000 && !sniffs);
	elapsed += 6;
	reach(&sniffs, 1);
	elapsed += 6;
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	assert(sniffs == 1 && !unsniffs);
	nudge = true;
	reach(&unsniffs, 1);
	refuse_sniff = true;
	elapsed += 6;
	reach(&sniffs, 2);
	/* A controller that refuses is asked once a link, and the link stays. */
	nudge = true;
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	elapsed += 6;
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	assert(sniffs == 2 && unsniffs == 1 && wait_link(FW89_BT_CONNECTED).ip[0]);
	refuse_sniff = false;
}

/* A lit screen pages an absent peer before its back-off ends. */
static void test_screen_on(void) {
	bluetooth_shutdown();
	mode = MISSED_PAGE;
	bluetooth_restore();
	reach(&mode, 0);
	assert(page_scan == 0x10000); /* not found by a search since */
	struct fw89_bluetooth_radio_status s = {0};
	for (int i = 0; i < 100 && s.link != FW89_BT_CONNECTED; i++) {
		bluetooth_screen_on();
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
		fw89_bluetooth_get_radio_status(&s);
	}
	assert(s.link == FW89_BT_CONNECTED);
}

/* The search is repeated and, failing again, ends. Bluetooth stays on. */
static void test_failed_search(void) {
	for (int fail = 1; fail <= 3; fail += 2) {
		failed_inquiries = fail;
		assert(!fw89_bluetooth_discover());
		struct fw89_bluetooth_radio_status s;
		for (int i = 0; i < 100; i++) {
			fw89_bluetooth_get_radio_status(&s);
			if (s.state != FW89_BT_SCANNING)
				break;
			elapsed++;
			nanosleep(&(struct timespec){.tv_nsec = 50000000}, NULL);
		}
		assert(s.state == FW89_BT_READY && !s.error && !failed_inquiries);
		assert(s.count == (fail == 1));
	}
}

/* The controller doesn't end an inquiry, or doesn't answer a name request. */
static void test_silent_search(void) {
	for (int name = 0; name < 2; name++) {
		int before = opens;
		*(name ? &silent_names : &silent_inquiries) = 1;
		assert(!fw89_bluetooth_discover());
		struct fw89_bluetooth_radio_status s;
		for (int i = 0; i < 200; i++) {
			fw89_bluetooth_get_radio_status(&s);
			if (s.state == FW89_BT_READY || s.state == FW89_BT_ERROR)
				break;
			elapsed++;
			nanosleep(&(struct timespec){.tv_nsec = 50000000}, NULL);
		}
		assert(s.state == FW89_BT_READY && !s.error && !silent_names && !silent_inquiries);
		assert(opens - before == name);
	}
	/* The reset left a lower rate, until Bluetooth restarts. */
	assert(!fw89_bluetooth_set_enabled(false));
	wait_for(FW89_BT_OFF);
	assert(!fw89_bluetooth_set_enabled(true));
	wait_for(FW89_BT_READY);
}

/* A controller that answers no wake-up is reset, at a lower rate, or ends in Error. */
static void test_no_wake(const char *peer) {
	assert(fw89_bluetooth_preferences(peer, 0, NULL, NULL, NULL, NULL, 0) >= 0);
	for (int search = 0; search < 2; search++) {
		assert(fw89_bluetooth_speed(0) == 1625000);
		asleep = 1;
		assert(!(search ? fw89_bluetooth_discover() : fw89_bluetooth_connect(peer, "0123")));
		for (int i = 0; i < 300 && fw89_bluetooth_speed(0) != 921600; i++)
			nanosleep(&(struct timespec){.tv_nsec = 5000000L}, NULL);
		wait_for(FW89_BT_READY);
		assert(fw89_bluetooth_speed(0) == 921600 && !asleep);
		assert(!fw89_bluetooth_connect(peer, "0123"));
		wait_link(FW89_BT_CONNECTED);
		assert(!fw89_bluetooth_disconnect());
		wait_link(FW89_BT_DISCONNECTED);
		assert(!fw89_bluetooth_set_enabled(false));
		wait_for(FW89_BT_OFF);
		assert(!fw89_bluetooth_set_enabled(true));
		wait_for(FW89_BT_READY);
	}
	/* The gamepad's device class is written while the phone listens. */
	asleep = 1;
	assert(!fw89_bluetooth_share(peer, "0123", BT_GAMEPAD));
	for (int i = 0; i < 300 && !pad_class; i++)
		nanosleep(&(struct timespec){.tv_nsec = 5000000L}, NULL);
	assert(pad_class && !asleep);
	wait_link(FW89_BT_LISTENING);
	assert(!fw89_bluetooth_disconnect());
	wait_link(FW89_BT_DISCONNECTED);
	asleep = 2;
	int before = opens;
	assert(!fw89_bluetooth_discover());
	wait_for(FW89_BT_ERROR);
	nanosleep(&(struct timespec){.tv_nsec = 200000000L}, NULL);
	assert(opens - before == 1 && wait_for(FW89_BT_ERROR).error == -ETIMEDOUT);
	asleep = 0;
	assert(!fw89_bluetooth_set_enabled(false));
	wait_for(FW89_BT_OFF);
	assert(!fw89_bluetooth_set_enabled(true));
	wait_for(FW89_BT_READY);
}

static void settle(void) {
	nanosleep(&(struct timespec){.tv_nsec = 200000000L}, NULL);
}

/* The saved headphones page the phone, are let in without a question, and leave. */
static void headphones_come(const char *peer) {
	char address[18];
	bool paired, enabled;
	int before = denied;
	audio_opened = 0;
	incoming = 1;
	reach(&audio_opened, 1);
	assert(denied == before && !bluetooth_offer(address, &paired, &enabled));
	assert(fw89_bluetooth_mode(peer, -1) == BT_HEADPHONES);
	remote_reason = 0x08;
	settle();
	assert(wait_for(FW89_BT_READY).link == FW89_BT_DISCONNECTED);
}

/* Only a Disconnect on the phone keeps them out, until the next connection. */
static void test_headphones(const char *peer) {
	char address[18];
	bool paired, enabled;
	assert(!fw89_bluetooth_connect(peer, "0123"));
	wait_link(FW89_BT_CONNECTED);
	remote_reason = 0x08;
	wait_link(FW89_BT_LINK_ERROR);
	assert(fw89_bluetooth_mode(peer, BT_HEADPHONES) == BT_HEADPHONES);
	headphones_come(peer);

	/* Switched on after a Connect that failed, or that was cancelled. */
	crossing = 3;
	assert(!fw89_bluetooth_start(peer, FW89_BT_HEADPHONES, NULL, 0));
	wait_link(FW89_BT_LINK_ERROR);
	crossing = 0;
	headphones_come(peer);
	crossing = 1;
	paging = 0;
	assert(!fw89_bluetooth_start(peer, FW89_BT_HEADPHONES, NULL, 0));
	reach(&paging, 1);
	assert(!fw89_bluetooth_disconnect());
	wait_link(FW89_BT_DISCONNECTED);
	crossing = 0;
	elapsed += 301;
	headphones_come(peer);

	assert(!fw89_bluetooth_start(peer, FW89_BT_HEADPHONES, NULL, 0));
	wait_link(FW89_BT_CONFIGURING);
	assert(!fw89_bluetooth_disconnect());
	wait_link(FW89_BT_DISCONNECTED);
	elapsed += 301;
	audio_opened = 0;
	expect_denied();
	settle();
	assert(!audio_opened && !bluetooth_offer(address, &paired, &enabled));
	/* Connect ends that, also when the link fails. */
	assert(!fw89_bluetooth_start(peer, FW89_BT_HEADPHONES, NULL, 0));
	reach(&audio_opened, 1);
	remote_reason = 0x08;
	wait_link(FW89_BT_LINK_ERROR);
	headphones_come(peer);

	/* The peer ended the last session: the phone's own attempts wait until it comes back. */
	assert(!fw89_bluetooth_connect(peer, "0123"));
	wait_link(FW89_BT_CONNECTED);
	remote_reason = 0x13;
	wait_link(FW89_BT_DISCONNECTED);
	assert(fw89_bluetooth_mode(peer, BT_HEADPHONES) == BT_HEADPHONES);
	assert(fw89_bluetooth_preferences(peer, 1, NULL, NULL, NULL, NULL, 0) == 1);
	audio_opened = 0;
	elapsed += 30;
	platform_bt_kick();
	settle();
	assert(!audio_opened);
	headphones_come(peer);
	elapsed += 30;
	platform_bt_kick();
	reach(&audio_opened, 2);
	assert(!fw89_bluetooth_preferences(peer, 0, NULL, NULL, NULL, NULL, 0));
	remote_reason = 0x08;
	settle();
}

/* Pages that arrive beside a link, or beside our own page. */
static void test_pages(const char *peer) {
	char address[18];
	bool paired, enabled;
	assert(!fw89_bluetooth_connect(peer, "0123"));
	wait_link(FW89_BT_CONNECTED);
	int before = denied;
	stranger = true;
	reach(&denied, before + 1);
	settle();
	assert(wait_for(FW89_BT_READY).link == FW89_BT_CONNECTED);
	assert(!fw89_bluetooth_disconnect());
	wait_link(FW89_BT_DISCONNECTED);

	/* A page that waited for the service search is refused when nobody wants it. */
	stranger = true;
	unsigned id = 0;
	for (int i = 0; i < 300 && !(id = bluetooth_offer(address, &paired, &enabled)); i++)
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	assert(id && !paired && !strcmp(address, "3C:32:28:1E:14:63"));
	assert(!bluetooth_answer(id, 0, NULL));
	wait_link(FW89_BT_DISCONNECTED);
	before = denied;
	stranger_during_probe = true;
	assert(!fw89_bluetooth_start(peer, FW89_BT_PAIR_ONLY, NULL, 0));
	id = wait_offer(true);
	assert(!bluetooth_answer(id, BT_PAIR_ONLY, "0123"));
	reach(&denied, before + 1);
	assert(!stranger_during_probe);
	wait_link(FW89_BT_DISCONNECTED);

	/* The device being paged pages the phone. */
	for (int order = 1; order <= 2; order++) {
		before = denied;
		paging = 0;
		crossing = order;
		assert(!fw89_bluetooth_connect(peer, "0123"));
		reach(&paging, 1);
		incoming = 1;
		wait_link(FW89_BT_CONNECTED);
		settle();
		assert(wait_for(FW89_BT_READY).link == FW89_BT_CONNECTED && denied == before);
		crossing = 0;
		assert(!fw89_bluetooth_disconnect());
		wait_link(FW89_BT_DISCONNECTED);
	}

	test_headphones(peer);
}

/* One PUT packet to the receiver: NAME (NULL: none), LENGTH (0: none), N bytes of DATA. */
static uint8_t put_part(struct inbox *b, bool final, const char *name, unsigned length,
                        const char *data) {
	uint8_t in[1024], utf16[700], out[16];
	struct obex_builder o;
	obex_build_start(&o, in, sizeof(in), OBEX_OP_PUT | (final ? OBEX_FINAL : 0));
	if (name) {
		int n = obex_utf8_to_utf16(name, utf16, sizeof(utf16) - 2);
		assert(n >= 0);
		utf16[n] = utf16[n + 1] = 0;
		obex_build_hdr(&o, OBEX_HDR_NAME, utf16, n + 2);
	}
	if (length)
		obex_build_hdr_u32(&o, OBEX_HDR_LENGTH, length);
	if (data)
		obex_build_hdr(&o, final ? OBEX_HDR_END_BODY : OBEX_HDR_BODY, data, strlen(data));
	size_t n = obex_build_end(&o);
	assert(n && inbox_request(b, in, n, out, 4096) == 3 && !out[1] && out[2] == 3);
	return out[0];
}

static void holds(const char *path, const char *want) {
	char got[64] = {0};
	FILE *f = fopen(path, "rb");
	assert(f && fread(got, 1, sizeof(got) - 1, f) == strlen(want) && !strcmp(got, want));
	fclose(f);
	assert(!unlink(path));
}

/* The bytes statfs() leaves free, -1 for the real ones. */
static int64_t room = -1;
int statfs(const char *path, struct statfs *st) {
	int rc = (int)syscall(SYS_statfs, path, st);
	if (!rc && room >= 0) {
		st->f_bsize = 1;
		st->f_bavail = (unsigned long)room;
	}
	return rc;
}

static struct bluetooth_inbox inbox_now(void) {
	struct bluetooth_inbox now;
	bluetooth_inbox(&now);
	return now;
}

/* One more file failed since BEFORE, for this reason and with this name, and none arrives. */
static void failed_since(struct bluetooth_inbox before, int why, const char *name) {
	struct bluetooth_inbox now = inbox_now();
	assert(!now.active && now.received == before.received && now.failed == before.failed + 1);
	assert(now.why == why && !strcmp(now.lost, name));
}

#define PART_GLOB "test-card/Bluetooth/.fw89-receiving-*.part"

/* The user's Cancel, a peer that breaks off, and a card that goes away. */
static void inbox_ends_test(void) {
	uint8_t out[16], connect[] = {OBEX_OP_CONNECT, 0, 7, 0x10, 0, 0x20, 0};
	const uint8_t abort_op[] = {OBEX_OP_ABORT, 0, 3}, disconnect[] = {OBEX_OP_DISCONNECT, 0, 3};
	struct inbox *b = inbox_open();
	struct bluetooth_inbox before = inbox_now();
	unsigned changes = told;
	assert(put_part(b, false, "off.jpg", 9, "abc") == 0x90 && inbox_now().active && told == changes + 1);
	glob_t parts;
	assert(!glob(PART_GLOB, 0, NULL, &parts) && parts.gl_pathc == 1);
	globfree(&parts);
	/* Gone before the peer's next packet, which is refused, as are the files after it, until it
	 * starts another session. */
	bluetooth_inbox_cancel();
	assert(!inbox_now().active);
	inbox_poll(b);
	assert(glob(PART_GLOB, 0, NULL, &parts) == GLOB_NOMATCH);
	globfree(&parts);
	assert(put_part(b, false, NULL, 0, "def") == 0xc3 && put_part(b, true, NULL, 0, "ghi") == 0xc3);
	assert(put_part(b, true, "next.jpg", 1, "x") == 0xc3);
	assert(inbox_request(b, abort_op, 3, out, 4096) == 3 && out[0] == 0xa0);
	assert(put_part(b, true, "next.jpg", 1, "x") == 0xc3);
	struct bluetooth_inbox now = inbox_now();
	assert(!now.active && now.received == before.received && now.failed == before.failed);
	assert(inbox_request(b, connect, sizeof(connect), out, 4096) == 7);
	assert(put_part(b, true, "again", 1, "x") == 0xa0);
	holds("test-card/Bluetooth/again", "x");
	/* A Cancel that comes after the last file refuses nothing of the next session, and one that
	 * the link's end overtakes is still a Cancel. */
	bluetooth_inbox_cancel();
	assert(inbox_request(b, connect, sizeof(connect), out, 4096) == 7);
	assert(put_part(b, false, "again", 9, "x") == 0x90);
	bluetooth_inbox_cancel();
	inbox_reset(b);
	now = inbox_now();
	assert(now.received == before.received + 1 && now.failed == before.failed);

	before = inbox_now();
	assert(put_part(b, false, "mind.jpg", 9, "x") == 0x90);
	assert(inbox_request(b, abort_op, 3, out, 4096) == 3 && out[0] == 0xa0);
	failed_since(before, BT_INBOX_ABORTED, "mind.jpg");
	before = inbox_now();
	changes = told;
	assert(put_part(b, false, "mind.jpg", 9, "x") == 0x90);
	assert(inbox_request(b, disconnect, 3, out, 4096) == 3 && out[0] == 0xa0);
	failed_since(before, BT_INBOX_ABORTED, "mind.jpg");
	assert(told == changes + 2);
	before = inbox_now();
	assert(put_part(b, false, "cut.jpg", 9, "x") == 0x90);
	assert(put_part(b, true, "whole", 1, "x") == 0xa0);
	assert(inbox_now().failed == before.failed + 1 && inbox_now().why == BT_INBOX_LOST);
	holds("test-card/Bluetooth/whole", "x");
	/* A file named like the transfer's staging file survives both completion and abort. */
	FILE *kept = fopen("test-card/Bluetooth/receiving.part", "wb");
	assert(kept && fputs("keep", kept) >= 0 && !fclose(kept));
	assert(put_part(b, true, "overlap", 1, "x") == 0xa0);
	holds("test-card/Bluetooth/overlap", "x");
	assert(put_part(b, false, "partial", 9, "x") == 0x90);
	assert(inbox_request(b, abort_op, 3, out, 4096) == 3 && out[0] == 0xa0);
	assert(glob(PART_GLOB, 0, NULL, &parts) == GLOB_NOMATCH);
	globfree(&parts);
	holds("test-card/Bluetooth/receiving.part", "keep");

	/* An interrupted transfer leaves a part on the pulled card. Another card can have
	 * the very same path. Only remove the original part when that card returns. */
	before = inbox_now();
	assert(put_part(b, false, "card.jpg", 9, "x") == 0x90);
	assert(!glob(PART_GLOB, 0, NULL, &parts) && parts.gl_pathc == 1);
	const char *part = parts.gl_pathv[0];
	assert(!rename("test-card", "test-card-pulled"));
	test_card.state = STORAGED_NONE;
	assert(put_part(b, true, NULL, 0, "y") == 0xd0);
	failed_since(before, BT_INBOX_UNSAVED, "card.jpg");
	inbox_close(b);

	assert(!mkdir("test-card", 0755) && !mkdir("test-card/Bluetooth", 0755));
	kept = fopen(part, "wb");
	assert(kept && fputs("other card", kept) >= 0 && !fclose(kept));
	test_card = (struct storaged_card){.state = STORAGED_MOUNTED, .id = 2, .generation = 1};
	b = inbox_open();
	assert(put_part(b, true, "other.txt", 1, "z") == 0xa0);
	holds("test-card/Bluetooth/other.txt", "z");
	holds(part, "other card");
	inbox_close(b);
	assert(!rmdir("test-card/Bluetooth") && !rmdir("test-card"));

	assert(!rename("test-card-pulled", "test-card") && !access(part, F_OK));
	test_card = (struct storaged_card){.state = STORAGED_MOUNTED, .id = 1, .generation = 2};
	b = inbox_open();
	assert(put_part(b, true, "after.txt", 1, "x") == 0xa0);
	holds("test-card/Bluetooth/after.txt", "x");
	assert(access(part, F_OK) && errno == ENOENT);
	assert(access("test-card/Bluetooth/card.jpg", F_OK));
	globfree(&parts);
	inbox_close(b);
}

/* Another device sends files to the phone (Object Push). */
static void inbox_test(void) {
	char path[176];
	struct bluetooth_inbox before;
	uint8_t out[640], connect[] = {OBEX_OP_CONNECT, 0, 7, 0x10, 0, 0x20, 0};
	/* An aborted run's. */
	assert(!system("rm -r -f test-card test-card-pulled test-phone"));
	assert(!mkdir("test-card", 0755) && !mkdir("test-phone", 0755));
	struct inbox *b = inbox_open();
	assert(inbox_request(b, connect, sizeof(connect), out, 4096) == 7);
	assert(!memcmp(out, (uint8_t[]){0xa0, 0, 7, 0x10, 0, 0x10, 0}, 7));
	assert(put_part(b, false, "Привет.txt", 6, NULL) == 0x90);
	assert(put_part(b, false, NULL, 0, "abc") == 0x90);
	before = inbox_now();
	assert(before.active && before.got == 3 && before.length == 6 && !strcmp(before.name, "Привет.txt"));
	assert(put_part(b, true, NULL, 0, "def") == 0xa0);
	assert(!inbox_now().active && inbox_now().received == before.received + 1 && inbox_now().failed == before.failed);
	assert(!strcmp(inbox_now().path, "test-card/Bluetooth/Привет.txt"));
	/* The same name again, in one packet, stays beside it. */
	assert(put_part(b, true, "Привет.txt", 1, "2") == 0xa0);
	holds("test-card/Bluetooth/Привет (2).txt", "2");
	holds("test-card/Bluetooth/Привет.txt", "abcdef");
	/* No way out of the folder, and only names a card takes. */
	assert(put_part(b, true, "../..\\/data/a:b?.txt. ", 1, "x") == 0xa0);
	holds("test-card/Bluetooth/a_b_.txt", "x");
	assert(put_part(b, true, "..", 1, "x") == 0xa0);
	holds("test-card/Bluetooth/file", "x");
	char name[300];
	memset(name, 'n', sizeof(name));
	strcpy(name + 290, ".jpg");
	assert(put_part(b, true, name, 1, "x") == 0xa0);
	snprintf(path, sizeof(path), "test-card/Bluetooth/%.116s.jpg", name);
	holds(path, "x");
	assert(put_part(b, true, "empty", 0, "") == 0xa0);
	holds("test-card/Bluetooth/empty", "");
	/* A name starts another file without an ABORT (L51), also after a refusal and when it is the
	 * same name, as in lib/obex. */
	assert(put_part(b, false, "one", 100, "ONE") == 0x90);
	assert(put_part(b, true, "two", 3, "TWO") == 0xa0);
	holds("test-card/Bluetooth/two", "TWO");
	assert(put_part(b, false, "same", 6, "abc") == 0x90);
	assert(put_part(b, true, "same", 0, "def") == 0xa0);
	holds("test-card/Bluetooth/same", "def");
	const uint8_t bad[] = {OBEX_OP_PUT, 0, 6, OBEX_HDR_BODY, 0, 99};
	assert(inbox_request(b, bad, sizeof(bad), out, 4096) == 3 && out[0] == 0xc0);
	assert(put_part(b, false, NULL, 0, "x") == 0xc3);
	assert(put_part(b, true, "next", 1, "x") == 0xa0);
	holds("test-card/Bluetooth/next", "x");
	/* A delete, a file with no room, and one cut short by the link leave nothing. */
	assert(put_part(b, true, "gone", 0, NULL) == 0xc3);
	before = inbox_now();
	room = 1000000;
	assert(put_part(b, true, "../big.jpg", 1000000, "x") == 0xe0);
	room = -1;
	failed_since(before, BT_INBOX_NO_SPACE, "big.jpg");
	before = inbox_now();
	assert(put_part(b, false, "cut", 9, "x") == 0x90);
	inbox_close(b);
	failed_since(before, BT_INBOX_LOST, "cut");
	inbox_ends_test();
	assert(!rmdir("test-card/Bluetooth"));
	/* Without a card, on the phone. */
	test_card.state = STORAGED_NONE;
	assert(!rmdir("test-card"));
	b = inbox_open();
	assert(put_part(b, true, "a", 1, "x") == 0xa0);
	holds("test-phone/Bluetooth/a", "x");
	inbox_close(b);
	assert(!rmdir("test-phone/Bluetooth") && !rmdir("test-phone"));

	/* The service is told to every peer that comes in, also beside another one. */
	uint8_t ask[] = {6, 0, 1, 0, 15, 0x35, 3, 0x19, 0x11, 5, 2, 0x7f, 0x35, 5, 0x0a, 0, 0, 0xff, 0xff, 0};
	for (int mode = BT_BROWSE; mode <= BT_AUDIO; mode++) {
		int n = bt_sdp(ask, sizeof(ask), out, 640, mode);
		assert(n > 60 && out[0] == 7 && out[7] == 0x36);
		assert(bt_sdp_push_channel(out + 7, out[5] << 8 | out[6]) < 0); /* every attribute */
		/* Every service names its language, and a record's length fits its one byte. */
		unsigned records = 0, languages = 0, end = 10 + (out[8] << 8 | out[9]);
		for (unsigned at = 10; at < end; at += 2 + out[at + 1], records++)
			assert(out[at] == 0x35);
		static const uint8_t english[] = {9, 0, 6, 0x35, 9, 9, 0x65, 0x6e, 9, 0, 0x6a, 9, 1, 0};
		for (unsigned at = 10; at + sizeof(english) <= end; at++)
			languages += !memcmp(out + at, english, sizeof(english));
		assert(records && languages == records && (int)end + 1 == n);
	}
	ask[9] = 0x0b;
	assert(bt_sdp(ask, sizeof(ask), out, 640, BT_SPEAKER) > 60);
	assert(bt_sdp(ask, sizeof(ask), out, 640, BT_AUDIO) == 11);
	ask[9] = 0x0a;
	assert(bt_sdp(ask, sizeof(ask), out, 640, BT_SPEAKER) == 11);
	ask[9] = 5;
	/* Remote control: a target with the player's keys and a controller for the headset's volume, each
	 * AVRCP 1.4 over AVCTP 1.3. */
	static const uint8_t classes[] = {0x0c, 0x0e, 0x0f}, records_of[] = {1, 2, 1};
	static const uint8_t avctp[] = {0x35, 6, 0x19, 0, 0x17, 9, 1, 3}, avrcp[] = {0x35, 6, 0x19, 0x11, 0x0e, 9, 1, 4};
	for (int i = 0; i < 3; i++) {
		uint8_t remote[] = {6, 0, 1, 0, 15, 0x35, 3, 0x19, 0x11, classes[i], 2, 0x7f, 0x35, 5, 0x0a, 0, 0, 0xff, 0xff, 0};
		int n = bt_sdp(remote, sizeof(remote), out, 640, BT_AUDIO);
		unsigned found = 0, versions = 0, profiles = 0;
		for (int at = 10; at < n - 1; at += 2 + out[at + 1])
			found++;
		for (int at = 10; at < n - 8; at++) {
			versions += !memcmp(out + at, avctp, sizeof(avctp));
			profiles += !memcmp(out + at, avrcp, sizeof(avrcp));
		}
		assert(found == records_of[i] && versions == found && profiles == found);
		/* The features follow the last record's name: category 1 for a target, 2 for a controller. */
		assert(!memcmp(out + n - 7, (uint8_t[]){9, 3, 0x11, 9, 0, i ? 2 : 1}, 6));
		remote[0] = 2;
		remote[4] = 8;
		remote[12] = 0;
		n = bt_sdp(remote, 13, out, 640, BT_AUDIO);
		assert(out[0] == 3 && out[6] == records_of[i] && out[12] == (i ? i == 1 ? 6 : 8 : 6));
	}
	uint8_t channel[] = {6, 0, 1, 0, 13, 0x35, 3, 0x19, 0x11, 5, 2, 0x7f, 0x35, 3, 9, 0, 4, 0};
	assert(bt_sdp(channel, sizeof(channel), out, 640, BT_RECEIVE) > 0);
	assert(bt_sdp_push_channel(out + 7, out[5] << 8 | out[6]) == INBOX_CHANNEL);
	/* Let in only to send files, a peer can't browse them. */
	struct rfcomm *r = rfcomm_open(false, false);
	remote_frame(r, 3, 0x3f, NULL, 0, 0);
	assert(rfcomm_next(r, out, 600) == 4 && out[1] == 0x73);
	remote_frame(r, FILES_CHANNEL << 3 | 3, 0x3f, NULL, 0, 0);
	assert(rfcomm_next(r, out, 600) == 4 && out[1] == 0x1f);
	remote_frame(r, INBOX_CHANNEL << 3 | 3, 0x3f, NULL, 0, 0);
	assert(rfcomm_next(r, out, 600) == 4 && out[1] == 0x73);
	rfcomm_close(r);
}

/* The stock's start commands: sent in order; a controller of another version goes without, and one
 * that fails half-way starts again without. */
static void test_start_script(void) {
	static const uint8_t commands[] = {0x37, 0xfe, 2, 4, 27, 0x05, 0xff, 3, 1, 2, 3, 0x38, 0xfe, 0,
	                                   0x56, 0xff, 1, 0};
	static const struct {
		unsigned fails, sent, opens;
	} cases[] = {{0, 4, 1}, {1, 1, 1}, {2, 2, 2}, {3, 3, 2}, {4, 4, 1}};
	script = commands;
	script_size = sizeof(commands);
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		script_fails = cases[i].fails;
		script_commands = 0;
		opens = 0;
		assert(!fw89_bluetooth_set_enabled(true));
		wait_for(FW89_BT_READY);
		assert(script_commands == cases[i].sent && opens == (int)cases[i].opens);
		assert(baud == 1625000);
		assert(!fw89_bluetooth_set_enabled(false));
		wait_for(FW89_BT_OFF);
	}
	script = NULL;
	script_size = script_fails = 0;
}

/* The controller gets the phone's factory address unless it has it, and may refuse it. */
static void test_factory_address(void) {
	static const struct {
		bool factory, refused, had;
		unsigned writes;
		const char *address;
	} cases[] = {{false, false, false, 0, "06:05:04:03:02:01"},
	             {true, false, false, 1, "02:11:22:33:44:55"},
	             {true, false, true, 0, "02:11:22:33:44:55"},
	             {true, true, false, 1, "06:05:04:03:02:01"}};
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct bluetooth_status s;
		has_factory = cases[i].factory;
		address_refused = cases[i].refused;
		address_set = cases[i].had;
		address_writes = page_timeouts = 0;
		assert(!fw89_bluetooth_set_enabled(true));
		wait_for(FW89_BT_READY);
		bluetooth_status(&s);
		assert(address_writes == cases[i].writes && !strcmp(s.address, cases[i].address));
		assert(page_timeouts == 1);
		assert(!fw89_bluetooth_set_enabled(false));
		wait_for(FW89_BT_OFF);
	}
	has_factory = address_set = address_refused = false;
}

static void test_audio_turn(void) {
	assert(audio_turn(49, 0, false) == TURN_KEEP && audio_turn(50, 0, false) == TURN_GIVE);
	assert(audio_turn(50, 9000, false) == TURN_GIVE && audio_turn(50, 10000, false) == TURN_NEW);
	assert(audio_turn(149, 0, true) == TURN_KEEP && audio_turn(150, 0, true) == TURN_GIVE);
	assert(audio_turn(150, 7000, true) == TURN_GIVE && audio_turn(150, 8000, true) == TURN_NEW);
}

/* The stock's five tries, then an error; a phone without a usable configuration tries none. */
static void test_bluemoon(void) {
	bluemoon = 0;
	opens = closed = 0;
	assert(!fw89_bluetooth_set_enabled(true));
	assert(wait_for(FW89_BT_ERROR).error == -ETIMEDOUT);
	assert(opens == 5 && closed >= 5);
	bluemoon = -EINVAL;
	opens = 0;
	assert(!fw89_bluetooth_set_enabled(true));
	assert(wait_for(FW89_BT_ERROR).error == -EINVAL && !opens);
	bluemoon = -ENODEV;
	assert(!fw89_bluetooth_set_enabled(true));
	wait_for(FW89_BT_READY);
	assert(!fw89_bluetooth_set_enabled(false));
	wait_for(FW89_BT_OFF);
}

int main(void) {
	/* Left by a run that failed. */
	unlink("test-pan.bin.ssh");
	unlink("test-pan.bin.identity");
	bluetooth_set_listener(on_change);
	remote_test();
	inbox_test();
	push_test(false);
	push_test(true);
	uint8_t query[36], token[16] = {4};
	assert(bt_sdp_query(query, token, 16) == 34 && query[17] == 16 && query[18] == 4);
	assert(bt_sdp_query(query, token, 17) == -EPROTO);
	uint8_t attributes[] = {0x36,0,16, 0x35,14, 9,0,1, 0x35,9, 0x19,0x11,0x16,
	                  0x19,0x11,0x0b, 0x19,0x11,0x15};
	assert(bt_sdp_profiles(attributes, sizeof(attributes)) == (1 | (1 << BT_HEADPHONES) | (1 << BT_AUDIO) |
	                                               (1 << BT_LOCAL) | (1 << BT_REVERSE)));
	attributes[15] = 0x0a;
	assert(bt_sdp_profiles(attributes, sizeof(attributes)) & (1 << BT_SPEAKER));
	for (unsigned i = 0; i < sizeof(attributes); i++)
		assert(bt_sdp_profiles(attributes, i) == -EPROTO);
	assert(!bt_sdp_profiles((uint8_t[]){0x36,0,0}, 3));
	test_refusal();
	test_sbc_choices();
	test_headphone_codecs();
	test_aac_endpoints();
	test_aac_fixed();
	test_passthrough();
	test_aac_packets(44100, 327680);
	test_aac_packets(48000, 327680);
	test_aac_packets(44100, 160000);
	test_aac_packets(48000, 64000);
	test_sbc_packets();
	test_player_status();
	test_song();
	test_brief_delay();
	test_recovery_after_retry();
	test_rate_recovery();
	test_controller_capacity();
	test_slow_link();
	test_audio_turn();
	setbuf(stdout, NULL);
	unlink("test-pan.bin.keys");
	unlink("test-pan.bin.enabled");
	unlink("test-pan.bin.peers");
	unlink("test-pan.bin");
	assert(!fw89_bluetooth_is_supported() && fw89_bluetooth_set_enabled(true) == -ENOTSUP);
	model = "e71";
	assert(fw89_bluetooth_is_supported());
	model = "s75";
	assert(fw89_bluetooth_is_supported());
	model = "s68";
	assert(fw89_bluetooth_is_supported());
	model = "el71";
	assert(fw89_bluetooth_is_supported());
	assert(fw89_bluetooth_discover() == -EBUSY);
	assert(bluetooth_benchmark(4000000) == -ERANGE);
	for (int i = 7; i <= 8; i++) {
		mode = i;
		assert(!fw89_bluetooth_set_enabled(true));
		wait_for(FW89_BT_READY);
		assert(switches == 2);
		assert(!fw89_bluetooth_set_enabled(false));
		wait_for(FW89_BT_OFF);
	}
	assert(closed == 6);
	mode = 0;
	test_start_script();
	test_factory_address();
	test_bluemoon();
	closed = 0;
	mode = 2;
	assert(!fw89_bluetooth_set_enabled(true));
	assert(wait_for(FW89_BT_ERROR).error == -EIO);
	mode = 0;
	assert(!fw89_bluetooth_set_enabled(true));
	assert(!strcmp(wait_for(FW89_BT_READY).address, "06:05:04:03:02:01"));
	assert(!fw89_bluetooth_discover());
	struct fw89_bluetooth_radio_status s = wait_for(FW89_BT_READY);
	assert(s.count == 1 && !strcmp(s.devices[0].name, "test"));
	assert(!strcmp(s.devices[0].address, "3C:32:28:1E:14:0A"));
	const char *peer = s.devices[0].address;
	assert(fw89_bluetooth_connect("unknown", "1234") == -ENOENT);
	assert(fw89_bluetooth_connect(peer, "ab") == -EINVAL);
	mode = 3;
	assert(!fw89_bluetooth_connect(peer, "0123"));
	assert(wait_link(FW89_BT_LINK_ERROR).link_error == -EACCES);
	assert(page_scan == 0x29234); /* as the search found them, and valid */
	mode = REFUSED;
	assert(!fw89_bluetooth_connect(peer, "0123"));
	assert(wait_link(FW89_BT_LINK_ERROR).link_error == -ECONNREFUSED);
	mode = 4;
	assert(!fw89_bluetooth_connect(peer, "0123"));
	assert(wait_link(FW89_BT_LINK_ERROR).link_error == -EPROTO);
	assert(!online);
	mode = 0;
	assert(!fw89_bluetooth_connect(peer, "0123"));
	assert(!strcmp(wait_link(FW89_BT_CONNECTED).ip, "192.168.44.2"));
	/* Encryption that comes back in time doesn't end the link. */
	mode = 5;
	reach(&paused, 1);
	elapsed += 2;
	resume = true;
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	elapsed += 2;
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	wait_link(FW89_BT_CONNECTED);
	mode = 5;
	reach(&paused, 2);
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	assert(online);
	elapsed += 3;
	assert(wait_link(FW89_BT_LINK_ERROR).link_error == -EACCES);
	assert(!online);
	assert(!fw89_bluetooth_connect(peer, "0123"));
	wait_link(FW89_BT_CONNECTED);
	assert(fw89_bluetooth_ssh("123") == -EINVAL);
	char first[20], second[20];
	assert(fw89_bluetooth_ssh_control(FW89_SSH_SHOW, first) == -ENOENT);
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_GENERATE, NULL));
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_SHOW, first));
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_GENERATE, NULL));
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_SHOW, second));
	assert(strcmp(first, second));
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_START, NULL));
	assert(wait_link(FW89_BT_CONNECTED).ssh);
	ssh_busy = true;
	assert(fw89_bluetooth_ssh_control(FW89_SSH_STOP, NULL) == -EBUSY);
	assert(wait_link(FW89_BT_CONNECTED).ssh);
	ssh_busy = false;
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_STOP, NULL));
	assert(!wait_link(FW89_BT_CONNECTED).ssh);
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_FAILED, NULL));
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_START, NULL));
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_FAILED, NULL));
	ssh = false;
	assert(fw89_bluetooth_ssh_control(FW89_SSH_FAILED, NULL) == 1);
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_START, NULL));
	bluetooth_shutdown();
	assert(!ssh);
	wait_for(FW89_BT_OFF);
	/* A power cut between safefile's unlink and rename leaves only the .tmp. */
	assert(!rename("test-pan.bin", "test-pan.bin.tmp"));
	assert(bluetooth_local(NULL, "Cut", 0) == 0);
	assert(!rename("test-pan.bin.identity", "test-pan.bin.identity.tmp"));
	FILE *cut = fopen("test-pan.bin.ssh.tmp", "wb");
	assert(cut && fputc('1', cut) == '1' && !fclose(cut));
	bluetooth_restore();
	assert(!strcmp(wait_link(FW89_BT_CONNECTED).peer, peer));
	assert(!access("test-pan.bin", F_OK) && access("test-pan.bin.tmp", F_OK));
	assert(fw89_bluetooth_ssh_control(FW89_SSH_KEYS_ONLY, NULL) == 1);
	assert(!fw89_bluetooth_ssh_control(FW89_SSH_TOGGLE_PASSWORD, NULL));
	assert(access("test-pan.bin.ssh", F_OK) && access("test-pan.bin.ssh.tmp", F_OK));
	char kept[64];
	assert(bluetooth_local(kept, NULL, -1) == 0 && !strcmp(kept, "Cut"));
	assert(!access("test-pan.bin.identity", F_OK));
	assert(bluetooth_local(NULL, "", 1) == 1);
	/* A supervision timeout still recovers after the usual short delay. */
	remote_reason = 0x08;
	wait_link(FW89_BT_DISCONNECTED);
	elapsed += 4;
	wait_link(FW89_BT_CONNECTED);
	/* A remote hangup suppresses background paging for this power cycle. */
	remote_reason = 0x13;
	wait_link(FW89_BT_DISCONNECTED);
	elapsed += 600;
	nanosleep(&(struct timespec){.tv_nsec = 200000000}, NULL);
	assert(wait_for(FW89_BT_READY).link == FW89_BT_DISCONNECTED);
	bluetooth_shutdown();
	mode = MISSED_PAGE;
	bluetooth_restore();
	wait_for(FW89_BT_READY);
	for (int i = 0; i < 100 && mode == MISSED_PAGE; i++)
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	assert(mode == 0);
	assert(!wait_link(FW89_BT_DISCONNECTED).count);
	/* The public status stays idle even before the worker records a miss.
	 * Advance through the backoff without assuming teardown already ran. */
	for (unsigned tick = 0; tick < 45; tick++) {
		if (wait_for(FW89_BT_READY).link == FW89_BT_CONNECTED)
			break;
		elapsed++;
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	}
	wait_link(FW89_BT_CONNECTED);
	test_idle_link();
	test_screen_on();
	unsigned last, used, reported;
	char name[64];
	assert(fw89_bluetooth_preferences(peer, -1, &last, &used, &reported, name, sizeof(name)) == 1);
	assert(last == BT_JOIN && used == 1 && !reported && !strcmp(name, "test"));
	assert(!fw89_bluetooth_preferences(peer, 0, NULL, NULL, NULL, NULL, 0));
	bluetooth_shutdown();
	bluetooth_restore();
	wait_for(FW89_BT_READY);
	elapsed += 60;
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	assert(!fw89_bluetooth_preferences(peer, -1, NULL, NULL, NULL, NULL, 0));
	assert(wait_for(FW89_BT_READY).link == FW89_BT_DISCONNECTED);
	assert(fw89_bluetooth_preferences(peer, 1, NULL, NULL, NULL, NULL, 0) == 1);
	elapsed += 4;
	wait_link(FW89_BT_CONNECTED);
	bluetooth_shutdown();
	mode = 6;
	bluetooth_restore();
	wait_link(FW89_BT_LINK_ERROR);
	mode = 0;
	assert(!fw89_bluetooth_connect(peer, "0123"));
	wait_link(FW89_BT_CONNECTED);
	assert(!fw89_bluetooth_disconnect());
	assert(access("test-pan.bin", F_OK) != 0);
	wait_link(FW89_BT_DISCONNECTED);
	assert(!online);
	assert(fw89_bluetooth_bond(peer, false) == 1);
	for (int i = REAUTH_FAILED; i <= REAUTH_WRONG_PEER; i++) {
		mode = i;
		assert(!fw89_bluetooth_connect(peer, ""));
		assert(wait_link(FW89_BT_LINK_ERROR).link_error == -EACCES);
		assert(!online);
	}
	for (int i = 0; i < 2; i++) {
		mode = i ? PAN_DISCOVERY : REAUTH;
		assert(!fw89_bluetooth_connect(peer, ""));
		wait_link(FW89_BT_CONNECTED);
		assert(!fw89_bluetooth_disconnect());
		wait_link(FW89_BT_DISCONNECTED);
	}
	mode = 0;
	assert(!fw89_bluetooth_bond(peer, true));
	assert(fw89_bluetooth_bond(peer, false) == 0);
	assert(fw89_bluetooth_preferences(peer, -1, NULL, NULL, NULL, NULL, 0) == -ENOENT);
	assert(fw89_bluetooth_connect(peer, "") == -ENOENT);
	assert(!fw89_bluetooth_discover());
	assert(wait_for(FW89_BT_READY).count == 1);
	assert(fw89_bluetooth_connect(peer, "") == -EINVAL);
	FILE *file = fopen("test-pan.bin.keys", "wb");
	assert(file);
	for (unsigned i = 0; i < 64; i++) {
		uint8_t record[29] = {1,1,2,3,4,5,6,i,1,2,3,4,5,42};
		assert(fwrite(record, 1, sizeof(record), file) == sizeof(record));
	}
	assert(!fclose(file));
	bluetooth_restore();
	char saved[64 * 18];
	assert(fw89_bluetooth_bonds(saved, sizeof(saved)) == 64);
	assert(fw89_bluetooth_bonds(saved, 17) == 0);
	assert(fw89_bluetooth_connect(peer, "0123") == -ENOSPC);
	assert(fw89_bluetooth_bond(saved + 63 * 18, false) == 1);
	assert(!fw89_bluetooth_bond(saved + 63 * 18, true));
	assert(fw89_bluetooth_bonds(saved, sizeof(saved)) == 63);
	assert(!fw89_bluetooth_connect(peer, "0123"));
	wait_link(FW89_BT_CONNECTED);
	assert(!fw89_bluetooth_disconnect());
	wait_link(FW89_BT_DISCONNECTED);
	assert(fw89_bluetooth_bonds(saved, sizeof(saved)) == 64);
	char local[64];
	assert(fw89_bluetooth_local(local, "Телефон", 0) == 0 && !strcmp(local, "Телефон"));
	assert(fw89_bluetooth_local(NULL, "  ", 1) == -EINVAL);
	assert(!unlink("test-pan.bin.keys"));
	mode = 1;
	assert(!fw89_bluetooth_discover());
	assert(fw89_bluetooth_discover() == -EBUSY);
	assert(wait_for(FW89_BT_SCANNING).count == 0);
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	assert(!fw89_bluetooth_set_enabled(false));
	assert(!wait_for(FW89_BT_OFF).address[0]);
	assert(closed == 9);
	bluetooth_restore();
	assert(wait_for(FW89_BT_OFF).state == FW89_BT_OFF);
	mode = 0;
	assert(!fw89_bluetooth_set_enabled(true));
	wait_for(FW89_BT_READY);
	assert(!fw89_bluetooth_local(local, NULL, -1) && !strcmp(local, "Телефон"));
	assert(scan_enable == 2);
	assert(fw89_bluetooth_local(local, "", 1) == 1 && !strncmp(local, "FW89 ", 5));
	for (int i = 0; i < 100 && scan_enable != 3; i++)
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	assert(scan_enable == 3);
	bluetooth_shutdown();
	assert(!rename("test-pan.bin.enabled", "test-pan.bin.enabled.tmp"));
	bluetooth_restore();
	assert(!wait_for(FW89_BT_READY).count);
	assert(!fw89_bluetooth_bonds(saved, sizeof(saved)));
	key_replies = 0;
	elapsed += 301;
	unsigned first_id = offer(false);
	assert(bluetooth_answer(first_id, BT_JOIN, "0123") == -EINVAL);
	assert(!bluetooth_needs_pin(first_id));
	assert(!bluetooth_answer(first_id, 0, NULL));
	wait_link(FW89_BT_DISCONNECTED);
	expect_denied();
	elapsed += 299;
	expect_denied();
	elapsed += 2;
	unsigned id = offer(false);
	assert(bluetooth_answer(first_id, BT_WRITE, "0123") == -ENOENT);
	assert(!key_replies);
	assert(!bluetooth_answer(id, BT_PAIR_ONLY, "0123"));
	wait_link(FW89_BT_DISCONNECTED);
	assert(fw89_bluetooth_bond(peer, false) == 1 && key_replies == 1);
	bluetooth_shutdown();
	bluetooth_restore();
	assert(!wait_for(FW89_BT_READY).count);
	assert(fw89_bluetooth_preferences(peer, -1, NULL, NULL, NULL, name, sizeof(name)) >= 0);
	assert(!strcmp(name, "test"));
	/* A new bond without a mode still needs a service choice. */
	assert(fw89_bluetooth_mode(peer, -1) == FW89_BT_PAIR_ONLY);
	assert(fw89_bluetooth_mode(peer, BT_PAIR_ONLY) == -EINVAL);
	id = offer(true);
	elapsed += 46;
	wait_link(FW89_BT_DISCONNECTED);
	assert(bluetooth_answer(id, BT_WRITE, "") == -ENOENT);
	mode = REMOTE_ENCRYPT;
	id = offer(true);
	assert(!bluetooth_answer(id, BT_BROWSE, ""));
	wait_link(FW89_BT_CONNECTED);
	assert(fw89_bluetooth_profile() == BT_BROWSE && key_replies == 2);
	struct fw89_bluetooth_details d;
	fw89_bluetooth_details(&d);
	assert(d.session && d.mode == BT_BROWSE);
	assert(fw89_bluetooth_start(peer, FW89_BT_PUSH, "/abc", 0) == -EBUSY);
	assert(fw89_bluetooth_start(peer, FW89_BT_PUSH, "/abc", d.session + 1) == -EBUSY);
	assert(fw89_bluetooth_start(peer, FW89_BT_PUSH, "relative", d.session) == -EINVAL);
	assert(fw89_bluetooth_profile() == BT_BROWSE);
	assert(!fw89_bluetooth_start(peer, FW89_BT_GAMEPAD, NULL, d.session));
	wait_link(FW89_BT_LISTENING);
	fw89_bluetooth_details(&d);
	assert(d.seconds > 0 && d.seconds <= 300 && d.mode == BT_GAMEPAD);
	int transfer = fw89_bluetooth_start(peer, FW89_BT_PUSH, "/abc", d.session);
	assert(transfer > 0);
	assert(fw89_bluetooth_transfer(transfer, true) >= 0);
	wait_link(FW89_BT_DISCONNECTED);
	assert(fw89_bluetooth_transfer(transfer, false) == -ECANCELED);
	/* Legacy bonding can ask for a key before assigning a handle. */
	mode = EARLY_KEY;
	key_replies = 2; /* the cancelled push may have got as far as its key */
	assert(!fw89_bluetooth_bond(peer, true));
	id = offer(false);
	assert(key_replies == 2);
	assert(!bluetooth_answer(id, 0, NULL));
	wait_link(FW89_BT_DISCONNECTED);
	assert(pin_rejections == 1 && !fw89_bluetooth_bond(peer, false));
	assert(key_replies == 3);
	expect_denied();
	elapsed += 301;
	/* A failed name request must leave pairing intact. Retry on a saved link. */
	refuse_name = true;
	id = offer(false);
	assert(!bluetooth_answer(id, BT_PAIR_ONLY, "0123"));
	wait_link(FW89_BT_DISCONNECTED);
	assert(fw89_bluetooth_bond(peer, false) == 1 && key_replies == 4);
	assert(fw89_bluetooth_preferences(peer, -1, NULL, NULL, NULL, name, sizeof(name)) >= 0);
	assert(!name[0]);
	refuse_name = false;
	id = offer(true);
	assert(key_replies == 4);
	assert(!bluetooth_answer(id, BT_BROWSE, ""));
	wait_link(FW89_BT_CONNECTED);
	assert(key_replies == 5);
	assert(fw89_bluetooth_mode(peer, -1) == BT_BROWSE);
	for (int i = 0; i < 100; i++) {
		fw89_bluetooth_details(&d);
		if (d.name[0])
			break;
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	}
	assert(!strcmp(d.name, "test"));
	assert(!fw89_bluetooth_disconnect());
	wait_link(FW89_BT_DISCONNECTED);
	mode = LOST_KEY;
	expect_denied();
	elapsed += 301;
	incoming = 1;
	assert(wait_link(FW89_BT_LINK_ERROR).link_error == -EACCES);
	assert(pin_rejections == 2 && key_replies == 5);
	mode = MANY_DEVICES;
	assert(!fw89_bluetooth_discover());
	assert(wait_for(FW89_BT_READY).count == 8);
	struct fw89_bt_device list[FW89_BT_DEVICES];
	assert(fw89_bluetooth_devices(list, FW89_BT_DEVICES) == 32);
	assert(!strcmp(list[0].address, "3C:32:28:1E:14:0B"));
	assert(!list[0].name[0] && !strcmp(list[1].name, "PC2") && !strcmp(list[2].name, "test"));
	mode = 0;
	rounds = 1;
	assert(!fw89_bluetooth_start_search());
	for (int i = 0; i < 100 && rounds < 4; i++)
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	assert(rounds == 4 && fw89_bluetooth_devices(list, FW89_BT_DEVICES) == 2);
	assert(!strcmp(list[0].address, peer) && !strcmp(list[0].name, "test"));
	assert(!strcmp(list[1].address, "3C:32:28:1E:14:0C") && !strcmp(list[1].name, "test"));
	assert(!fw89_bluetooth_stop_search());
	wait_for(FW89_BT_READY);
	rounds = 0;
	assert(!fw89_bluetooth_discover());
	wait_for(FW89_BT_READY);
	assert(fw89_bluetooth_devices(list, FW89_BT_DEVICES) == 1);
	assert(!strcmp(list[0].address, peer));
	assert(!fw89_bluetooth_share(peer, "0123", BT_GAMEPAD));
	for (int i = 0; i < 100 && !pad_class; i++)
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	assert(pad_class);
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	elapsed += 290;
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	wait_link(FW89_BT_LISTENING);
	elapsed += 11;
	wait_link(FW89_BT_DISCONNECTED);
	for (int i = 0; i < 100 && pad_class; i++)
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	assert(!pad_class);
	mode = 1;
	cancelled = 0;
	assert(!fw89_bluetooth_discover());
	wait_for(FW89_BT_SCANNING);
	assert(!fw89_bluetooth_stop_search());
	wait_for(FW89_BT_READY);
	assert(cancelled == 1 && fw89_bluetooth_devices(list, FW89_BT_DEVICES) == 0);
	assert(!fw89_bluetooth_discover());
	wait_for(FW89_BT_SCANNING);
	assert(!fw89_bluetooth_start(peer, FW89_BT_GAMEPAD, NULL, 0));
	wait_link(FW89_BT_LISTENING);
	assert(cancelled == 2);
	assert(!fw89_bluetooth_disconnect());
	wait_link(FW89_BT_DISCONNECTED);
	/* Outgoing reconnect preferences don't block the host's selected mode. */
	assert(fw89_bluetooth_mode(peer, FW89_BT_SPEAKER) == BT_SPEAKER);
	bluetooth_shutdown();
	bluetooth_restore();
	wait_for(FW89_BT_READY);
	assert(fw89_bluetooth_mode(peer, -1) == BT_SPEAKER);
	assert(fw89_bluetooth_mode(peer, BT_WRITE) == BT_WRITE);
	wait_link(FW89_BT_DISCONNECTED);
	assert(!fw89_bluetooth_preferences(peer, 0, NULL, NULL, NULL, NULL, 0));
	bluetooth_shutdown();
	bluetooth_restore();
	wait_for(FW89_BT_READY);
	assert(fw89_bluetooth_mode(peer, -1) == BT_WRITE);
	elapsed += 301;
	incoming = 1;
	wait_link(FW89_BT_CONNECTED);
	assert(fw89_bluetooth_profile() == BT_WRITE);
	assert(!fw89_bluetooth_disconnect());
	wait_link(FW89_BT_DISCONNECTED);
	assert(fw89_bluetooth_mode(peer, BT_GAMEPAD) == BT_GAMEPAD);
	expect_denied();
	elapsed += 301;
	assert(!fw89_bluetooth_discover());
	wait_for(FW89_BT_SCANNING);
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	incoming = 1;
	wait_link(FW89_BT_CONFIGURING);
	fw89_bluetooth_details(&d);
	assert(d.mode == BT_GAMEPAD);
	assert(cancelled == 3);
	assert(!fw89_bluetooth_disconnect());
	wait_link(FW89_BT_DISCONNECTED);
	/* A PC can close the pairing link before answering the name request. */
	mode = 0;
	assert(!fw89_bluetooth_bond(peer, true));
	refuse_name = true;
	assert(!fw89_bluetooth_discover());
	assert(wait_for(FW89_BT_READY).count == 1);
	refuse_name = false;
	disconnect_on_name = true;
	assert(!fw89_bluetooth_start(peer, FW89_BT_PAIR_ONLY, NULL, 0));
	id = wait_offer(false);
	assert(bluetooth_needs_pin(id));
	assert(!bluetooth_answer(id, BT_PAIR_ONLY, "0123"));
	wait_link(FW89_BT_DISCONNECTED);
	assert(fw89_bluetooth_bond(peer, false) == 1);
	disconnect_on_name = false;
	assert(!fw89_bluetooth_discover());
	assert(wait_for(FW89_BT_READY).count == 1);
	bluetooth_shutdown();
	bluetooth_restore();
	assert(!wait_for(FW89_BT_READY).count);
	assert(fw89_bluetooth_preferences(peer, -1, NULL, NULL, NULL, name, sizeof(name)) >= 0);
	assert(!strcmp(name, "test"));
	/* A new incoming page takes priority over an unanswered SDP query. */
	assert(fw89_bluetooth_mode(peer, BT_BROWSE) == BT_BROWSE);
	incoming_during_probe = true;
	assert(!fw89_bluetooth_start(peer, FW89_BT_PAIR_ONLY, NULL, 0));
	id = wait_offer(true);
	assert(bluetooth_needs_pin(id));
	assert(!bluetooth_answer(id, BT_PAIR_ONLY, "0123"));
	wait_link(FW89_BT_CONNECTED);
	assert(!incoming_during_probe && fw89_bluetooth_profile() == BT_BROWSE);
	assert(fw89_bluetooth_speed(1625000) == -EBUSY);
	assert(!fw89_bluetooth_disconnect());
	wait_link(FW89_BT_DISCONNECTED);
	assert(fw89_bluetooth_speed(0) == 1625000);
	assert(fw89_bluetooth_speed(4000000) == -ERANGE);
	assert(!fw89_bluetooth_speed(3250000));
	wait_for(FW89_BT_READY);
	assert(fw89_bluetooth_speed(0) == 1625000);
	assert(!fw89_bluetooth_speed(921600));
	wait_for(FW89_BT_READY);
	assert(fw89_bluetooth_speed(0) == 921600);
	assert(!fw89_bluetooth_speed(1625000));
	wait_for(FW89_BT_READY);
	assert(fw89_bluetooth_speed(0) == 1625000);
	/* A late ACL frame is dropped, at idle and before a command's reply (L48). */
	for (int i = 0; i < 2; i++) {
		stray = i ? 3 : 1;
		if (i)
			assert(!fw89_bluetooth_discover());
		for (int n = 0; n < 300 && stray; n++)
			nanosleep(&(struct timespec){.tv_nsec = 5000000L}, NULL);
		nanosleep(&(struct timespec){.tv_nsec = 100000000L}, NULL);
		wait_for(FW89_BT_READY);
		assert(!stray && fw89_bluetooth_speed(0) == 1625000);
	}
	/* A stream that lost its place starts afresh, as after a UART error. */
	stray = 2;
	for (int i = 0; i < 300 && fw89_bluetooth_speed(0) != 921600; i++)
		nanosleep(&(struct timespec){.tv_nsec = 5000000L}, NULL);
	assert(wait_for(FW89_BT_READY).error == 0 && fw89_bluetooth_speed(0) == 921600);
	assert(!fw89_bluetooth_speed(1625000));
	wait_for(FW89_BT_READY);
	for (int rate = 921600; rate >= 115200; rate /= 8) {
		rx_fault = true;
		for (int i = 0; i < 300 && fw89_bluetooth_speed(0) != rate; i++)
			nanosleep(&(struct timespec){.tv_nsec = 5000000L}, NULL);
		assert(fw89_bluetooth_speed(0) == rate);
	}
	assert(fw89_bluetooth_bond(peer, false) == 1);
	rx_fault = true;
	assert(wait_for(FW89_BT_ERROR).error == -EIO);
	assert(!fw89_bluetooth_set_enabled(false));
	wait_for(FW89_BT_OFF);
	assert(!fw89_bluetooth_set_enabled(true));
	wait_for(FW89_BT_READY);
	assert(!fw89_bluetooth_speed(115200));
	wait_for(FW89_BT_READY);
	assert(fw89_bluetooth_speed(0) == 115200);
	bluetooth_shutdown();
	assert(!fw89_bluetooth_speed(0));
	bluetooth_restore();
	wait_for(FW89_BT_READY);
	assert(fw89_bluetooth_speed(0) == 1625000);
	assert(!fw89_bluetooth_set_enabled(false));
	wait_for(FW89_BT_OFF);
	assert(!fw89_bluetooth_set_enabled(true));
	wait_for(FW89_BT_READY);
	test_failed_search();
	test_silent_search();
	test_no_wake(peer);
	test_pages(peer);
	assert(!fw89_bluetooth_set_enabled(false));
	wait_for(FW89_BT_OFF);
	/* A controller without the sleep works; an idle worker doesn't poll it. */
	assert(sleep_modes);
	refuse_sleep = true;
	int asked = sleep_modes;
	longest_wait = 0;
	assert(!fw89_bluetooth_set_enabled(true));
	wait_for(FW89_BT_READY);
	assert(sleep_modes == asked + 1);
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	assert(longest_wait > 1000);
	assert(!fw89_bluetooth_set_enabled(false));
	wait_for(FW89_BT_OFF);
	assert(told_paired);
	unlink("test-pan.bin.enabled");
	unlink("test-pan.bin.peers");
	unlink("test-pan.bin.keys");
	unlink("test-pan.bin.identity");
	return 0;
}
