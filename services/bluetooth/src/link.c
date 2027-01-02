/* SPDX-License-Identifier: MIT */
/* Bluetooth Classic, one ACL link, outgoing PANU or authorized incoming services.
 * Vol 2 Part E (HCI), Vol 3 Part A (L2CAP). The EL71 BRF6150 has six 339-byte
 * ACL buffers. Only transmit after a credit, including continuation packets. */
#include "link.h"
#include "audio.h"
#include "remote.h"
#include "speaker.h"
#include "sdp.h"
#include "rfcomm.h"
#include <bluetooth/pan.h>
#include <platform/bluetooth.h>
#include <platform/cpu.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
	MTU = 1691, CID = 0x40, BNEP = 15, SIGNAL = 1,
	ACL_SIZE = 339, CREDITS = 6, NO_HANDLE = 0xffff, STREAM_PRIO = 165,
	CREATE = 0x405, DISCONNECT = 0x406, CANCEL = 0x408, ACCEPT = 0x409, REJECT = 0x40a,
	KEY_REPLY = 0x40b, KEY_NEG = 0x40c, PIN = 0x40d, PIN_NEG = 0x40e, AUTH = 0x411, ENCRYPT = 0x413,
	PACKET_TYPE = 0x40f, REMOTE_NAME = 0x419, SNIFF = 0x803, EXIT_SNIFF = 0x804, EXIT_PARK = 0x806, LINK_POLICY = 0x80d,
	SLEEP_MODE = 0xff0c, LINK_QUALITY = 0x1403, RSSI = 0x1405, ROLE = 0x809,
	TX_POWER = 0xc2d, FAILED_CONTACTS = 0x1401, AFH_MAP = 0x1406, RADIO = 6,
	REMOTE_FEATURES = 0x41b, REMOTE_VERSION = 0x41d,
	SNIFF_AFTER_MS = 5000,
	EMPTY_LIMIT_US = 30000, /* longer than a full SBC packet of sound */
	SNIFF_TRIES = 5, /* after collisions */
	LINGER_MS = 2000, LINGER_MAX_MS = 8000, /* a new bond's link, for the peer's search */
	ENCRYPT_MS = 3000, /* the stock's, A08CF4EC */
	/* A sender opens the remote control once the stream is there: Android's own timers for it end
	 * after 3.5 s. After a refusal, as when both sides open it at once, again after 0.1 to 1 s. */
	REMOTE_MS = 5000, REMOTE_TRIES = 3,
	WAIT_MS = 1000, /* bounds what a missed wake-up can cost */
};

/* A peer's packet this side can't take: the line says which check it was. */
static int protocol_error(int line) {
	printf("bluetooth: link.c:%d refused a packet\n", line);
	return -EPROTO;
}

/* Write Link Policy: role switch, hold, sniff and park as in the stock. While a PIN is typed only the
 * role switch. */
enum { POLICY_ALL = 0x0f, POLICY_PAIRING = 1 };
enum mode { ACTIVE, HOLD, SNIFFING, PARKED };
/* The link's low-power mode, whichever side asked for it. */
enum sniff { SNIFF_OFF, SNIFF_ASKED, SNIFF_ON, SNIFF_LEAVING, SNIFF_REFUSED };
enum phase { PAGE, AUTHENTICATE, SECURE, CHANNEL, CONFIG, NETWORK, ONLINE, AUTHORIZE };
struct channel {
	uint16_t local, remote, mtu;
	uint8_t pending_id;
	bool rx, tx;
};
/* The incoming channels: SDP, the service's own (up to three), and a file sent beside it. */
enum { REMOTE_SLOT = 3, FILE_SLOT, SLOTS };
/* A service that the peer looked for or a channel that it asked for, for the log. */
struct asked {
	uint16_t what;
	bool asked, got;
};

struct link {
	struct channel channels[SLOTS];
	uint8_t remote_reply[4][AVRCP_REPLY];
	uint16_t remote_size[4];
	unsigned remote_head, remote_tail, remote_tries;
	uint32_t remote_at; /* when this side opens the remote control, 0: never */
	struct avdtp_client client;
	unsigned opening;
	uint8_t control_reply[20], control_size;
	uint8_t control_command[36], command_size;
	unsigned attributes, push_channel;
	bool pad_ready, wait_peer, naming;
	uint8_t encrypt_tries;  /* refused starts of the encryption */
	uint32_t encrypt_again; /* when it is asked for once more, or 0 */
	bool crossed; /* both sides page: one of the two attempts may fail */
	uint32_t name_deadline;
	struct rfcomm *rf;
	uint8_t sdp[MTU];
	int reply;
	struct bt_request *request;
	enum phase phase;
	uint8_t deferred_auth, deferred_id, deferred_channel[4];
	uint32_t deadline;
	uint16_t handle, cid, mtu;
	unsigned credits;
	bool media_packet, audio_busy;
	uint32_t audio_since, idle_us, credit_warning; /* idle_us: this thread waited since audio_since */
	enum sniff sniff;
	uint8_t mode, policy; /* policy: the last one sent, 0 for none */
	uint8_t sniff_tries;
	uint32_t linger_at, linger_end;
	bool traffic, sniff_said, pairing, packets_requested;
	bool paused; /* the peer switched encryption off, for a role switch */
	uint32_t encrypt_by;
	uint32_t traffic_at, leave_at;
	bool streaming, sleep_asked, sleep_refused;
	int priority; /* the thread's without audio */
	uint32_t stream_at, starved_at, starved_us, write_us, empty_at, empty_us;
	unsigned stream_packets, stream_pieces, slowest_write, longest_starved;
	bool ask_radio;
	int radio[RADIO];
	unsigned peer_asked, events_said, modes_said, refusals_said;
	bool rx_ready, tx_ready, pan, active, closing, sink_ready;
	bool speaker_loss_said;
	uint8_t rx[MTU + 4], tx[MTU + 4];
	size_t got, needed, sent, total;
	struct asked sdp_asked[8], psm_asked[4];
	uint32_t up_at;
	struct {
		uint8_t payload[48];
		uint8_t len;
	} signals[8];
	unsigned head, tail;
};

static void note(struct asked *list, size_t n, uint16_t what, bool got) {
	for (size_t i = 0; i < n; i++) {
		if (!list[i].asked)
			list[i] = (struct asked){what, true, got};
		if (list[i].what == what) {
			list[i].got |= got;
			return;
		}
	}
}

/* The UUIDs that an SDP request looks for, and whether anything was found. */
static void note_sdp(struct link *l, const uint8_t *p, size_t n, const uint8_t *answer, size_t len) {
	if (n < 7 || (p[0] != 2 && p[0] != 6) || p[5] != 0x35)
		return;
	/* A search answers with a count, a search with attributes with a list, 11 bytes when empty. */
	bool got = answer[0] == p[0] + 1 && (p[0] == 2 ? answer[5] || answer[6] : len > 11);
	size_t end = 7u + p[6] < n ? 7u + p[6] : n;
	for (size_t i = 7; i + 3 <= end;) {
		size_t size = p[i] == 0x19 ? 2 : p[i] == 0x1a ? 4 : p[i] == 0x1c ? 16 : 0;
		if (!size || i + 1 + size > end)
			break;
		const uint8_t *id = p + i + (size == 2 ? 1 : 3);
		note(l->sdp_asked, sizeof(l->sdp_asked) / sizeof(struct asked), id[0] << 8 | id[1], got);
		i += 1 + size;
	}
}

static unsigned acl_packets(const struct link *l) {
	return l->request->acl_packets ? l->request->acl_packets : CREDITS;
}

static size_t acl_size(const struct link *l) {
	return l->request->acl_size && l->request->acl_size < ACL_SIZE ? l->request->acl_size : ACL_SIZE;
}

static bool is_speaker(const struct link *l) {
	return l->request->mode == BT_SPEAKER;
}

static uint16_t get(const uint8_t *p) {
	return p[0] | (p[1] << 8);
}
static void put(uint8_t *p, uint16_t n) {
	p[0] = n;
	p[1] = n >> 8;
}
static uint32_t tick(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec * 1000u + (uint32_t)t.tv_nsec / 1000000u;
}
static void link_summary(const struct link *l) {
	char text[120];
	size_t at = 0;
	for (size_t i = 0; i < sizeof(l->sdp_asked) / sizeof(struct asked) && l->sdp_asked[i].asked; i++)
		at += snprintf(text + at, sizeof(text) - at, " %04x%c", l->sdp_asked[i].what,
		               l->sdp_asked[i].got ? '+' : '-');
	at += snprintf(text + at, sizeof(text) - at, " channels");
	for (size_t i = 0; i < sizeof(l->psm_asked) / sizeof(struct asked) && l->psm_asked[i].asked; i++)
		at += snprintf(text + at, sizeof(text) - at, " %02x%c", l->psm_asked[i].what,
		               l->psm_asked[i].got ? '+' : '-');
	printf("bluetooth: the link was up for %lu ms, opened by the %s; the peer looked for%s\n",
	       (unsigned long)(tick() - l->up_at), l->request->incoming || l->request->paged ? "peer" : "phone", text);
}

static void delay(void) {
	struct timespec t = {.tv_nsec = 1000000};
	nanosleep(&t, NULL);
}

static void traffic(struct link *l) {
	l->traffic = true;
	l->traffic_at = tick();
}

static void erase_pin(void *p, size_t size) {
	volatile uint8_t *v = p;
	while (size--)
		*v++ = 0;
}

/* The controller may take one command at a time. Those that can wait do so until it has answered. */
static bool command_waits;
static uint32_t command_at;

static bool command_pending(void) {
	return command_waits && tick() - command_at < WAIT_MS;
}

static int send_cmd(unsigned op, const uint8_t *data, size_t n) {
	uint8_t packet[27] = {1, op & 255, op >> 8, n};
	if (n > sizeof(packet) - 4)
		return -EINVAL;
	memcpy(packet + 4, data, n);
	command_waits = true;
	command_at = tick();
	int rc = platform_bt_write(packet, n + 4);
	erase_pin(packet, sizeof(packet));
	return rc;
}

static int signal_send(struct link *l, unsigned code, unsigned id, const uint8_t *data, size_t n) {
	if (l->head - l->tail >= 8 || n > 44)
		return -ENOBUFS;
	unsigned i = l->head++ % 8;
	uint8_t *p = l->signals[i].payload;
	p[0] = code;
	p[1] = id;
	put(p + 2, n);
	memcpy(p + 4, data, n);
	l->signals[i].len = n + 4;
	return 0;
}

static bool audio_link(const struct link *l) {
	return l->request->mode == BT_AUDIO || l->request->mode == BT_HEADPHONES ||
	       l->request->mode == BT_SPEAKER;
}

/* The system's clock moves in steps of 10 ms: too coarse for a write or a wait for credits. */
static uint32_t micros(void) {
	return (uint32_t)cpu_time_us();
}

static uint32_t spent(uint32_t *total, unsigned *most, uint32_t since) {
	uint32_t us = micros() - since;
	*total += us;
	if (us > *most)
		*most = us;
	return us;
}

/* Sound that is ready goes out before the player decodes more: above the decoder's urgent chunks,
 * below the output (services/audiod/src/thread.h). Otherwise as the UI. */
static void stream_priority(struct link *l, bool raise) {
	struct sched_param p;
	int policy;
	if (!l->priority && !pthread_getschedparam(pthread_self(), &policy, &p))
		l->priority = p.sched_priority;
	if (l->priority)
		pthread_setschedprio(pthread_self(), raise ? STREAM_PRIO : l->priority);
}

static void stream_started(struct link *l) {
	if (l->streaming)
		return;
	stream_priority(l, true);
	l->streaming = true;
	l->stream_at = tick();
	l->stream_packets = l->stream_pieces = l->slowest_write = l->longest_starved = 0;
	l->write_us = l->starved_us = l->empty_us = 0;
}

/* Tells a slow controller wake-up (write) from a slow radio (credits) in a phone's log. */
static void stream_report(struct link *l, uint32_t end) {
	printf("bluetooth: audio packets=%u in %u, buffers=%u ms=%lu writing=%lu ms slowest=%u us longest without credits=%u us all=%lu ms awake=%d empty=%lu ms\n",
	       l->stream_packets, l->stream_pieces, acl_packets(l), (unsigned long)(end - l->stream_at),
	       (unsigned long)l->write_us / 1000, l->slowest_write, l->longest_starved,
	       (unsigned long)l->starved_us / 1000, l->request->kept_awake,
	       (unsigned long)l->empty_us / 1000);
}

static void stream_ended(struct link *l) {
	if (!l->streaming)
		return;
	stream_priority(l, false);
	l->streaming = false;
	if (l->stream_packets)
		stream_report(l, l->traffic_at);
}

static int transmit(struct link *l) {
	if (l->paused)
		return 0;
	if (!l->credits) {
		if (l->credit_warning && (int32_t)(tick() - l->credit_warning) >= 0) {
			l->credit_warning = 0;
			printf("bluetooth: A2DP waiting 500 ms for ACL credits\n");
			l->ask_radio = true;
		}
		return 0;
	}
	if (l->sent == l->total) {
		uint16_t cid = SIGNAL;
		int len;
		if (l->tail != l->head) {
			unsigned i = l->tail++ % 8;
			len = l->signals[i].len;
			memcpy(l->tx + 4, l->signals[i].payload, len);
		} else if (l->reply) {
			cid = l->channels[0].remote;
			len = l->reply;
			memcpy(l->tx + 4, l->sdp, len);
			l->reply = 0;
		} else if (l->remote_tail != l->remote_head) {
			unsigned slot = l->remote_tail++ % 4;
			cid = l->channels[3].remote;
			len = l->remote_size[slot];
			memcpy(l->tx + 4, l->remote_reply[slot], len);
		} else if (l->request->encrypted && l->channels[3].rx && l->channels[3].tx &&
		           (len = is_speaker(l) ? remote_poll(l->tx + 4) : avrcp_poll(l->tx + 4)) > 0) {
			cid = l->channels[3].remote;
		} else if (l->control_size) {
			cid = l->channels[1].remote;
			len = l->control_size;
			memcpy(l->tx + 4, l->control_reply, len);
			l->control_size = 0;
		} else if (l->command_size) {
			cid = l->channels[1].remote;
			len = l->command_size;
			memcpy(l->tx + 4, l->control_command, len);
			l->command_size = 0;
		} else if (l->channels[FILE_SLOT].remote && l->rf &&
		           (len = rfcomm_next(l->rf, l->tx + 4, l->channels[FILE_SLOT].mtu))) {
			if (len < 0)
				return len;
			cid = l->channels[FILE_SLOT].remote;
		} else if (audio_link(l) && l->request->mode != BT_SPEAKER && l->channels[2].tx && l->channels[2].rx) {
			cid = l->channels[2].remote;
			len = avdtp_packet(l->tx + 4, l->channels[2].mtu);
			if (len <= 0) {
				l->audio_busy = false;
				return len;
			}
			l->media_packet = true;
			stream_started(l);
			if (!l->audio_busy) {
				l->audio_since = tick();
				l->idle_us = 0;
				l->audio_busy = true;
			}
		} else if (l->pad_ready) {
			cid = l->channels[2].remote;
			if (!bt_pad_next(l->tx + 5))
				return 0;
			l->tx[4] = 0xa1;
			len = 4;
		} else if (l->rf && !l->channels[FILE_SLOT].remote) {
			unsigned i = l->request->mode == BT_PUSH ? 2 : 1;
			cid = l->channels[i].remote;
			len = rfcomm_next(l->rf, l->tx + 4, l->channels[i].mtu);
			if (len <= 0)
				return len;
		} else if (l->pan) {
			cid = l->cid;
			len = bt_pan_next(l->tx + 4, MTU);
			if (len <= 0)
				return len;
		} else {
			return 0;
		}
		put(l->tx, len);
		put(l->tx + 2, cid);
		l->total = len + 4;
		l->sent = 0;
	}
	uint8_t frame[5 + ACL_SIZE] = {2};
	size_t n = l->total - l->sent;
	if (n > acl_size(l))
		n = acl_size(l);
	put(frame + 1, l->handle | (l->sent ? 0x1000 : 0x2000));
	put(frame + 3, n);
	memcpy(frame + 5, l->tx + l->sent, n);
	if (l->empty_at && l->media_packet) {
		uint32_t us = micros() - l->empty_at;
		/* An idle link between songs says nothing about the next one's capacity. */
		if (us < EMPTY_LIMIT_US) {
			l->empty_us += us;
			avdtp_idle(us);
		}
	}
	l->empty_at = 0;
	if (!--l->credits)
		l->starved_at = micros();
	traffic(l);
	if (!l->credits && l->media_packet)
		l->credit_warning = tick() + 500;
	l->sent += n;
	/* BlueMoon's stock feeds the eight-byte FIFO from the TX interrupt.
	 * Keep the measured polling path on the BRF6150. */
	uint32_t start = micros();
#ifdef FW89_SGOLD_FULL
	int rc = platform_bt_write(frame, n + 5);
#else
	int rc = l->rf && !l->channels[FILE_SLOT].remote ? platform_bt_write_polled(frame, n + 5) : platform_bt_write(frame, n + 5);
#endif
	l->idle_us += spent(&l->write_us, &l->slowest_write, start);
	l->stream_pieces += l->media_packet;
	if (!rc && l->media_packet && l->sent == l->total) {
		l->media_packet = false;
		l->stream_packets++;
		if (tick() - l->stream_at >= 10000) {
			stream_report(l, tick());
			l->ask_radio = true;
			l->streaming = false;
			stream_started(l);
		}
		enum audio_turn turn = audio_turn(tick() - l->audio_since, l->idle_us, bt_audio_full());
		if (turn == TURN_KEEP)
			sched_yield();
		else
			l->audio_busy = false;
		if (turn == TURN_GIVE)
			delay();
	}
	return rc;
}

static int configure(struct link *l, uint8_t id, const uint8_t *p, size_t n) {
	if (n < 4 || get(p) != CID || !l->cid || get(p + 2))
		return protocol_error(__LINE__);
	uint16_t mtu = 672;
	for (size_t i = 4; i < n;) {
		if (i + 2 > n || i + 2 + p[i + 1] > n)
			return protocol_error(__LINE__);
		if (p[i] == 1 && p[i + 1] == 2)
			mtu = get(p + i + 2);
		i += 2 + p[i + 1];
	}
	uint8_t rsp[10] = {0};
	put(rsp, l->cid);
	if (mtu < MTU) {
		put(rsp + 4, 1);
		rsp[6] = 1;
		rsp[7] = 2;
		put(rsp + 8, MTU);
		return signal_send(l, 5, id, rsp, 10);
	}
	l->mtu = mtu;
	l->tx_ready = true;
	return signal_send(l, 5, id, rsp, 6);
}

static int accept_channel(struct link *l, unsigned i, uint8_t id) {
	struct channel *c = &l->channels[i];
	uint8_t rsp[8] = {0};
	put(rsp, c->local);
	put(rsp + 2, c->remote);
	int rc = signal_send(l, 3, id, rsp, sizeof(rsp));
	if (rc)
		return rc;
	c->pending_id = 0;
	uint8_t cfg[] = {0, 0, 0, 0, 1, 2, 0, 0};
	put(cfg, c->remote);
	put(cfg + 6, MTU);
	return signal_send(l, 4, 10 + i, cfg, sizeof(cfg));
}

/* Outgoing PAN already uses CID for BNEP. A peer may open SDP on the
 * same ACL while checking the services of a newly paired device. */
static unsigned sdp_cid(const struct link *l) {
	return l->request->mode == BT_JOIN ? CID + 1 : CID;
}

static void remote_refused(struct link *l) {
	l->opening = 0;
	if (++l->remote_tries < REMOTE_TRIES)
		l->remote_at = (tick() + 100 + micros() % 900) | 1;
	else
		puts("bluetooth: the sender has no remote control");
}

static int incoming(struct link *l, uint8_t code, uint8_t id, const uint8_t *p, size_t n) {
	uint8_t rsp[10] = {0};
	if (n < 4)
		return protocol_error(__LINE__);
	if (code == 2) {
		if (n != 4 || get(p + 2) < CID)
			return protocol_error(__LINE__);
		put(rsp + 2, get(p + 2));
		if (l->phase == AUTHORIZE) {
			if (!l->deferred_id) {
				l->deferred_id = id;
				memcpy(l->deferred_channel, p, 4);
				put(rsp + 4, 1);
				put(rsp + 6, 2); /* Authorization pending */
			} else {
				put(rsp + 4, 4);
			}
			return signal_send(l, 3, id, rsp, 8);
		}
		unsigned psm = get(p);
		bool speaker = l->request->mode == BT_SPEAKER;
		/* A new bond's peer keeps what it finds now: Android offers only that later. */
		bool search = psm == 1 && (l->request->mode == BT_PAIR_ONLY || l->request->mode == BT_PROFILES);
		if (l->request->mode >= BT_PAIR_ONLY && !speaker && !search) {
			put(rsp + 4, 3);
			return signal_send(l, 3, id, rsp, 8);
		}
		/* The peer sends a file although it was let in for another service. */
		if (psm == 3 && l->request->incoming && l->request->mode >= BT_LOCAL &&
		    (l->request->mode <= BT_AUDIO || speaker) && !l->channels[1].remote && !l->channels[FILE_SLOT].remote) {
			l->request->mode = BT_BROWSE;
			l->request->push_only = true;
			if (l->phase == ONLINE)
				bt_link_update(BT_CONNECTED, NULL);
		}
		bool pad = l->request->mode == BT_GAMEPAD;
		bool audio = audio_link(l);
		/* Or while it uses that service. */
		bool beside = psm == 3 && l->request->incoming && l->request->mode >= BT_LOCAL &&
		              (l->request->mode <= BT_AUDIO || speaker) && (l->phase == ONLINE || l->phase == NETWORK);
		unsigned i = beside ? FILE_SLOT : psm == 1 ? 0 : pad && psm == 0x13 ? 2 : 1;
		if (audio && psm == 0x17) /* AVCTP control, independent of the two AVDTP channels */
			i = 3;
		if (audio && psm == 0x19 && (speaker ? speaker_open() : avdtp_open()))
			i = 2;
		struct channel *c = &l->channels[i];
		unsigned service = audio ? 0x19 : pad ? 0x11 : l->request->mode >= BT_LOCAL ? BNEP : 3;
		if (i == 1 && (l->request->mode == BT_JOIN || psm != service)) {
			put(rsp + 4, 2);
			return signal_send(l, 3, id, rsp, 8);
		}
		for (unsigned j = 0; j < SLOTS; j++) {
			if (c->remote || l->channels[j].remote == get(p + 2) || (speaker && i && l->opening == i)) {
				put(rsp + 4, 4);
				return signal_send(l, 3, id, rsp, 8);
			}
		}
		bool pending = i && l->request->incoming &&
		               (l->phase == AUTHENTICATE || l->phase == SECURE);
		if (i && !pending && !beside && l->phase != ONLINE &&
		    !(i == 3 && l->request->encrypted && l->phase == CHANNEL)) {
			put(rsp + 4, 3);
			return signal_send(l, 3, id, rsp, 8);
		}
		*c = (struct channel){.local = sdp_cid(l) + i, .remote = get(p + 2), .mtu = 672};
		/* BlueZ as a sink opens the transport and waits for the source
		 * to start. Send Start once both media directions are configured. */
		if (i == 2 && l->request->mode == BT_AUDIO)
			l->opening = i;
		if (!pending)
			return accept_channel(l, i, id);
		/* BlueZ can finish SDP and request RFCOMM while the PIN dialog is open. */
		c->pending_id = id;
		put(rsp, c->local);
		put(rsp + 4, 1); /* Pending */
		put(rsp + 6, 1); /* Authentication pending */
		return signal_send(l, 3, id, rsp, 8);
	}
	if (get(p) < sdp_cid(l) || get(p) >= sdp_cid(l) + SLOTS)
		return protocol_error(__LINE__);
	unsigned i = get(p) - sdp_cid(l);
	struct channel *c = &l->channels[i];
	if (!c->remote || (c->pending_id && code != 6))
		return protocol_error(__LINE__);
	if (code == 6) {
		if (n != 4 || get(p + 2) != c->remote)
			return protocol_error(__LINE__);
		if (i == 3) {
			avrcp_closed();
			remote_closed();
			l->remote_tail = l->remote_head;
			*c = (struct channel){0};
			if (l->opening == REMOTE_SLOT)
				remote_refused(l);
			return signal_send(l, 7, id, p, n);
		}
		if (i == FILE_SLOT) {
			rfcomm_close(l->rf);
			l->rf = NULL;
			*c = (struct channel){0};
			return signal_send(l, 7, id, p, n);
		}
		if (l->request->mode == BT_PUSH && i == 2)
			return -ECONNRESET;
		if (i && audio_link(l)) {
			if (i == 1)
				l->request->peer_closed = true;
			printf("bluetooth: peer closed audio channel %u\n", i);
			if (l->request->mode == BT_SPEAKER)
				stream_ended(l);
			avdtp_reset();
			speaker_reset();
			l->command_size = l->client.expected = 0;
			if (l->opening != REMOTE_SLOT)
				l->opening = 0;
			l->remote_at = 0;
			l->sink_ready = false;
			bt_link_update(BT_CONFIGURING, NULL);
			if (i == 1)
				l->control_size = 0;
		}
		if (i && (l->pan || l->request->mode == BT_GAMEPAD)) {
			l->request->peer_closed = true;
			return -ECONNRESET;
		}
		if (!i) {
			l->reply = 0;
			l->linger_at = tick() + LINGER_MS / 2;
		} else if (l->request->mode != BT_PUSH && !l->channels[FILE_SLOT].remote) {
			rfcomm_close(l->rf);
			l->rf = NULL;
		}
		*c = (struct channel){0};
		return signal_send(l, 7, id, p, n);
	}
	if (get(p + 2))
		return protocol_error(__LINE__);
	if (code == 4) {
		for (size_t off = 4; off < n;) {
			if (off + 2 > n || off + 2 + p[off + 1] > n)
				return protocol_error(__LINE__);
			if (p[off] == 1 && p[off+1] == 2) {
				unsigned size = get(p + off + 2);
				if (size < 48)
					return protocol_error(__LINE__);
				c->mtu = size < MTU ? size : MTU;
			}
			off += 2 + p[off+1];
		}
		put(rsp, c->remote);
		c->tx = true;
		return signal_send(l, 5, id, rsp, 6);
	}
	if (n < 6 || id != 10 + i)
		return protocol_error(__LINE__);
	if (get(p + 4) == 4) /* pending: the answer follows */
		return 0;
	if (get(p + 4))
		return -EPROTONOSUPPORT;
	c->rx = true;
	return 0;
}

static int open_service(struct link *l, unsigned i) {
	uint8_t channel[] = {!audio_link(l) ? (i == 1 ? 1 : 3) : i == REMOTE_SLOT ? 0x17 : 0x19, 0, CID + i, 0};
	l->opening = i;
	return signal_send(l, 2, 20 + i, channel, sizeof(channel));
}

static int open_remote(struct link *l) {
	if (!l->remote_at || l->opening || (int32_t)(tick() - l->remote_at) < 0)
		return 0;
	l->remote_at = 0;
	return l->channels[REMOTE_SLOT].remote ? 0 : open_service(l, REMOTE_SLOT);
}

static int accept_service(struct link *l, unsigned id, const uint8_t *p, size_t n) {
	unsigned i = l->opening;
	if (!i || n != 8 || id != 20 + i)
		return protocol_error(__LINE__);
	if (get(p + 4) == 1)
		return 0;
	if (get(p + 4) && i == REMOTE_SLOT) {
		remote_refused(l);
		return 0;
	}
	if (get(p + 4)) /* the channel ids mean nothing in a refusal */
		return -ECONNREFUSED;
	if (get(p + 2) != CID + i || get(p) < CID)
		return protocol_error(__LINE__);
	struct channel *c = &l->channels[i];
	*c = (struct channel){.local = CID + i, .remote = get(p), .mtu = 672};
	uint8_t cfg[] = {0,0,0,0,1,2,0,0};
	put(cfg, c->remote);
	put(cfg + 6, MTU);
	return signal_send(l, 4, 10 + i, cfg, sizeof(cfg));
}

/* What a headset asked for in vain, for the log. */
static void refused(struct link *l, const char *what, unsigned which, unsigned reason) {
	if (audio_link(l) && l->refusals_said++ < 16)
		printf("bluetooth: refused %s %02x, reason=%u, phase=%u\n", what, which, reason, (unsigned)l->phase);
}

static int signal_one(struct link *l, uint8_t code, uint8_t id, const uint8_t *p, size_t n) {
	uint8_t r[12] = {0};
	if ((l->request->mode == BT_HEADPHONES || l->request->mode == BT_PROFILES ||
	            l->request->mode == BT_PUSH || (l->request->mode == BT_SPEAKER && l->opening)) &&
	        code == 3)
		return accept_service(l, id, p, n);
	if (code == 2 || ((code == 4 || code == 5 || code == 6) &&
	    (l->request->mode != BT_JOIN || (n >= 2 && get(p) == sdp_cid(l)))))
	{
		unsigned before = l->head;
		int rc = incoming(l, code, id, p, n);
		/* The answer's result: open or pending. */
		if (code == 2 && !rc && l->head != before) {
			unsigned result = get(l->signals[before % 8].payload + 8);
			note(l->psm_asked, sizeof(l->psm_asked) / sizeof(struct asked), get(p), result < 2);
			if (result > 1)
				refused(l, "channel", get(p), result);
		}
		return rc;
	}
	switch (code) {
	case 1:
		if (id != 10 + REMOTE_SLOT)
			return -EPROTONOSUPPORT;
		/* The remote control's channel is gone: the peer closed it before it read its configuration. */
		if (l->opening == REMOTE_SLOT && l->channels[REMOTE_SLOT].remote) {
			l->channels[REMOTE_SLOT] = (struct channel){0};
			remote_refused(l);
		}
		return 0;
	case 3:
		if (n != 8 || id != 1 || l->phase != CHANNEL)
			return protocol_error(__LINE__);
		if (get(p + 4) == 1)
			return 0;
		if (get(p + 4)) /* the channel ids mean nothing in a refusal */
			return -ECONNREFUSED;
		if (get(p + 2) != CID || get(p) < 0x40)
			return protocol_error(__LINE__);
		l->cid = get(p);
		l->phase = CONFIG;
		put(r, l->cid);
		r[4] = 1;
		r[5] = 2;
		put(r + 6, MTU);
		return signal_send(l, 4, 2, r, 8);
	case 4:
		return configure(l, id, p, n);
	case 5:
		if (n < 6 || id != 2 || get(p) != CID || l->phase != CONFIG)
			return protocol_error(__LINE__);
		if (get(p + 4) == 4)
			return 0;
		if (get(p + 4) || get(p + 2))
			return -EPROTONOSUPPORT;
		l->rx_ready = true;
		return 0;
	case 6:
		l->request->peer_closed = true;
		return -ECONNRESET;
	case 8:
		if (n <= 44)
			return signal_send(l, 9, id, p, n);
		break;
	case 10:
		if (n != 2)
			return protocol_error(__LINE__);
		put(r, get(p));
		if (get(p) == 2)
			return signal_send(l, 11, id, r, 8);
		put(r + 2, 1);
		return signal_send(l, 11, id, r, 4);
	}
	return signal_send(l, 1, id, r, 2);
}

static int query_services(struct link *l, const uint8_t *token, unsigned size) {
	int len = bt_sdp_query(l->control_command, token, size);
	if (len < 0)
		return len;
	l->command_size = len;
	if (l->request->mode == BT_PUSH) {
		/* Object Push UUID, ProtocolDescriptorList attribute. */
		l->control_command[8] = 0x11;
		l->control_command[9] = 5;
		l->control_command[16] = 4;
	}
	return 0;
}

/* What may come in while encryption is off: signalling, service queries and a headset's commands. */
static bool harmless(const struct link *l, uint16_t cid) {
	return cid == SIGNAL || cid == sdp_cid(l) || (audio_link(l) && (cid == CID + 1 || cid == CID + 3));
}

static int channel_data(struct link *l, uint16_t cid, const uint8_t *p, size_t n) {
	if (l->paused && !harmless(l, cid))
		return l->pan && cid != CID + FILE_SLOT ? 0 : -EACCES; /* a network copes with a lost packet */
	if (cid == sdp_cid(l) || (l->request->mode != BT_JOIN && cid > CID && cid < CID + SLOTS)) {
		struct channel *c = &l->channels[cid - sdp_cid(l)];
		if (!c->rx || !c->tx)
			return protocol_error(__LINE__);
		if (cid == CID + 3) {
			if (!l->request->encrypted || l->remote_head - l->remote_tail == 4)
				return 0;
			unsigned slot = l->remote_head % 4;
			avrcp_room(c->mtu);
			int len = is_speaker(l) ? remote_command(p, n, l->remote_reply[slot])
			                        : avrcp_command(p, n, l->remote_reply[slot]);
			if (len) {
				const uint8_t *said = l->remote_reply[slot];
				if (len > 7 && (said[3] == 8 || said[3] == 10))
					refused(l, "AVRCP command", said[len > 9 ? 9 : 6], said[3]);
				l->remote_size[slot] = len;
				l->remote_head++;
			}
			return 0;
		}
		if (cid == CID + FILE_SLOT) {
			if (!l->rf)
				l->rf = rfcomm_open(false, false);
			return l->rf ? rfcomm_receive(l->rf, p, n) : -ENOMEM;
		}
		if (l->request->mode == BT_PUSH && cid == CID + 2) {
			if (!l->rf)
				return protocol_error(__LINE__);
			int rc = rfcomm_receive(l->rf, p, n);
			if (!rc) {
				int progress = rfcomm_progress(l->rf);
				l->request->served = progress == 100;
				if (!l->request->served)
					bt_push_progress(progress);
				l->deadline = tick() + 90000;
			}
			return rc;
		}
		if ((l->request->mode == BT_PROFILES || l->request->mode == BT_PUSH) && cid != sdp_cid(l)) {
			if (cid != CID + 1 || l->push_channel || n < 8 || p[0] != 7 || p[1] || p[2] != 1 ||
			    ((unsigned)p[3] << 8 | p[4]) != n - 5)
				return protocol_error(__LINE__);
			unsigned count = (unsigned)p[5] << 8 | p[6];
			if (!count || count > n - 8 || p[7 + count] != n - 8 - count ||
			    count > sizeof(l->sdp) - l->attributes)
				return protocol_error(__LINE__);
			memcpy(l->sdp + l->attributes, p + 7, count);
			l->attributes += count;
			if (p[7 + count])
				return query_services(l, p + 8 + count, p[7 + count]);
			if (l->request->mode == BT_PUSH) {
				int channel = bt_sdp_push_channel(l->sdp, l->attributes);
				if (channel < 0)
					return channel;
				l->push_channel = channel;
				return open_service(l, 2);
			}
			int mask = bt_sdp_profiles(l->sdp, l->attributes);
			if (mask < 0)
				return mask;
			l->request->profiles = mask;
			l->request->served = true;
			return 0;
		}
		if (cid != sdp_cid(l))
			l->request->served = true;
		if (cid == sdp_cid(l)) {
			if (l->reply)
				return -EBUSY;
			int len = bt_sdp(p, n, l->sdp, c->mtu, l->request->push_only ? BT_RECEIVE : l->request->mode);
			if (len < 0)
				return len;
			note_sdp(l, p, n, l->sdp, len);
			l->reply = len;
			return 0;
		}
		if (audio_link(l)) {
			if (l->request->mode == BT_SPEAKER && cid == CID + 2) {
				if (l->phase != ONLINE || !l->request->encrypted)
					return -EACCES;
				speaker_packet(p, n);
				if (speaker_streaming())
					stream_started(l);
				else
					stream_ended(l);
				return 0;
			}
			if (cid != CID + 1 || n < 2)
				return protocol_error(__LINE__);
			bool negotiating = l->request->mode == BT_HEADPHONES && l->phase == CHANNEL;
			if ((negotiating || l->client.expected) && (p[0] & 3)) {
				if (l->command_size)
					return protocol_error(__LINE__);
				int len = avdtp_response(&l->client, p, n, l->control_command);
				l->request->codecs = l->client.supported;
				if (len < 0)
					return len;
				l->command_size = len;
				if (len || !negotiating)
					return 0;
				if (!l->channels[2].remote)
					return open_service(l, 2);
				l->phase = ONLINE;
				return 0;
			}
			/* A sink can discover our endpoints while our own transaction
			 * is outstanding. Only allow queries until setup completes. */
			bool query = p[1] == 1 || p[1] == 2 || p[1] == 12;
			if (l->control_size)
				return protocol_error(__LINE__);
			if (l->phase != ONLINE && !(negotiating && query)) {
				l->control_size = avdtp_refuse(p, l->control_reply);
				refused(l, "AVDTP command", p[1], 0);
				return 0;
			}
			bool media = l->channels[2].tx && l->channels[2].rx;
			int len = l->request->mode == BT_SPEAKER ?
			          speaker_command(p, n, l->control_reply, media) :
			          avdtp_command(p, n, l->control_reply, media);
			if (len < 0)
				return len;
			if (l->request->mode == BT_SPEAKER && len == 2) {
				if (speaker_streaming()) {
					l->request->served = true;
					stream_started(l);
				} else {
					stream_ended(l);
				}
			}
			if (p[1] == 3 && len == 2)
				l->client.remote = p[3];
			if (len > 1 && (l->control_reply[0] & 3) != 2)
				refused(l, "AVDTP command", p[1], l->control_reply[len - 1]);
			l->control_size = len;
			return 0;
		}
		if (l->request->mode == BT_GAMEPAD) {
			if (!n || l->phase != ONLINE)
				return protocol_error(__LINE__);
			if (cid == CID + 2)
				return 0;
			if (*p == 0x15) {
				l->request->peer_closed = true;
				return -ECONNRESET;
			}
			l->control_size = 1;
			l->control_reply[0] = 3; /* unsupported request */
			if ((*p & 0xf3) == 0x41) {
				l->control_size = 4;
				l->control_reply[0] = 0xa1;
				bt_pad_current(l->control_reply + 1);
			} else if (*p == 0x71 || *p == 0x90) {
				l->control_reply[0] = 0;
			}
			return 0;
		}
		if (l->request->mode >= BT_LOCAL) {
			if (!l->pan) {
				if (l->phase != ONLINE)
					return -EACCES;
				int rc = bt_pan_host(l->request->local, l->request->remote,
				                     c->mtu, l->request->mode == BT_REVERSE);
				if (rc)
					return rc;
				l->pan = true;
				l->cid = c->remote;
				l->phase = NETWORK;
				l->deadline = tick() + 15000;
			}
			return bt_pan_receive(p, n);
		}
		if (l->phase != ONLINE)
			return -EACCES;
		if (!l->rf)
			l->rf = rfcomm_open(!l->request->push_only, l->request->mode == BT_WRITE);
		return l->rf ? rfcomm_receive(l->rf, p, n) : -ENOMEM;
	}
	if (cid == CID && l->pan)
		return bt_pan_receive(p, n);
	if (cid != SIGNAL)
		return 0;
	while (n) {
		if (n < 4 || !p[1] || get(p + 2) > n - 4)
			return protocol_error(__LINE__);
		size_t bytes = get(p + 2);
		int rc = signal_one(l, p[0], p[1], p + 4, bytes);
		if (rc)
			return rc;
		n -= bytes + 4;
		p += bytes + 4;
	}
	if (l->opening && l->channels[l->opening].rx && l->channels[l->opening].tx) {
		if (l->request->mode == BT_PROFILES || l->request->mode == BT_PUSH) {
			unsigned i = l->opening;
			l->opening = 0;
			if (i == 1)
				return query_services(l, NULL, 0);
			l->deadline = tick() + 90000;
			return rfcomm_push(&l->rf, l->push_channel, l->request->path);
		} else if (l->request->mode != BT_SPEAKER) /* the sender asks */
			l->command_size = l->opening == 1 ? avdtp_discover(&l->client, l->control_command)
			                                  : avdtp_start(&l->client, l->control_command);
		l->opening = 0;
	}
	/* Connected before the first sound: a sender starts the stream only then. */
	if (l->request->mode == BT_SPEAKER && !l->sink_ready && l->channels[2].tx && l->channels[2].rx) {
		l->sink_ready = true;
		l->remote_tries = 0;
		l->remote_at = (tick() + REMOTE_MS) | 1;
		remote_started();
		bt_link_update(BT_CONNECTED, NULL);
	}
	if (!l->pad_ready && l->request->mode == BT_GAMEPAD && l->channels[1].tx &&
	    l->channels[1].rx && l->channels[2].tx && l->channels[2].rx) {
		l->request->served = true;
		l->pad_ready = true;
		bt_link_update(BT_CONNECTED, NULL);
	}
	if (!l->pan && l->rx_ready && l->tx_ready) {
		int rc = bt_pan_start(l->request->local, l->request->remote, l->mtu);
		if (rc)
			return rc;
		l->pan = true;
		l->phase = NETWORK;
		l->deadline = tick() + 35000;
	}
	return 0;
}

/* A continuation has no L2CAP header. Once an ACL fragment is lost, only
 * a new start can identify the channel and establish a packet boundary. */
static bool drop_speaker_packet(struct link *l, const uint8_t *header, size_t n) {
	if (!is_speaker(l) || !l->sink_ready || l->phase != ONLINE || !l->request->encrypted ||
	    (header && get(header + 2) != CID + 2))
		return false;
	if (!l->speaker_loss_said) {
		printf("bluetooth: speaker dropped ACL fragment, bytes=%zu buffered=%zu expected=%zu\n",
		       n, l->got, header ? l->needed : 0);
		l->speaker_loss_said = true;
	}
	l->got = 0;
	return true;
}

static int fragment(struct link *l, uint16_t flags, const uint8_t *p, size_t n) {
	if ((flags & 0xfff) != l->handle)
		return 0;
	traffic(l);
	if ((flags & 0x3000) != 0x1000) {
		if (n < 4 || get(p) > MTU)
			return protocol_error(__LINE__);
		if (l->got && !drop_speaker_packet(l, l->rx, n))
			return protocol_error(__LINE__);
		l->needed = get(p) + 4;
	} else if (!l->got) {
		return drop_speaker_packet(l, NULL, n) ? 0 : protocol_error(__LINE__);
	}
	if (n > l->needed - l->got)
		return drop_speaker_packet(l, l->got ? l->rx : p, n) ? 0 : protocol_error(__LINE__);
	memcpy(l->rx + l->got, p, n);
	l->got += n;
	if (l->got != l->needed)
		return 0;
	l->got = 0;
	return channel_data(l, get(l->rx + 2), l->rx + 4, l->needed - 4);
}

/* Both ends may start it at once after a new key: the one refused asks again. */
#define ENCRYPT_TRIES    4
#define ENCRYPT_AGAIN_MS 700

static int encrypt_link(struct link *l) {
	uint8_t params[] = {0, 0, 1};
	l->encrypt_again = 0;
	l->wait_peer = false;
	l->phase = SECURE;
	put(params, l->handle);
	return send_cmd(ENCRYPT, params, sizeof(params));
}

static bool may_sniff(const struct link *l) {
	/* A game can't wait for the next sniff interval, and six ACL buffers an interval are a tenth
	 * of what a stream needs. */
	return l->phase == ONLINE && l->request->mode != BT_GAMEPAD && !audio_link(l);
}

/* A stream's packets are 9 ms apart. A controller that sleeps between them would have to be woken
 * for each one, so its sleep is off from the first packet until the link has been quiet. */
static int keep_awake(struct link *l) {
	if (l->streaming && tick() - l->traffic_at >= SNIFF_AFTER_MS) {
		if (l->request->mode == BT_SPEAKER)
			speaker_idle();
		stream_ended(l);
	}
	if (!l->request->may_sleep || l->sleep_asked || l->sleep_refused ||
	    l->streaming == l->request->kept_awake)
		return 0;
	l->sleep_asked = true;
	uint8_t on = !l->streaming;
	return send_cmd(SLEEP_MODE, (uint8_t[]){on, on}, 2);
}

static void sleep_answer(struct link *l, uint8_t status) {
	if (!l->sleep_asked) /* the service's own, from the end of the last link */
		return;
	l->sleep_asked = false;
	if (!status) {
		l->request->kept_awake = !l->request->kept_awake;
		return;
	}
	l->sleep_refused = true;
	printf("bluetooth: controller sleep change refused, status=%02x\n", status);
}

static const uint16_t radio_ops[RADIO] = {LINK_QUALITY, RSSI, ROLE, TX_POWER, FAILED_CONTACTS, AFH_MAP};

static int ask_radio(struct link *l, unsigned i) {
	uint8_t p[3] = {0}; /* the transmit power's current level */
	put(p, l->handle);
	return send_cmd(radio_ops[i], p, radio_ops[i] == TX_POWER ? 3 : 2);
}

/* The questions are asked one after the other. P is an answer's value of N bytes. A refusal counts
 * as -1000. */
static bool radio_answer(struct link *l, unsigned op, uint8_t status, const uint8_t *p, size_t n,
        int *rc) {
	unsigned i = 0;
	while (i < RADIO && radio_ops[i] != op)
		i++;
	if (i == RADIO)
		return false;
	int value = -1000;
	if (!status && op == AFH_MAP && n >= 11) {
		value = 0; /* channels in use; 0 while the link hops over all 79 */
		for (unsigned bit = 0; p[0] && bit < 79; bit++)
			value += p[1 + bit / 8] >> bit % 8 & 1;
	} else if (!status && op == FAILED_CONTACTS && n >= 2) {
		value = get(p);
	} else if (!status && op != AFH_MAP && op != FAILED_CONTACTS && n) {
		value = op == RSSI || op == TX_POWER ? (int8_t)p[0] : p[0];
	}
	l->radio[i] = value;
	if (++i < RADIO)
		*rc = ask_radio(l, i);
	else
		printf("bluetooth: radio quality=%d rssi=%d role=%d power=%d failed=%d afh=%d\n",
		       l->radio[0], l->radio[1], l->radio[2], l->radio[3], l->radio[4], l->radio[5]);
	return true;
}

/* The headset's Bluetooth version and features, once for the log. */
static int ask_peer(struct link *l) {
	uint8_t handle[2];
	put(handle, l->handle);
	return send_cmd(l->peer_asked++ ? REMOTE_FEATURES : REMOTE_VERSION, handle, 2);
}

static void log_event(struct link *l, uint8_t code, const uint8_t *p, size_t n) {
	char hex[3 * 16 + 1] = "";
	for (size_t i = 0; i < n && i < 16; i++)
		snprintf(hex + 3 * i, 4, " %02x", p[i]);
	if (l->events_said++ < 32)
		printf("bluetooth: event %02x%s\n", code, hex);
}

/* Keeps the link policy, puts an idle link into sniff mode, so that the controller can sleep between
 * the intervals, and ends a low-power mode, the peer's too, when there is traffic. */
static int save_power(struct link *l) {
	uint8_t p[10];
	if (l->handle == NO_HANDLE || command_pending())
		return 0;
	put(p, l->handle);
	bool active = l->pairing;
#ifdef FW89_SGOLD_FULL
	bool files = l->rf && (l->request->mode == BT_WRITE || l->request->mode == BT_BROWSE);
	active |= files && tick() - l->traffic_at < SNIFF_AFTER_MS;
#endif
	uint8_t policy = active ? POLICY_PAIRING : POLICY_ALL;
	if (l->policy != policy) {
		l->policy = policy;
		put(p + 2, policy);
		return send_cmd(LINK_POLICY, p, 4);
	}
#ifdef FW89_SGOLD_FULL
	/* Incoming ACLs have no Create Connection packet mask. Allow the same
	 * multi-slot packets as outgoing links once RFCOMM is up. */
	if (files && l->phase == ONLINE && !l->packets_requested) {
		l->packets_requested = true;
		put(p + 2, 0xcc18);
		return send_cmd(PACKET_TYPE, p, 4);
	}
#endif
	/* Hold ends by itself. */
	if (l->sniff == SNIFF_ON && l->traffic && l->mode != HOLD && (int32_t)(tick() - l->leave_at) >= 0) {
		l->sniff = SNIFF_LEAVING;
		return send_cmd(l->mode == PARKED ? EXIT_PARK : EXIT_SNIFF, p, 2);
	}
	if (l->sniff == SNIFF_OFF && may_sniff(l) && tick() - l->traffic_at >= SNIFF_AFTER_MS) {
		l->sniff = SNIFF_ASKED;
		put(p + 2, 800); /* 500 ms at most, 250 ms at least */
		put(p + 4, 400);
		put(p + 6, 4);
		put(p + 8, 1);
		return send_cmd(SNIFF, p, sizeof(p));
	}
	if (l->ask_radio) {
		l->ask_radio = false;
		return ask_radio(l, 0);
	}
	if (l->streaming && !l->peer_asked)
		return ask_peer(l);
	return audio_link(l) ? keep_awake(l) : 0;
}

/* The peer asked for something at the same moment: neither is a no. */
static bool collided(uint8_t status) {
	return status == 0x23 || status == 0x2A;
}

/* Every change on a music link, for the reason why a headset ends it. Otherwise one of a link. */
static void mode_said(struct link *l, uint8_t status, unsigned mode, unsigned interval) {
	if (audio_link(l)) {
		if (l->modes_said++ < 32)
			printf("bluetooth: link mode=%u status=%02x interval=%u\n", mode, status, interval);
	} else if (!l->sniff_said && (status || mode)) {
		l->sniff_said = !collided(status);
		printf("bluetooth: sniff status=%02x interval=%u\n", status, interval);
	}
}

/* A low-power mode that wasn't entered or left. Leaving is tried again, and entering after a
 * collision. */
static void mode_refused(struct link *l, uint8_t status) {
	if (l->sniff == SNIFF_LEAVING) {
		l->sniff = SNIFF_ON;
		l->leave_at = tick() + 1000;
	} else if (l->sniff == SNIFF_ASKED && collided(status) && l->sniff_tries < SNIFF_TRIES) {
		l->sniff_tries++;
		l->sniff = SNIFF_OFF;
		l->traffic_at = tick();
	} else if (l->sniff == SNIFF_ASKED) {
		l->sniff = SNIFF_REFUSED;
	}
	mode_said(l, status, l->mode, 0);
}

static void mode_changed(struct link *l, unsigned mode, unsigned interval) {
	l->mode = mode;
	l->leave_at = tick();
	if (mode == ACTIVE) {
		l->sniff = SNIFF_OFF;
		if (!l->streaming)
			l->traffic_at = tick();
	} else {
		l->sniff = SNIFF_ON;
		l->traffic = false;
	}
	mode_said(l, 0, mode, interval);
}

/* The answer to one of save_power()'s commands. Only a link's comfort: it never ends the link. */
static void sniff_answer(struct link *l, unsigned op, uint8_t status) {
	if (status && (op == LINK_POLICY || op == PACKET_TYPE))
		printf("bluetooth: link command %04x refused, status=%02x\n", op, status);
	else if (status)
		mode_refused(l, status);
}

static bool sniff_command(unsigned op) {
	return op == SNIFF || op == EXIT_SNIFF || op == EXIT_PARK || op == LINK_POLICY || op == PACKET_TYPE;
}

static int accept_page(const uint8_t *remote) {
	uint8_t p[7];
	memcpy(p, remote, 6);
	p[6] = 1; /* stay the peripheral */
	return send_cmd(ACCEPT, p, sizeof(p));
}

static int event(struct link *l, uint8_t code, const uint8_t *p, size_t n) {
	int rc = 0;
	struct bt_request *req = l->request;
	uint8_t r[23] = {0};
	if ((code == 14 && n && p[0]) || (code == 15 && n > 1 && p[1]))
		command_waits = false;
	if (l->phase == AUTHORIZE && (code == 6 || code == 8 || code == 24))
		return -EACCES;
	switch (code) {
	case 3: /* Connection Complete, also for a page or an audio channel that was refused */
		if (n == 11 && (l->handle != NO_HANDLE || p[9] != 1 || memcmp(p + 3, req->remote, 6)))
			return 0;
		if (n == 11 && p[0] && l->crossed) {
			l->crossed = false;
			return 0;
		}
		if (n == 11 && p[0] == 0x04)
			return -ETIMEDOUT;
		if (n != 11 || p[0] || memcmp(p + 3, req->remote, 6) || p[9] != 1 ||
		    (l->phase != PAGE && !(l->phase == AUTHORIZE && l->handle == NO_HANDLE)))
			return -ECONNREFUSED;
		l->handle = get(p + 1);
		l->up_at = tick();
		if (l->phase == AUTHORIZE)
			return 0;
		l->phase = AUTHENTICATE;
		l->deadline = tick() + 60000;
		if (req->unsolicited) {
			l->phase = AUTHORIZE;
			l->deadline = tick() + 45000;
			bt_prompt_start();
			return 0;
		}
		if (l->deferred_auth && req->bonded)
			return encrypt_link(l);
		if (req->incoming || req->paged) {
			/* A host paging a pre-authorized device can initiate pairing
			 * itself. Let it start first to avoid competing PIN exchanges. */
			l->wait_peer = true;
			l->deadline = tick() + 1200;
			return 0;
		}
		put(r, l->handle);
		return send_cmd(AUTH, r, 2);
	case 4:
		if (n != 10)
			return protocol_error(__LINE__);
		memcpy(r, p, 6);
		if (l->phase == PAGE && !l->closing && !req->incoming && !req->paged && p[9] == 1 &&
		    !memcmp(p, req->remote, 6)) {
			l->crossed = req->paged = true;
			return accept_page(p);
		}
		if (bt_defer_page(p))
			return 0;
		r[6] = 0x0f;
		return send_cmd(REJECT, r, 7);
	case 5:
		if (n == 4 && get(p + 1) == l->handle) {
			printf("bluetooth: disconnect status=%02x reason=%02x local=%u phase=%u credits=%u mode=%u\n",
			       p[0], p[3], (unsigned)l->closing, (unsigned)l->phase, (unsigned)l->credits, l->mode);
			/* Remote user, low resources or power off. Keep retrying radio timeouts. */
			if (!l->closing && !p[0] && p[3] >= 0x13 && p[3] <= 0x15)
				l->request->peer_closed = true;
			link_summary(l);
			l->handle = NO_HANDLE;
			l->active = false;
			return -ECONNRESET;
		}
		break;
	case 6: /* Authentication Complete */
		if (n == 3 && p[0])
			printf("bluetooth: authentication status %02x\n", p[0]);
		if (n != 3 || p[0] || get(p + 1) != l->handle || l->phase == PAGE)
			return -EACCES;
		/* The peer may authenticate again when accepting a profile. Leave
		 * encryption and channel setup in progress on the same link. */
		if (l->phase != AUTHENTICATE)
			break;
		return encrypt_link(l);
	case 7: /* Remote Name Request Complete */
		if (l->naming && n >= 7 && !memcmp(p + 1, req->remote, 6)) {
			l->naming = false;
			if (!p[0])
				bt_name_received(p + 7, n - 7);
		}
		break;
	case 8: /* Encryption Change */
		if (n != 4 || get(p + 1) != l->handle)
			return -EACCES;
		if (p[0] || !p[3]) {
			if (!req->encrypted) {
				printf("bluetooth: encryption refused, status=%02x on=%u phase=%u try=%u\n", p[0], p[3],
				       (unsigned)l->phase, l->encrypt_tries);
				/* Not for a peer that has it off, or for a key that is wrong or gone. */
				if (l->phase != SECURE || !p[0] || p[0] == 0x05 || p[0] == 0x06 ||
				    ++l->encrypt_tries >= ENCRYPT_TRIES)
					return -EACCES;
				l->encrypt_again = (tick() + ENCRYPT_AGAIN_MS) | 1;
				return 0;
			}
			if (!l->paused) {
				printf("bluetooth: encryption off, status=%02x\n", p[0]);
				l->paused = true;
				l->encrypt_by = tick() + ENCRYPT_MS;
			}
			return 0;
		}
		if (l->paused) {
			l->paused = false;
			printf("bluetooth: encryption back after %lu ms\n",
			       (unsigned long)(tick() + ENCRYPT_MS - l->encrypt_by));
		}
		/* When the peer requested authentication it may also initiate
		 * encryption without a local Authentication Complete event. */
		if (l->phase != SECURE && !(l->phase == AUTHENTICATE && l->deferred_auth &&
		                           (req->incoming || req->paged) && req->bonded))
			break;
		/* An adapter can answer inquiry with its factory name before the host
		 * sets its own. Refresh the cached name on the authenticated link. */
		if (bt_name_missing() || req->mode == BT_BROWSE || req->mode == BT_WRITE) {
			memcpy(r, req->remote, 6);
			r[6] = 1;
			l->naming = !send_cmd(REMOTE_NAME, r, 10);
			l->name_deadline = tick() + 1500;
			memset(r, 0, sizeof(r));
		}
		req->encrypted = true;
		l->encrypt_again = 0;
		/* From here on as if the sender had called. */
		bool call = req->calling && !req->incoming && !req->paged;
		req->incoming |= req->calling;
		if (req->incoming || req->mode == BT_PAIR_ONLY) {
			l->phase = ONLINE;
			bt_link_update(req->mode <= BT_WRITE ? BT_CONNECTED : BT_CONFIGURING, NULL);
			if (call)
				return open_service(l, 1);
			for (unsigned i = 1; i < 4; i++) {
				uint8_t id = l->channels[i].pending_id;
				if (id) {
					int rc = accept_channel(l, i, id);
					if (rc)
						return rc;
				}
			}
			break;
		}
		bt_link_update(BT_CONFIGURING, NULL);
		l->phase = CHANNEL;
		l->deadline = tick() + 15000;
		if (req->mode == BT_HEADPHONES || req->mode == BT_PROFILES || req->mode == BT_PUSH)
			return open_service(l, 1);
		put(r, BNEP);
		put(r + 2, CID);
		return signal_send(l, 2, 1, r, 4);
	case 12: /* Read Remote Version Complete */
		log_event(l, code, p, n);
		return l->peer_asked == 1 ? ask_peer(l) : 0;
	case 14:
		if (n >= 4 && get(p + 1) == SLEEP_MODE) {
			sleep_answer(l, p[3]);
			break;
		}
		if (n >= 4 && radio_answer(l, get(p + 1), p[3], p + 6, n > 6 ? n - 6 : 0, &rc))
			return rc;
		if (n >= 4 && sniff_command(get(p + 1))) {
			sniff_answer(l, get(p + 1), p[3]);
			break;
		}
		if (n >= 4 && get(p + 1) == REMOTE_NAME) {
			l->naming = false;
			break;
		}
		if (n >= 4 && p[3] && get(p + 1) != REJECT)
			return -EIO;
		if (n == 10 && get(p + 1) == KEY_REPLY && l->phase == AUTHENTICATE &&
		    l->deferred_auth && req->bonded && !memcmp(p + 4, req->remote, 6))
			return encrypt_link(l);
		break;
	case 15:
		if (n >= 4 && get(p + 2) == SLEEP_MODE) {
			if (p[0])
				sleep_answer(l, p[0]);
			break;
		}
		if (n >= 4 && p[0] && radio_answer(l, get(p + 2), p[0], NULL, 0, &rc))
			return rc;
		if (n >= 4 && sniff_command(get(p + 2))) {
			sniff_answer(l, get(p + 2), p[0]);
			break;
		}
		if (n >= 4 && get(p + 2) == REMOTE_NAME) {
			if (p[0])
				l->naming = false;
			break;
		}
		if (n >= 4 && (get(p + 2) == REMOTE_VERSION || get(p + 2) == REMOTE_FEATURES))
			break;
		if (n >= 4 && p[0] && get(p + 2) == ACCEPT && l->crossed) {
			l->crossed = false;
			break;
		}
		if (n >= 4 && p[0] && get(p + 2) != REJECT)
			return -EIO;
		break;
	case 19:
		if (!n || n != 1u + 4u * p[0])
			return protocol_error(__LINE__);
		for (unsigned i = 1; i < n; i += 4) {
			if (get(p + i) == l->handle && get(p + i + 2)) {
				if (!l->credits)
					avdtp_starved(spent(&l->starved_us, &l->longest_starved, l->starved_at));
				l->credits += get(p + i + 2);
				if (l->credits)
					l->credit_warning = 0;
				if (l->credits >= acl_packets(l)) {
					l->credits = acl_packets(l);
					if (l->streaming)
						l->empty_at = micros();
				}
			}
		}
		break;
	case 20: /* Mode Change, also when the peer asked for it */
		if (n != 6 || get(p + 1) != l->handle)
			break;
		if (p[0])
			mode_refused(l, p[0]);
		else
			mode_changed(l, p[3], get(p + 4));
		break;
	case 18: /* Role Change: a headset can take the link over or leave it to the phone */
		if (n == 8 && l->modes_said++ < 32)
			printf("bluetooth: role status=%02x phone=%s\n", p[0], p[7] ? "peripheral" : "central");
		break;
	case 24: /* Link Key Notification */
		if (n != 23 || memcmp(p, req->remote, 6))
			return -EACCES;
		memcpy(req->key, p + 6, 16);
		req->bonded = true;
		l->pairing = false;
		/* Authentication Complete answers a local AUTH command. On a
		 * peer-initiated exchange, request encryption once we have the key. */
		if (l->phase == AUTHENTICATE && l->deferred_auth)
			return encrypt_link(l);
		break;
	case 22: /* PIN Code Request */
	case 23: /* Link Key Request */
		if (n != 6 || memcmp(p, req->remote, 6))
			return -EACCES;
		/* Legacy bonding may ask for the key before Connection Complete.
		 * Authorize the address first and wait for a handle to encrypt. */
		if (l->phase == PAGE) {
			l->deferred_auth = code;
			l->deadline = tick() + 60000;
			if (req->unsolicited) {
				l->phase = AUTHORIZE;
				l->deadline = tick() + 45000;
				bt_prompt_start();
			}
		}
		if (l->phase == AUTHORIZE) {
			l->deferred_auth = code;
			return 0;
		}
		if (l->wait_peer) {
			l->deferred_auth = code;
			l->wait_peer = false;
			l->deadline = tick() + 60000;
		}
		/* Reauthentication may request the saved key again. Never pair
		 * with a PIN or fall back to pairing on an established link. */
		if (l->phase != AUTHENTICATE && l->phase != PAGE && (code != 23 || !req->bonded)) {
			printf("bluetooth: %s request in phase %u\n", code == 23 ? "key" : "PIN", (unsigned)l->phase);
			return -EACCES;
		}
		if (code == 23) {
			if (!req->bonded)
				return send_cmd(KEY_NEG, p, 6);
			memcpy(r, p, 6);
			memcpy(r + 6, req->key, 16);
			int result = send_cmd(KEY_REPLY, r, 22);
			erase_pin(r, sizeof(r));
			return result;
		}
		/* Looking up a saved key is part of connecting. Only a PIN
		 * request for a new bond starts a pairing exchange. */
		if (!req->bonded) {
			l->pairing = true;
			bt_link_update(BT_PAIRING, NULL);
		}
		if (!req->bonded && !req->pin[0]) {
			/* Ask only when the controller needs a PIN. Keep the pending
			 * channel and the selected service while the user types. */
			l->deferred_auth = code;
			l->phase = AUTHORIZE;
			l->deadline = tick() + 45000;
			bt_pin_start();
			return 0;
		}
		memcpy(r, p, 6);
		r[6] = strlen(req->pin);
		if (!r[6]) {
			send_cmd(PIN_NEG, p, 6);
			return -EACCES;
		}
		memcpy(r + 7, req->pin, r[6]);
		erase_pin(req->pin, sizeof(req->pin));
		int rc = send_cmd(PIN, r, sizeof(r));
		erase_pin(r, sizeof(r));
		return rc;
	default:
		log_event(l, code, p, n);
		break;
	}
	return 0;
}

static int authorize(struct link *l) {
	l->phase = l->handle == NO_HANDLE ? PAGE : AUTHENTICATE;
	l->deadline = tick() + 60000;
	if (l->deferred_id) {
		int rc = incoming(l, 2, l->deferred_id, l->deferred_channel, 4);
		l->deferred_id = 0;
		if (rc)
			return rc;
	}
	if (l->deferred_auth)
		return event(l, l->deferred_auth, l->request->remote, 6);
	uint8_t handle[2];
	put(handle, l->handle);
	return send_cmd(AUTH, handle, 2);
}

/* Read a whole H4 frame once a type byte is available. */
static int read_frame(struct link *l) {
	uint8_t frame[ACL_SIZE + 5];
	int rc = platform_bt_read(frame, 1);
	if (rc <= 0)
		return rc;
	if (frame[0] != 2 && frame[0] != 4)
		return protocol_error(__LINE__);
	unsigned hdr = frame[0] == 2 ? 5 : 3;
	unsigned total = hdr, at = 1;
	uint32_t deadline = tick() + 500;
	while (at < total) {
		/* The rest at once: taking what there is means polling for as long as the frame takes. */
		(is_speaker(l) && speaker_streaming() ? platform_bt_wait_sound : platform_bt_wait)(total - at, 20);
		rc = platform_bt_read(frame + at, total - at);
		if (rc < 0)
			return rc;
		if (!rc) {
			if ((int32_t)(tick() - deadline) >= 0)
				return -ETIMEDOUT;
			continue;
		}
		at += rc;
		if (at == hdr) {
			total += hdr == 5 ? get(frame + 3) : frame[2];
			if (total > sizeof(frame))
				return -EMSGSIZE;
		}
	}
	if (l->closing) {
		if (hdr == 3 && frame[1] == 22 && frame[2] == 6 &&
		    !memcmp(frame + 3, l->request->remote, 6))
			send_cmd(PIN_NEG, l->request->remote, 6);
		if (hdr == 3 && frame[1] == 5 && frame[2] == 4 && get(frame + 4) == l->handle)
			l->active = false;
		if (hdr == 3 && frame[1] == 3 && frame[2] == 11 &&
		    !memcmp(frame + 6, l->request->remote, 6)) {
			/* A peer can finish paging just as we cancel it. */
			if (frame[3]) {
				l->active = false;
			} else {
				l->handle = get(frame + 4);
				l->up_at = tick();
				uint8_t disc[] = {frame[4], frame[5], 0x13};
				send_cmd(DISCONNECT, disc, sizeof(disc));
			}
		}
		return 1;
	}
	rc = hdr == 5 ? fragment(l, get(frame + 1), frame + hdr, total - hdr)
	              : event(l, frame[1], frame + hdr, total - hdr);
	return rc ? rc : 1;
}

/* The peer of a new bond may still search for the phone's services, or start to. */
static bool lingers(const struct link *l) {
	return l->linger_end && (int32_t)(tick() - l->linger_end) < 0 &&
	       (l->channels[0].remote || l->reply || (int32_t)(tick() - l->linger_at) < 0);
}

static void until(unsigned *wait, uint32_t deadline) {
	int32_t left = (int32_t)(deadline - tick());
	if (left < (int32_t)*wait)
		*wait = left > 1 ? left : 1;
}

/* A link in a low-power mode with nothing on its way: all a BlueMoon asks for before it sleeps. */
static bool at_rest(const struct link *l) {
	return l->sniff == SNIFF_ON && l->mode != ACTIVE && !l->traffic && !l->streaming && !command_pending() &&
	       l->credits == acl_packets(l);
}

/* How long the link may wait for the controller. Requests, packets to send and audio end the wait
 * with platform_bt_kick(). */
static unsigned link_wait(const struct link *l) {
	/* The encoder can hold back a packet although it took samples. */
	unsigned wait = avdtp_wait();
	/* Without credits or encryption the controller's next event ends the wait. */
	if (wait <= 1 && l->credits && !l->paused)
		return 1;
	if (wait <= 1 || wait > WAIT_MS)
		wait = WAIT_MS;
	if (l->phase != ONLINE)
		until(&wait, l->deadline);
	if (l->remote_at && !l->opening)
		until(&wait, l->remote_at);
	if (is_speaker(l)) {
		unsigned remote = remote_wait();
		if (remote < wait)
			wait = remote;
	}
	if (l->linger_end)
		until(&wait, l->channels[0].remote ? l->linger_end : l->linger_at);
	if (l->paused)
		until(&wait, l->encrypt_by);
	if (l->encrypt_again)
		until(&wait, l->encrypt_again);
	if (l->naming)
		until(&wait, l->name_deadline);
	if (l->credit_warning)
		until(&wait, l->credit_warning);
	if (l->streaming || (l->sniff == SNIFF_OFF && may_sniff(l)))
		until(&wait, l->traffic_at + SNIFF_AFTER_MS);
	return wait;
}

int bt_link_run(struct bt_request *req) {
	if (bt_link_cancelled())
		return 0;
	struct link *l = calloc(1, sizeof(*l));
	if (!l)
		return -ENOMEM;
	l->request = req;
	l->client.preferred = req->preferred;
	req->codecs = 0;
	l->handle = NO_HANDLE;
	l->credits = acl_packets(l);
	l->deadline = tick() + 15000;
	l->traffic_at = tick();
	command_waits = false;
	uint8_t create[13] = {0};
	memcpy(create, req->remote, 6);
	put(create + 6, 0xcc18);
	create[8] = req->clock ? req->repetition : 1;
	put(create + 10, req->clock);
	create[12] = 1;
	int rc;
	if (req->incoming || req->paged) {
		rc = accept_page(req->remote);
	} else {
		rc = send_cmd(CREATE, create, sizeof(create));
	}
	l->active = !rc;
	while (!rc && !bt_link_cancelled()) {
		int received = read_frame(l);
		if (received < 0) {
			/* The key exchange already succeeded. A desktop may close
			 * this ACL before its optional name reply arrives. */
			if (received == -ECONNRESET && ((req->mode == BT_PAIR_ONLY && req->encrypted) ||
			                                       (l->linger_end && req->served)))
				break;
			rc = received;
			break;
		}
		if (req->mode == BT_PAIR_ONLY && req->encrypted &&
		    (!l->naming || (int32_t)(tick() - l->name_deadline) >= 0)) {
			if (!bt_begin_probe())
				break;
			l->phase = CHANNEL;
			l->deadline = tick() + 5000;
			l->linger_at = tick() + LINGER_MS;
			l->linger_end = (tick() + LINGER_MAX_MS) | 1;
			rc = open_service(l, 1);
			continue;
		}
		if ((req->mode == BT_PROFILES || req->mode == BT_PUSH) && req->served) {
			if (!lingers(l))
				break;
			l->phase = ONLINE;
		}
		if (l->paused && (int32_t)(tick() - l->encrypt_by) >= 0) {
			puts("bluetooth: the link stays without encryption");
			rc = -EACCES;
			break;
		}
		if (l->phase != ONLINE && (int32_t)(tick() - l->deadline) >= 0) {
			if (l->phase == AUTHENTICATE && l->wait_peer) {
				l->wait_peer = false;
				rc = authorize(l);
				continue;
			}
			rc = l->phase == NETWORK ? -EADDRNOTAVAIL : -ETIMEDOUT;
			break;
		}
		if (l->encrypt_again && (int32_t)(tick() - l->encrypt_again) >= 0) {
			rc = encrypt_link(l);
			if (rc)
				break;
		}
		if (l->phase == AUTHORIZE && bt_prompt_take()) {
			rc = authorize(l);
			if (rc)
				break;
		}
		if (l->phase == NETWORK) {
			char ip[16];
			rc = bt_pan_ipv4(ip);
			if (rc < 0)
				break;
			if (rc > 0) {
				char peer[16], gateway[16];
				bt_pan_addresses(peer, gateway);
				bt_network_info(peer, gateway);
				bt_link_update(BT_CONNECTED, ip);
				l->phase = ONLINE;
			}
		}
		rc = open_remote(l);
		if (rc)
			break;
		/* Keep the H4 pipe full while the controller grants credits. */
		unsigned before;
		do {
			before = l->credits;
			rc = transmit(l);
		} while (!rc && l->credits && l->credits < before);
		if (!rc)
			rc = save_power(l);
#ifdef FW89_DIAGNOSTICS
		if (l->pan)
			bt_pan_trace(l->credits);
#endif
		if (!rc && !received) {
			uint32_t start = micros();

			if (at_rest(l))
				platform_bt_wait_idle(1, link_wait(l));
			else
				platform_bt_wait(1, link_wait(l));
			l->idle_us += micros() - start;
		}
	}
	if (rc == -ETIMEDOUT && l->phase == PAGE)
		puts("bluetooth: the device did not answer");
	else if (rc)
		printf("bluetooth: link phase %u mode %d error %d\n", (unsigned)l->phase,
		        (int)l->request->mode, rc);
	if (l->pan)
		bt_pan_stop();
	if (l->active) {
		l->closing = true;
		if (l->handle != NO_HANDLE) {
			uint8_t disc[] = {0, 0, 0x13};
			put(disc, l->handle);
			send_cmd(DISCONNECT, disc, sizeof(disc));
		} else if (l->phase == AUTHORIZE && l->deferred_auth) {
			send_cmd(l->deferred_auth == 23 ? KEY_NEG : PIN_NEG, req->remote, 6);
		} else if (!req->incoming) {
			send_cmd(CANCEL, req->remote, 6);
		}
		uint32_t deadline = tick() + 500;
		while (l->active && (int32_t)(tick() - deadline) < 0) {
			int n = read_frame(l);
			if (n < 0)
				break;
			if (!n)
				delay();
		}
	}
	stream_ended(l);
	req->kept_awake |= l->sleep_asked; /* the service turns the sleep on again */
	rfcomm_close(l->rf);
	avrcp_closed();
	avdtp_reset();
	speaker_reset();
	remote_ended();
	free(l);
	return rc;
}
