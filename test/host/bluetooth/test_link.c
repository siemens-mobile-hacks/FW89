/* SPDX-License-Identifier: MIT */
/* A peer that uses one service and sends a file beside it, against link.c's own channels. */
#include "link.c"

#include <storaged/storaged.h>

void storaged_files_changed(void) {}
void storaged_get(struct storaged_card *card) {
	*card = (struct storaged_card){.state = STORAGED_MOUNTED};
}

#include "inbox.h"
#include "sbc_encoder.h"
#include <assert.h>
#include <math.h>
#include <sbc.h>
#include <bluetooth/audio.h>
#include <obex/packet.h>
#include <sys/stat.h>
#include <unistd.h>

time_t rtc_local(time_t utc);
time_t rtc_local(time_t utc) {
	return utc;
}

bool dsp_sbc_analyze(const int16_t *pcm, const int16_t *history, int16_t *bands, unsigned *cookie) {
	(void)pcm, (void)history, (void)bands, (void)cookie;
	return false;
}
static uint8_t last[64];
static unsigned written, status_label, track_label, position_label; /* of the phone's questions */
static uint8_t questions[0x50]
                        [sizeof(last) - 9]; /* the last one of each kind that no test has taken */
int platform_bt_write(const uint8_t *data, size_t size) {
	written++;
	memcpy(last, data, size < sizeof(last) ? size : sizeof(last));
	if (size > 22 && get(last + 7) == 0x53 && !(last[9] & 15) && last[18] == 0x31)
		*(last[22] == 1         ? &status_label
		        : last[22] == 2 ? &track_label
		                        : &position_label) = last[9] >> 4;
	if (size > 18 && get(last + 7) == 0x53 && !(last[9] & 15) && last[14] == 0 && last[18] < 0x50)
		memcpy(questions[last[18]], last + 9, sizeof(questions[0]));
	return 0;
}
int platform_bt_write_polled(const uint8_t *data, size_t size) { return platform_bt_write(data, size); }
int platform_bt_read(uint8_t *data, size_t size) { (void)data, (void)size; return 0; }
void platform_bt_wait(size_t count, unsigned ms) { (void)count, (void)ms; }
void platform_bt_wait_idle(size_t count, unsigned ms) { (void)count, (void)ms; }
void platform_bt_wait_sound(size_t count, unsigned ms) { (void)count, (void)ms; }
static uint64_t clock_us;
uint64_t cpu_time_us(void) {
	if (clock_us)
		return clock_us;
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000u + t.tv_nsec / 1000u;
}
void platform_bt_kick(void) {}
void bt_prompt_start(void) {}
bool bt_prompt_take(void) { return false; }
bool bt_link_cancelled(void) { return false; }
bool bt_name_missing(void) { return false; }
bool bt_begin_probe(void) { return false; }
bool bt_defer_page(const uint8_t *addr) { (void)addr; return false; }
void bt_name_received(const uint8_t *name, size_t len) { (void)name, (void)len; }
void bt_link_update(enum bt_link link, const char *ip) { (void)link, (void)ip; }
bool bt_pad_next(uint8_t report[3]) { (void)report; return false; }
void bt_pad_current(uint8_t report[3]) { memset(report, 0, 3); }
void bt_push_progress(int progress) { (void)progress; }
void bt_pin_start(void) {}
void bt_network_info(const char *peer, const char *gateway) { (void)peer, (void)gateway; }
void bt_inbox_start(const char *name, uint32_t length) { (void)name, (void)length; }
void bt_inbox_got(uint32_t got) { (void)got; }
void bt_inbox_end(const char *path, int why) { (void)path, (void)why; }
bool bt_inbox_cancelled(void) { return false; }
int bt_pan_start(const uint8_t a[6], const uint8_t b[6], uint16_t mtu) { (void)a, (void)b, (void)mtu; return 0; }
int bt_pan_host(const uint8_t a[6], const uint8_t b[6], uint16_t mtu, int reverse) {
	(void)a, (void)b, (void)mtu, (void)reverse;
	return 0;
}
int bt_pan_next(uint8_t *out, size_t n) { (void)out, (void)n; return 0; }
void bt_pan_addresses(char peer[16], char gateway[16]) { peer[0] = gateway[0] = 0; }
int bt_pan_ipv4(char ip[16]) { ip[0] = 0; return 0; }
void bt_pan_stop(void) {}
static unsigned pan_received;
int bt_pan_receive(const uint8_t *sdu, size_t len) { (void)sdu, (void)len; pan_received++; return 0; }

static struct bt_request request;

static void flush(struct link *l) {
	for (int i = 0; i < 20; i++) {
		l->credits = CREDITS;
		assert(!transmit(l));
	}
}

static int signalling(struct link *l, uint8_t code, uint8_t id, const uint8_t *p, size_t n) {
	uint8_t frame[32] = {code, id, n};
	memcpy(frame + 4, p, n);
	return channel_data(l, SIGNAL, frame, n + 4);
}

/* The Connect Response's result: 0 when the channel is open. */
static unsigned request_channel(struct link *l, unsigned psm, unsigned remote) {
	uint8_t p[4];
	put(p, psm);
	put(p + 2, remote);
	assert(!signalling(l, 2, 40, p, sizeof(p)));
	return get(l->signals[l->tail % 8].payload + 8);
}

static void open_channel(struct link *l, unsigned psm, unsigned remote, unsigned slot) {
	uint8_t p[6] = {0};
	assert(!request_channel(l, psm, remote) && l->channels[slot].remote == remote);
	put(p, CID + slot);
	assert(!signalling(l, 4, 41, p, 4));
	assert(!signalling(l, 5, 10 + slot, p, 6));
	flush(l);
}

static void close_channel(struct link *l, unsigned remote, unsigned slot) {
	uint8_t p[4];
	put(p, CID + slot);
	put(p + 2, remote);
	assert(!signalling(l, 6, 42, p, sizeof(p)));
}

static void rf(struct link *l, unsigned slot, uint8_t addr, uint8_t type, const uint8_t *data, unsigned n) {
	uint8_t frame[128] = {addr, type, n * 2 + 1}, crc = 0xff;
	assert(n < 120);
	if (n)
		memcpy(frame + 3, data, n);
	for (int i = 0; i < (type == 0xef ? 2 : 3); i++) {
		crc ^= frame[i];
		for (int j = 0; j < 8; j++)
			crc = (crc >> 1) ^ (crc & 1 ? 0xe0 : 0);
	}
	frame[3 + n] = ~crc;
	assert(!channel_data(l, CID + slot, frame, n + 4));
	flush(l);
}

static void put_part(struct link *l, unsigned slot, bool final, const char *name, const char *data) {
	uint8_t in[110], utf16[32];
	struct obex_builder o;
	obex_build_start(&o, in, sizeof(in), OBEX_OP_PUT | (final ? OBEX_FINAL : 0));
	if (name) {
		int n = obex_utf8_to_utf16(name, utf16, sizeof(utf16) - 2);
		utf16[n] = utf16[n + 1] = 0;
		obex_build_hdr(&o, OBEX_HDR_NAME, utf16, n + 2);
	}
	obex_build_hdr(&o, final ? OBEX_HDR_END_BODY : OBEX_HDR_BODY, data, strlen(data));
	rf(l, slot, INBOX_CHANNEL << 3 | 3, 0xef, in, obex_build_end(&o));
}

static struct link *online(unsigned mode) {
	struct link *l = calloc(1, sizeof(*l));
	assert(l);
	request = (struct bt_request){.mode = mode, .incoming = true, .encrypted = true, .bonded = true};
	l->request = &request;
	l->handle = 1;
	l->phase = ONLINE;
	command_waits = false;
	return l;
}

static void start_file(struct link *l, unsigned slot) {
	const uint8_t connect[] = {OBEX_OP_CONNECT, 0, 7, 0x10, 0, 0x20, 0};
	rf(l, slot, 3, 0x3f, NULL, 0);
	rf(l, slot, INBOX_CHANNEL << 3 | 3, 0x3f, NULL, 0);
	rf(l, slot, INBOX_CHANNEL << 3 | 3, 0xef, connect, sizeof(connect));
	put_part(l, slot, false, "a.txt", "abc");
}

static void finish_file(struct link *l, unsigned slot) {
	char got[8] = {0};
	put_part(l, slot, true, NULL, "def");
	FILE *f = fopen("link-card/Bluetooth/a.txt", "rb");
	assert(f && fread(got, 1, 7, f) == 6 && !strcmp(got, "abcdef") && !fclose(f));
	assert(!unlink("link-card/Bluetooth/a.txt"));
}

static const uint8_t other[6] = {9, 9, 9, 9, 9, 9};

static int completed(struct link *l, uint8_t status, const uint8_t *addr, uint8_t type) {
	uint8_t p[11] = {status, 1, 0, [9] = type};
	memcpy(p + 3, addr, 6);
	return event(l, 3, p, sizeof(p));
}

static int requested(struct link *l, const uint8_t *addr, uint8_t type) {
	uint8_t p[10] = {[9] = type};
	memcpy(p, addr, 6);
	return event(l, 4, p, sizeof(p));
}

static struct link *paging(bool incoming) {
	struct link *l = online(BT_HEADPHONES);
	request.incoming = incoming;
	memcpy(request.remote, (uint8_t[]){1, 2, 3, 4, 5, 6}, 6);
	l->handle = NO_HANDLE;
	l->phase = PAGE;
	return l;
}

/* Only a Connection Complete of the link's own may end it. */
static void test_completions(void) {
	struct link *l = online(BT_AUDIO);
	memcpy(request.remote, (uint8_t[]){1, 2, 3, 4, 5, 6}, 6);
	assert(!requested(l, other, 1) && last[1] == 0x0a && last[4] == 9);
	assert(!completed(l, 0x0f, other, 1));
	assert(!requested(l, request.remote, 0) && last[1] == 0x0a && last[4] == 1);
	assert(!completed(l, 0x0f, request.remote, 0));
	assert(!completed(l, 0x10, other, 1)); /* a page nobody answered */
	assert(l->handle == 1 && l->phase == ONLINE);
	free(l);

	for (int incoming = 0; incoming < 2; incoming++) {
		l = paging(incoming);
		assert(!completed(l, 0x0f, other, 1) && !completed(l, 0x0f, request.remote, 0));
		assert(completed(l, 0x04, request.remote, 1) == -ETIMEDOUT);
		assert(completed(l, 0x0f, request.remote, 1) == -ECONNREFUSED);
		assert(!completed(l, 0, request.remote, 1) && l->handle == 1 && l->phase == AUTHENTICATE);
		free(l);
	}

	/* Both sides page: the link ends when both attempts have failed. */
	l = paging(false);
	assert(!requested(l, request.remote, 1) && last[1] == 0x09 && last[10] == 1);
	assert(!completed(l, 0x04, request.remote, 1));
	assert(completed(l, 0x10, request.remote, 1) == -ECONNREFUSED);
	free(l);
	l = paging(false);
	assert(!requested(l, request.remote, 1));
	assert(!event(l, 15, (uint8_t[]){0x0c, 1, 0x09, 0x04}, 4));
	assert(completed(l, 0x04, request.remote, 1) == -ETIMEDOUT);
	free(l);
}

/* What a peer looked for before it ended the link is in the log. */
static void test_summary(void) {
	/* A computer: headset sink, file transfer and an unknown service as a UUID of 128 bits. */
	const uint8_t sink[] = {6, 0, 1, 0, 15, 0x35, 3, 0x19, 0x11, 0x0b, 2, 0, 0x35, 5, 0x0a, 0, 0, 0xff, 0xff, 0};
	const uint8_t files[] = {2, 0, 2, 0, 8, 0x35, 3, 0x19, 0x11, 0x06, 0, 5, 0};
	const uint8_t long_id[] = {2, 0, 3, 0, 22, 0x35, 17, 0x1c, 0, 0, 0x12, 0x34, 0, 0, 0x10, 0,
	                           0x80, 0, 0, 0x80, 0x5f, 0x9b, 0x34, 0xfb, 0, 5, 0};
	struct link *l = online(BT_BROWSE);
	open_channel(l, 1, 0x50, 0);
	assert(!channel_data(l, CID, sink, sizeof(sink)));
	flush(l);
	assert(!channel_data(l, CID, files, sizeof(files)));
	flush(l);
	assert(!channel_data(l, CID, long_id, sizeof(long_id)));
	flush(l);
	assert(l->sdp_asked[0].what == 0x110b && !l->sdp_asked[0].got);
	assert(l->sdp_asked[1].what == 0x1106 && l->sdp_asked[1].got);
	assert(l->sdp_asked[2].what == 0x1234 && !l->sdp_asked[2].got && !l->sdp_asked[3].asked);
	assert(request_channel(l, 0x19, 0x51));
	assert(l->psm_asked[0].what == 1 && l->psm_asked[0].got);
	assert(l->psm_asked[1].what == 0x19 && !l->psm_asked[1].got && !l->psm_asked[2].asked);
	assert(event(l, 5, (uint8_t[]){0, 1, 0, 0x13}, 4) == -ECONNRESET && request.peer_closed);
	free(l);
}

/* The controller takes the last command. */
static void taken(struct link *l) {
	uint8_t p[] = {0, 1, last[1], last[2]};
	assert(!event(l, 15, p, sizeof(p)));
}

static void changed(struct link *l, uint8_t status, unsigned mode) {
	uint8_t p[] = {status, 1, 0, mode, 0x20, 3};
	assert(!event(l, 20, p, sizeof(p)));
}

static bool wrote(struct link *l, unsigned op) {
	unsigned before = written;
	assert(!save_power(l));
	return written == before + 1 && last[0] == 1 && get(last + 1) == op;
}

static bool wrote_policy(struct link *l, unsigned policy) {
	return wrote(l, 0x80d) && last[3] == 4 && get(last + 4) == 1 && get(last + 6) == policy;
}

static bool quiet(struct link *l) {
	unsigned before = written;
	assert(!save_power(l));
	return written == before;
}

/* As the stock: everything allowed after each connection, only the role switch while a PIN is typed. */
static void test_policy(void) {
	struct link *l = paging(false);
	request.bonded = request.encrypted = false;
	request.pin[0] = 0;
	assert(quiet(l) && !completed(l, 0, request.remote, 1) && last[1] == 0x11 && last[2] == 4);
	assert(quiet(l)); /* the controller hasn't answered the last command */
	taken(l);
	assert(wrote_policy(l, 0x0f));
	taken(l);
	assert(quiet(l) && !event(l, 22, request.remote, 6) && l->phase == AUTHORIZE);
	assert(wrote_policy(l, 1));
	taken(l);
	strcpy(request.pin, "1234");
	assert(!authorize(l) && last[1] == 0x0d && last[2] == 4);
	taken(l);
	assert(quiet(l));
	uint8_t key[23] = {0};
	memcpy(key, request.remote, 6);
	assert(!event(l, 24, key, sizeof(key)));
	taken(l);
	assert(wrote_policy(l, 0x0f));
	/* A controller that refuses isn't asked again and the link stays. */
	assert(!event(l, 14, (uint8_t[]){1, 0x0d, 0x08, 0x11, 1, 0}, 6) && quiet(l));
	free(l);

	/* A PIN Code Request before Connection Complete. */
	l = paging(false);
	request.bonded = request.encrypted = false;
	request.pin[0] = 0;
	assert(!event(l, 22, request.remote, 6) && quiet(l));
	assert(!completed(l, 0, request.remote, 1) && wrote_policy(l, 1));
	free(l);
}

/* The peer asks for a mode at the same moment: asked again after another quiet while, a few times. */
/* Both ends start the encryption after a new key: the refused one asks again, a few times. */
static void test_encryption_collision(void) {
	for (unsigned good = 0; good < 2; good++) {
		struct link *l = online(BT_PAIR_ONLY);
		l->phase = SECURE;
		l->credits = acl_packets(l);
		request.encrypted = false;
		for (unsigned i = 1; i < ENCRYPT_TRIES; i++) {
			assert(!event(l, 8, (uint8_t[]){0x23, 1, 0, 0}, 4));
			assert(l->encrypt_again && l->phase == SECURE);
			assert(!encrypt_link(l) && !l->encrypt_again && last[1] == 0x13 && last[2] == 4);
			command_waits = false;
		}
		if (good)
			assert(!event(l, 8, (uint8_t[]){0, 1, 0, 1}, 4) && request.encrypted && !l->encrypt_again);
		else
			assert(event(l, 8, (uint8_t[]){0x23, 1, 0, 0}, 4) == -EACCES);
		free(l);
	}
}

static void test_sniff_collision(void) {
	struct link *l = online(BT_BROWSE);
	assert(wrote_policy(l, 0x0f));
	taken(l);
	l->traffic_at = tick();
	for (int i = 0; i <= SNIFF_TRIES; i++) {
		assert(quiet(l));
		l->traffic_at -= 2 * SNIFF_AFTER_MS;
		assert(wrote(l, 0x803));
		taken(l);
		changed(l, i & 1 ? 0x2a : 0x23, 0);
	}
	assert(l->sniff == SNIFF_REFUSED);
	l->traffic_at -= 2 * SNIFF_AFTER_MS;
	assert(quiet(l));
	free(l);
}

/* Android keeps what it finds while it bonds, and offers only that later: the speaker must be there. */
static void test_search_while_pairing(void) {
	static const uint8_t ask[] = {6, 0, 1, 0, 15, 0x35, 3, 0x19, 0x11, 0x0b, 1, 0, 0x35, 5, 10, 0, 0, 0xff, 0xff, 0};
	const unsigned modes[] = {BT_PAIR_ONLY, BT_PROFILES};
	for (unsigned i = 0; i < 2; i++) {
		struct link *l = online(modes[i]);
		open_channel(l, 1, 0x40, 0);
		assert(!channel_data(l, CID, ask, sizeof(ask)) && l->sdp[0] == 7 && l->reply > 60);
		l->linger_at = tick() - 1;
		l->linger_end = tick() + 1000;
		assert(lingers(l));
		flush(l);
		assert(lingers(l));
		close_channel(l, 0x40, 0);
		l->linger_at = tick() - 1;
		assert(!lingers(l));
		flush(l);
		assert(request_channel(l, 0x19, 0x41) == 3);
		free(l);
	}
}

/* A speaker calls its sender: encrypted, it opens AVDTP and leaves the rest to the sender. */
static void test_speaker_calls(void) {
	struct link *l = online(BT_SPEAKER);
	request.incoming = false;
	request.calling = true;
	l->phase = SECURE;
	assert(!event(l, 8, (uint8_t[]){0, 1, 0, 1}, 4));
	assert(request.incoming && l->phase == ONLINE && l->opening == 1);
	flush(l);
	assert(last[9] == 2 && last[13] == 0x19 && last[15] == CID + 1);
	/* The sender's own call at the same moment gives way. */
	assert(request_channel(l, 0x19, 0x60) == 4);
	flush(l);
	uint8_t open[8] = {0x50, 0, CID + 1, 0}, cfg[6] = {CID + 1, 0};
	assert(!signalling(l, 3, 21, open, 8));
	assert(!signalling(l, 4, 41, cfg, 4) && !signalling(l, 5, 11, cfg, 6));
	assert(!l->opening && !l->command_size && l->channels[1].remote == 0x50);
	flush(l);
	assert(!channel_data(l, CID + 1, (uint8_t[]){0, 1}, 2) && l->control_size == 4);
	request.calling = false;
	free(l);
}

/* The controller batches two completions. Only the time after it returns
 * the last buffer counts as spare capacity, even across a timer wrap. */
static void test_media_credits(void) {
	struct link *l = online(BT_HEADPHONES);
	stream_started(l);
	l->audio_since = tick();
	l->credits = CREDITS - 3;
	clock_us = UINT32_MAX - 1000;
	assert(!event(l, 19, (uint8_t[]){1, 1, 0, 1, 0}, 5));
	assert(!event(l, 19, (uint8_t[]){1, 2, 0, 2, 0}, 5));
	assert(l->credits == CREDITS - 2 && !l->empty_at);
	assert(!event(l, 19, (uint8_t[]){1, 1, 0, 2, 0}, 5));
	assert(l->credits == CREDITS && l->empty_at == (uint32_t)clock_us);
	clock_us += 4000;
	l->media_packet = true;
	l->total = 100;
	assert(!transmit(l) && l->empty_us == 4000 && !l->empty_at);
	assert(!event(l, 19, (uint8_t[]){1, 1, 0, 1, 0}, 5));
	clock_us += 500000;
	l->media_packet = true;
	l->sent = 0;
	assert(!transmit(l) && l->empty_us == 4000 && !l->empty_at);
	l->credits = 0;
	l->starved_at = (uint32_t)clock_us;
	clock_us += 5000;
	assert(!event(l, 19, (uint8_t[]){1, 1, 0, 0, 0}, 5));
	clock_us += 2000;
	assert(!event(l, 19, (uint8_t[]){1, 1, 0, 1, 0}, 5));
	assert(l->starved_us == 7000 && l->credits == 1);
	clock_us = 0;
	stream_ended(l);
	free(l);
}

/* A headset puts the link into sniff mode while the music pauses. */
static void test_music_sniff(void) {
	struct link *l = online(BT_HEADPHONES);
	assert(wrote_policy(l, 0x0f));
	taken(l);
	changed(l, 0, 2);
	assert(quiet(l));
	assert(!signal_send(l, 8, 1, last, 4));
	flush(l);
	assert(wrote(l, 0x804) && get(last + 4) == 1);
	taken(l);
	assert(quiet(l));
	changed(l, 0, 0);
	assert(quiet(l) && l->sniff == SNIFF_OFF);
	/* An idle music link leaves sniff mode to the headset. */
	l->traffic_at -= 2 * SNIFF_AFTER_MS;
	assert(quiet(l));

	/* The peer refuses to leave it, or the controller does: once more after a moment. */
	for (int i = 0; i < 2; i++) {
		changed(l, 0, 2);
		assert(!signal_send(l, 8, 1, last, 4));
		flush(l);
		assert(wrote(l, 0x804));
		if (i) {
			assert(!event(l, 15, (uint8_t[]){0x1f, 1, 4, 8}, 4));
		} else {
			taken(l);
			changed(l, 0x23, 2);
		}
		assert(quiet(l));
		usleep(1010000);
		assert(wrote(l, 0x804));
		taken(l);
		changed(l, 0, 0);
	}

	/* Park has its own command, hold ends by itself. */
	changed(l, 0, 3);
	traffic(l);
	assert(wrote(l, 0x806));
	taken(l);
	changed(l, 0, 0);
	changed(l, 0, 1);
	traffic(l);
	assert(quiet(l));
	assert(!event(l, 18, (uint8_t[]){0, 1, 2, 3, 4, 5, 6, 1}, 8));
	free(l);
}

static int encryption(struct link *l, uint8_t status, uint8_t on) {
	return event(l, 8, (uint8_t[]){status, 1, 0, on}, 4);
}

/* A role switch of the peer's pauses encryption: nothing goes out before it is back. */
static void test_encryption_pause(void) {
	struct link *l = online(BT_HEADPHONES);
	open_channel(l, 0x17, 0x53, 3);
	l->channels[1] = (struct channel){.local = CID + 1, .remote = 0x51, .mtu = 672, .rx = true, .tx = true};
	assert(!encryption(l, 0, 0) && !encryption(l, 0, 0));
	unsigned before = written;
	assert(!signal_send(l, 8, 1, last, 4));
	assert(!channel_data(l, CID + 1, (uint8_t[]){0x10, 1}, 2) && l->control_size);
	flush(l);
	assert(written == before && link_wait(l) > 1 && link_wait(l) <= 1000);
	assert(!encryption(l, 0, 1));
	flush(l);
	assert(written == before + 2);
	/* Not for good: the loop ends the link when the time is over. */
	assert(!encryption(l, 0, 0) && l->encrypt_by - tick() <= 3000 && l->encrypt_by - tick() > 2900);
	free(l);
	avdtp_reset();

	/* A file doesn't go on without encryption, a network's packets are lost. */
	l = online(BT_BROWSE);
	open_channel(l, 3, 0x50, 1);
	assert(!encryption(l, 0, 0));
	assert(channel_data(l, CID + 1, (uint8_t[]){3, 0x3f, 1, 0x1c}, 4) == -EACCES);
	free(l);
	l = online(BT_LOCAL);
	open_channel(l, 15, 0x50, 1);
	l->pan = true;
	assert(!channel_data(l, CID + 1, (uint8_t[]){1}, 1) && pan_received == 1);
	assert(!encryption(l, 0, 0));
	assert(!channel_data(l, CID + 1, (uint8_t[]){1}, 1) && pan_received == 1);
	assert(channel_data(l, CID + FILE_SLOT, (uint8_t[]){1}, 1) == -EACCES);
	assert(!encryption(l, 0, 1));
	assert(!channel_data(l, CID + 1, (uint8_t[]){1}, 1) && pan_received == 2);
	free(l);

	/* Encryption that never began isn't waited for. */
	l = paging(false);
	request.encrypted = false;
	assert(!completed(l, 0, request.remote, 1) && !event(l, 6, (uint8_t[]){0, 1, 0}, 3));
	assert(l->phase == SECURE && encryption(l, 0, 0) == -EACCES && encryption(l, 6, 0) == -EACCES);
	free(l);
}

static unsigned samples, ends, output_rate = 44100;
static int output_error;

static int play(unsigned rate, unsigned channels, const int16_t *pcm, size_t frames) {
	if (!rate) {
		assert(!pcm && !frames);
		ends++;
		return 0;
	}
	assert(rate == output_rate && channels == 2 && frames == 128);
	if (output_error)
		return output_error;
	for (unsigned i = 0; i < frames; i++)
		samples += pcm[2 * i] != pcm[2 * i + 1];
	return 0;
}
static int play_half(unsigned rate, unsigned channels, const int16_t *pcm, size_t frames) {
	(void)pcm;
	assert(!rate || (rate == 24000 && channels == 1 && frames == 64));
	samples += frames;
	return 0;
}

/* The E71 controller splits a speaker packet across ACL frames. A missing
 * frame must cost at most that packet, even when the next one is split too. */
static void speaker_fragments(struct link *l, const uint8_t *packet, unsigned len) {
	uint8_t p[512 + 4];
	uint16_t start = 0x2000 | l->handle, more = 0x1000 | l->handle;
	unsigned before = samples, stopped = ends;
	assert(len >= 64 && len <= sizeof(p) - 4);
	put(p, len);
	put(p + 2, CID + 2);
	memcpy(p + 4, packet, len);

	/* Continuations after a missing first frame have no channel header. */
	assert(!fragment(l, more, p + 32, 32));
	assert(!fragment(l, more, p + 64, len + 4 - 64));
	assert(!l->got && samples == before);

	/* The final frame goes missing. The next start replaces the partial packet. */
	assert(!fragment(l, start, p, 32));
	assert(!fragment(l, start, p, 64));
	assert(!fragment(l, more, p + 64, len + 4 - 64));
	assert(!l->got && samples > before && ends == stopped && l->streaming);

	/* An overlong continuation cannot be appended or delivered. */
	before = samples;
	assert(!fragment(l, start, p, 32));
	assert(!fragment(l, more, p + 31, len + 4 - 31));
	assert(!l->got && samples == before);
	assert(!fragment(l, start, p, len + 4));
	assert(samples > before && ends == stopped && l->streaming);

	/* A control packet can follow an abandoned media packet too. */
	assert(!fragment(l, start, p, 32));
	uint8_t discover[] = {2, 0, CID + 1, 0, 0x40, 1};
	assert(!fragment(l, start, discover, sizeof(discover)));
	assert(l->control_size == 4 && !l->got && ends == stopped && l->streaming);
	flush(l);

	/* Keep strict reassembly on a known signalling channel. */
	struct link control = *l;
	put(p + 2, CID + 1);
	assert(!fragment(&control, start, p, 32));
	assert(fragment(&control, start, p, 32) == -EPROTO);
	assert(fragment(&control, more, p + 31, len + 4 - 31) == -EPROTO);
	control = *l;
	struct bt_request unencrypted = *l->request;
	unencrypted.encrypted = false;
	control.request = &unencrypted;
	assert(fragment(&control, more, p, 32) == -EPROTO);
	control = *l;
	control.sink_ready = false;
	assert(fragment(&control, more, p, 32) == -EPROTO);
	assert(fragment(l, start, p, 3) == -EPROTO);
	put(p, MTU + 1);
	assert(fragment(l, start, p, 4) == -EPROTO);
}

static void test_speaker(void) {
	struct link *l = online(BT_SPEAKER);
	bt_speaker_handler(play, false);
	open_channel(l, 0x19, 0x50, 1);
	uint8_t out[20], cfg[] = {0x10, 3, 4, 12, 1, 0, 7, 6, 0, 0, 0x22, 0x15, 2, 53};
	assert(speaker_command((uint8_t[]){0, 1}, 2, out, false) == 4 && out[3] == 8);
	cfg[10] = 0x32; /* ambiguous sampling rate */
	assert(speaker_command(cfg, sizeof(cfg), out, false) == 4 && out[0] == 0x13);
	cfg[10] = 0x22;
	assert(!channel_data(l, CID + 1, cfg, sizeof(cfg)) && l->control_size == 2);
	flush(l);
	assert(!channel_data(l, CID + 1, (uint8_t[]){0x20, 6, 4}, 3));
	flush(l);
	assert(speaker_open() && speaker_rate() == 44100 && !bt_audio_rate());
	uint8_t start[] = {0x30, 7, 4};
	assert(speaker_command(start, 3, out, false) == 4);
	open_channel(l, 0x19, 0x51, 2);
	assert(!channel_data(l, CID + 1, start, 3) && request.served && l->streaming);
	flush(l);

	int16_t pcm[256];
	for (unsigned i = 0; i < 128; i++) {
		pcm[2 * i] = (i % 16) * 1000;
		pcm[2 * i + 1] = 0;
	}
	struct sbc_frame f = {.freq = SBC_FREQ_44K1, .mode = SBC_MODE_STEREO,
	                      .nblocks = 16, .nsubbands = 8, .bitpool = 47};
	sbc_t encoder;
	sbc_reset(&encoder);
	uint8_t packet[512] = {0x80, 96, [12] = 2};
	unsigned size = sbc_get_frame_size(&f), len = 13 + 2 * size;
	for (unsigned i = 0; i < 2; i++)
		assert(!sbc_encode(&encoder, pcm, 2, pcm + 1, 2, &f, packet + 13 + i * size, size));
	for (unsigned n = 0; n < len; n++)
		assert(!channel_data(l, CID + 2, packet, n));
	packet[12] |= 0x80;
	assert(!channel_data(l, CID + 2, packet, len));
	packet[12] = 2;
	packet[16] ^= 1; /* CRC */
	assert(!channel_data(l, CID + 2, packet, len));
	packet[16] ^= 1;
	assert(!samples);
	assert(!channel_data(l, CID + 2, packet, len) && samples > 128);
	unsigned before = samples;
	assert(!channel_data(l, CID + 1, (uint8_t[]){0x40, 9, 4}, 3));
	flush(l);
	assert(!channel_data(l, CID + 2, packet, len) && samples == before && ends == 1 && !l->streaming);
	assert(!channel_data(l, CID + 1, start, 3));
	flush(l);
	assert(!channel_data(l, CID + 2, packet, len) && samples > before);
	speaker_fragments(l, packet, len);
	/* The sender pauses and reconfigures the same transport for joint stereo. */
	assert(!channel_data(l, CID + 1, (uint8_t[]){0x50, 9, 4}, 3));
	flush(l);
	uint8_t change[] = {0x60, 5, 4, 7, 6, 0, 0, 0x11, 0x15, 2, 53};
	assert(!channel_data(l, CID + 1, change, sizeof(change)) && l->control_size == 2);
	flush(l);
	output_rate = 48000;
	assert(!channel_data(l, CID + 1, start, 3) && speaker_rate() == output_rate);
	flush(l);
	before = samples;
	assert(!channel_data(l, CID + 2, packet, len) && samples == before);
	f.freq = SBC_FREQ_48K;
	f.mode = SBC_MODE_JOINT_STEREO;
	size = sbc_get_frame_size(&f);
	sbc_reset(&encoder);
	packet[12] = 1;
	assert(!sbc_encode(&encoder, pcm, 2, pcm + 1, 2, &f, packet + 13, size));
	assert(!channel_data(l, CID + 2, packet, 13 + size) && samples > before);
	bt_speaker_handler(play_half, true);
	before = samples;
	assert(!channel_data(l, CID + 2, packet, 13 + size) && samples == before + 64);
	assert(speaker_command((uint8_t[]){0, 2, 4}, 3, out, false) == 12 && out[11] == 35);
	bt_speaker_handler(play, false);
	assert(speaker_command((uint8_t[]){0, 2, 4}, 3, out, false) == 12 && out[11] == 53);
	l->traffic_at = tick() - SNIFF_AFTER_MS;
	assert(!keep_awake(l) && !l->streaming && ends == 3);
	assert(!channel_data(l, CID + 2, packet, 13 + size) && l->streaming);
	output_error = -EPIPE;
	assert(!channel_data(l, CID + 2, packet, 13 + size) && !l->streaming && ends == 4);
	output_error = 0;
	assert(!channel_data(l, CID + 2, packet, 13 + size) && !l->streaming);
	assert(!channel_data(l, CID + 1, start, 3));
	flush(l);
	close_channel(l, 0x51, 2);
	assert(!speaker_open() && !speaker_rate() && ends == 5);
	free(l);
	remote_ended();
}

static unsigned set_levels, set_level;

static int take_level(unsigned level) {
	set_levels++;
	set_level = level;
	return 0;
}

/* The answer or notification in LAST, after the headers of H4, ACL and L2CAP. */
static const uint8_t *remote_said(struct link *l) {
	memset(last, 0, sizeof(last));
	flush(l);
	return get(last + 7) == 0x53 ? last + 9 : NULL;
}

static const uint8_t *remote_ask(struct link *l, unsigned label, unsigned type, unsigned pdu, const uint8_t *p, unsigned n) {
	uint8_t frame[32];
	assert(!channel_data(l, CID + 3, frame, avrcp_metadata(frame, label << 4, type, pdu, p, n)));
	return remote_said(l);
}

static bool volume_said(const uint8_t *said, unsigned label, unsigned type, unsigned volume) {
	return said && said[0] == (label << 4 | 2) && said[3] == type && said[9] == 0x31 && said[12] == 2 &&
	       said[13] == 13 && said[14] == volume;
}

static struct link *speaker_link(void) {
	struct link *l = online(BT_SPEAKER);
	bt_volume_handler(take_level);
	bt_volume_level(10);
	open_channel(l, 0x17, 0x53, 3);
	flush(l); /* the phone asks what the sender's player does */
	return l;
}

static const uint8_t follow[] = {13, 0, 0, 0, 0};

static void test_speaker_volume(void) {
	struct link *l = speaker_link();
	const uint8_t *said = remote_ask(l, 1, 1, 0x10, (uint8_t[]){3}, 1);
	assert(said && said[0] == 0x12 && said[3] == 12 && !memcmp(said + 12, (uint8_t[]){3, 3, 1, 13}, 4));
	said = remote_ask(l, 1, 1, 0x10, (uint8_t[]){2}, 1);
	assert(said && !memcmp(said + 12, (uint8_t[]){5, 2, 1, 0, 0x19, 0x58}, 6));
	said = remote_ask(l, 1, 1, 0x10, (uint8_t[]){7}, 1);
	assert(said && said[3] == 10 && said[13] == 1);
	said = remote_ask(l, 1, 3, 0x31, (uint8_t[]){1, 0, 0, 0, 0}, 5);
	assert(said && said[3] == 10 && said[13] == 1);
	said = remote_ask(l, 1, 1, 0x20, (uint8_t[]){0}, 1);
	assert(said && said[3] == 10 && !said[13]);

	/* The level that the sender remembers doesn't replace the phone's: it registers again and reads it. */
	assert(volume_said(remote_ask(l, 2, 3, 0x31, follow, 5), 2, 15, 64));
	assert(!channel_data(l, CID + 3, (uint8_t[]){0x30, 0x11, 0x0e, 0, 0x48, 0, 0, 0x19, 0x58, 0x50, 0, 0, 1, 127}, 14));
	l->credits = 1;
	assert(!transmit(l) && last[9] == 0x32 && last[12] == 9 && last[22] == 64 && !set_levels);
	assert(volume_said(remote_said(l), 2, 13, 64));
	assert(!remote_said(l));
	assert(volume_said(remote_ask(l, 4, 3, 0x31, follow, 5), 4, 15, 64));
	usleep(2010000);

	/* The sender's slider: no notification, also while the player still has the old level. */
	said = remote_ask(l, 5, 0, 0x50, (uint8_t[]){0x80 | 93}, 1);
	assert(said && said[3] == 9 && said[13] == 93 && set_levels == 1 && set_level == 15);
	assert(!remote_said(l) && link_wait(l) <= 500);
	bt_volume_level(15);
	assert(!remote_said(l) && link_wait(l) > 500);

	/* The phone's keys: one notification for each registration, the newest level in the next. */
	bt_volume_level(16);
	assert(volume_said(remote_said(l), 4, 13, 102));
	bt_volume_level(17);
	assert(!remote_said(l));
	assert(volume_said(remote_ask(l, 6, 3, 0x31, follow, 5), 6, 15, 108));
	/* Back at the sender's level it hears its own number. */
	bt_volume_level(15);
	assert(volume_said(remote_said(l), 6, 13, 93));
	assert(volume_said(remote_ask(l, 7, 3, 0x31, follow, 5), 7, 15, 93));

	/* Zero is silent, the lowest step isn't. */
	remote_ask(l, 8, 0, 0x50, (uint8_t[]){0}, 1);
	assert(!set_level && set_levels == 2);
	remote_ask(l, 8, 0, 0x50, (uint8_t[]){1}, 1);
	assert(set_level == 1 && set_levels == 3);
	/* The player didn't take it: the sender hears where it stands. */
	usleep(510000);
	assert(volume_said(remote_said(l), 7, 13, 95));
	said = remote_ask(l, 9, 0, 0x50, (uint8_t[]){0}, 0);
	assert(said && said[3] == 10);

	/* Each new link starts over. */
	close_channel(l, 0x53, 3);
	flush(l);
	bt_volume_level(3);
	assert(!remote_said(l));
	open_channel(l, 0x17, 0x53, 3);
	flush(l);
	assert(volume_said(remote_ask(l, 1, 3, 0x31, follow, 5), 1, 15, 19));
	free(l);
	remote_closed();
	/* Every level survives the way there and back. */
	for (unsigned i = 0; i <= 20; i++)
		assert(player_level(absolute_level(i)) == i);
}

/* A sender without a registration has no part in the volume. */
static void test_speaker_plain(void) {
	struct link *l = speaker_link();
	bt_volume_level(4);
	assert(!remote_said(l) && l->channels[3].remote);
	free(l);
	remote_closed();
	bt_volume_handler(NULL);
}

/* The phone opens the remote control when the sender doesn't. */
static void test_speaker_opens(void) {
	struct link *l = online(BT_SPEAKER);
	open_channel(l, 0x19, 0x50, 1);
	assert(!open_remote(l) && !l->opening);
	assert(speaker_command((uint8_t[]){0, 3, 4, 12, 1, 0, 7, 6, 0, 0, 0x22, 0x15, 2, 53}, 14, l->control_reply, false) == 2);
	assert(speaker_command((uint8_t[]){0, 6, 4}, 3, l->control_reply, false) == 2);
	open_channel(l, 0x19, 0x51, 2);
	assert(l->remote_at && !open_remote(l) && !l->opening);
	for (int i = 0; i < REMOTE_TRIES; i++) {
		l->remote_at = tick() | 1;
		usleep(2000);
		assert(!open_remote(l) && l->opening == 3);
		flush(l);
		assert(last[9] == 2 && last[13] == 0x17 && last[15] == CID + 3);
		/* Both at once: the sender's gives way, and this one is tried again when it is refused too. */
		assert(request_channel(l, 0x17, 0x60) == 4);
		flush(l);
		if (i < REMOTE_TRIES - 1) {
			assert(!signalling(l, 3, 23, (uint8_t[8]){0, 0, 0, 0, 4}, 8) && !l->opening);
			assert(l->remote_at - tick() <= 1000);
		}
	}
	uint8_t cfg[6] = {CID + 3, 0};
	assert(!signalling(l, 3, 23, (uint8_t[8]){0x53, 0, CID + 3, 0}, 8));
	assert(!signalling(l, 4, 41, cfg, 4) && !signalling(l, 5, 13, cfg, 6));
	assert(!l->opening && l->channels[3].tx && l->channels[3].rx);
	flush(l);
	assert(volume_said(remote_ask(l, 1, 3, 0x31, follow, 5), 1, 15, absolute_level(4)));
	/* Refused for good: the sound goes on without it. */
	close_channel(l, 0x53, 3);
	l->remote_at = tick() | 1;
	usleep(2000);
	assert(!open_remote(l) && l->opening == 3);
	assert(!signalling(l, 3, 23, (uint8_t[8]){0, 0, 0, 0, 2}, 8));
	assert(!l->opening && !l->remote_at && speaker_open());
	free(l);
	speaker_reset();
	remote_closed();
}

/* The sender accepts the remote control's channel and closes it before its configuration. Both may
 * try again, and the sender's Command Reject to the late configuration leaves the sound alone. */
static void test_remote_closed_early(void) {
	struct link *l = online(BT_SPEAKER);
	uint8_t gone[6] = {2, 0, 0x53, 0, CID + 3, 0};
	open_channel(l, 0x19, 0x50, 1);
	assert(speaker_command((uint8_t[]){0, 3, 4, 12, 1, 0, 7, 6, 0, 0, 0x22, 0x15, 2, 53}, 14, l->control_reply, false) == 2);
	assert(speaker_command((uint8_t[]){0, 6, 4}, 3, l->control_reply, false) == 2);
	open_channel(l, 0x19, 0x51, 2);
	for (int i = 0; i < 2; i++) {
		l->remote_at = tick() | 1;
		usleep(2000);
		assert(!open_remote(l) && l->opening == 3);
		assert(!signalling(l, 3, 23, (uint8_t[8]){0x53, 0, CID + 3, 0}, 8));
		if (!i)
			close_channel(l, 0x53, 3);
		assert(!signalling(l, 1, 13, gone, 6));
		assert(!l->opening && !l->channels[3].remote && l->remote_at && speaker_open());
		flush(l);
	}
	assert(!signalling(l, 1, 13, gone, 6) && signalling(l, 1, 12, gone, 6) == -EPROTONOSUPPORT);
	open_channel(l, 0x17, 0x60, 3);
	free(l);
	speaker_reset();
	remote_closed();
}

/* Joined bands carry (L+R)/2 and (L-R)/2. Inspect the actual scale-factor
 * nibbles, independently of the decoder and of the bit allocation. */
static void test_joint_levels(void) {
	const struct sbc_frame f = {.freq = SBC_FREQ_44K1, .mode = SBC_MODE_JOINT_STEREO,
	        .bam = SBC_BAM_LOUDNESS, .nblocks = 16, .nsubbands = 8, .bitpool = 20};
	int16_t bands[256] = {
	        [0] = 16384, [128] = 16384,  /* 16384, 0 */
	        [1] = 6144, [129] = 4096,    /* 5120, 1024 */
	        [2] = -10000, [130] = 10000, /* 0, -10000 */
	        [3] = -32768, [131] = -32768, /* -32768, 0 */
	        [7] = 4096, [135] = 4096, /* the last band always stays separate */
	};
	uint8_t data[53];
	assert(!bt_sbc_pack(bands, &f, data, sizeof(data)));
	assert(data[4] == 0xf0);
	assert(data[5] == 0xec && data[6] == 0x0e && data[8] == 0x0c);
	assert(data[9] == 0x0a && data[10] == 0xd0 && data[12] == 0x0c);
}

static unsigned sender_changes;
static uint32_t feed;
/* What a phone hears whose output is mono at 16 kHz: the lower half of the bands, mixed, against
 * the whole decoder's even samples. */
static void test_half_rate(void) {
	for (enum sbc_mode mode = SBC_MODE_MONO; mode <= SBC_MODE_JOINT_STEREO; mode++) {
		if (mode == SBC_MODE_DUAL_CHANNEL)
			continue; /* libsbc's encoder reads past its samples */
		struct sbc_frame f = {.freq = SBC_FREQ_44K1,
		        .mode = mode,
		        .bam = SBC_BAM_LOUDNESS,
		        .nblocks = 16,
		        .nsubbands = 8,
		        .bitpool = mode == SBC_MODE_MONO ? 31 : 53};
		unsigned size = sbc_get_frame_size(&f);
		sbc_t encoder, whole, half;
		sbc_reset(&encoder);
		sbc_reset(&whole);
		sbc_reset(&half);
		double error = 0, sound = 0;
		for (unsigned n = 0; n < 40; n++) {
			int16_t in[256], out[256] = {0}, low[64];
			uint8_t data[600];
			for (unsigned i = 0; i < 128; i++) {
				double t = (n * 128 + i) / 44100.;
				double both = 9000 * sin(6283 * t), left = 5000 * sin(6283 * 2.7 * t);
				in[2 * i] = (int16_t)(both + left);
				in[2 * i + 1] = (int16_t)(both - left / 3);
			}
			struct sbc_frame got;
			assert(!sbc_encode(&encoder, in, 2, in + 1, 2, &f, data, size));
			assert(!sbc_decode(&whole, data, size, &got, out, 2, out + 1, 2));
			assert(!bt_sbc_decode_half(&half, data, size, &got, low));
			assert(got.mode == mode && got.nblocks == 16);
			for (unsigned i = 0; i < 64; i++) {
				double want =
				        mode == SBC_MODE_MONO ? out[4 * i] : (out[4 * i] + out[4 * i + 1]) / 2.;
				error += (low[i] - want) * (low[i] - want);
				sound += want * want;
			}
			data[size - 1] ^= 255; /* the padding or the sound: no crash */
			data[3] ^= 1;
			assert(bt_sbc_decode_half(&half, data, size, &got, low));
			data[3] ^= 1;
			assert(bt_sbc_decode_half(&half, data, size - 1, &got, low));
		}
		assert(sound > 40 * 64 * 1e6 && error * 1e4 < sound); /* 40 dB */
	}
}

static bool feeding;

static void sender_changed(void) {
	sender_changes++;
}

/* As the firmware's: a new track for each feed. */
static int feed_sound(unsigned rate, unsigned channels, const int16_t *pcm, size_t frames) {
	int err = play(rate, channels, pcm, frames);
	if (!rate || err)
		feeding = false;
	else if (!feeding) {
		feeding = true;
		bt_sender_took(++feed);
	}
	return err;
}

static void sender_answer(struct link *l, unsigned label, unsigned type, const uint8_t *p, unsigned n) {
	uint8_t frame[32];
	assert(!channel_data(l, CID + 3, frame, avrcp_metadata(frame, label << 4 | 2, type, 0x31, p, n)));
}

static const uint8_t *remote_any(struct link *l) {
	memset(last, 0, sizeof(last));
	l->credits = CREDITS;
	assert(!transmit(l));
	return get(last + 7) == 0x53 ? last + 9 : NULL;
}

/* The next frame of the remote control that goes out, or NULL: but for the question where the song
 * is, which follows each change of the player's state. */
static const uint8_t *remote_next(struct link *l) {
	const uint8_t *p;
	do
		p = remote_any(l);
	while (p && !(p[0] & 15) && p[5] != 0x7c && p[9] == 0x30);
	return p;
}

/* The phone asks for the player's state; its answer. */
static void sender_says(struct link *l, unsigned status) {
	const uint8_t *asked = remote_next(l);
	assert(asked && !(asked[0] & 15) && asked[3] == 3 && asked[9] == 0x31 && asked[12] == 5 && asked[13] == 1);
	sender_answer(l, asked[0] >> 4, 15, (uint8_t[]){1, status}, 2);
}

static void sender_turns(struct link *l, unsigned status) {
	sender_answer(l, status_label, 13, (uint8_t[]){1, status}, 2);
	sender_says(l, status);
}

/* A press and its release. */
static bool key_said(struct link *l, unsigned key) {
	for (unsigned up = 0; up <= 128; up += 128) {
		const uint8_t *p = remote_next(l);
		if (!p || (p[0] & 15) || p[3] || p[4] != 0x48 || p[5] != 0x7c || p[6] != (key | up) || p[7])
			return false;
		uint8_t frame[8];
		memcpy(frame, p, 8);
		frame[0] |= 2;
		frame[3] = 9;
		assert(!channel_data(l, CID + 3, frame, 8));
	}
	return true;
}

static void test_sender(void) {
	struct link *l = online(BT_SPEAKER);
	bt_speaker_handler(feed_sound, false);
	bt_sender_handler(sender_changed);
	assert(bt_sender_state() == 0 && bt_sender_key(BT_PLAY) == -ENOTCONN);
	open_channel(l, 0x19, 0x50, 1);
	assert(speaker_command((uint8_t[]){0, 3, 4, 12, 1, 0, 7, 6, 0, 0, 0x22, 0x15, 2, 53}, 14, l->control_reply, false) == 2);
	assert(speaker_command((uint8_t[]){0, 6, 4}, 3, l->control_reply, false) == 2);
	open_channel(l, 0x19, 0x51, 2);
	open_channel(l, 0x17, 0x53, 3);
	flush(l);

	int16_t pcm[256] = {[20] = 9000, [80] = -9000};
	struct sbc_frame f = {.freq = SBC_FREQ_44K1, .mode = SBC_MODE_STEREO, .nblocks = 16, .nsubbands = 8, .bitpool = 47};
	sbc_t encoder;
	sbc_reset(&encoder);
	uint8_t packet[512] = {0x80, 96, [12] = 1};
	unsigned len = 13 + sbc_get_frame_size(&f);
	assert(!sbc_encode(&encoder, pcm, 2, pcm + 1, 2, &f, packet + 13, len - 13));
	const uint8_t start[] = {0x30, 7, 4}, suspend[] = {0x40, 9, 4};
	output_rate = 44100;

	/* It has the keys as soon as it can play. Without a word from it, its stream tells. */
	assert(!channel_data(l, CID + 1, start, 3) && bt_sender_state() == 0 && sender_changes);
	flush(l);
	assert(!channel_data(l, CID + 2, packet, len) && bt_sender_state() == 1);
	assert(!channel_data(l, CID + 1, suspend, 3) && bt_sender_state() == 0);
	flush(l);

	/* Then its player does, also when the stream runs on for a while after a pause. */
	sender_answer(l, status_label, 15, (uint8_t[]){1, 1}, 2);
	assert(bt_sender_state() == 1);
	assert(!channel_data(l, CID + 1, start, 3));
	flush(l);
	assert(!channel_data(l, CID + 2, packet, len));
	assert(!bt_sender_key(BT_PAUSE) && key_said(l, BT_PAUSE) && !remote_next(l));
	sender_answer(l, status_label, 13, (uint8_t[]){1, 2}, 2);
	assert(bt_sender_state() == 0 && l->streaming);
	sender_says(l, 2);
	assert(!remote_next(l));
	/* Keys keep their order. */
	assert(!bt_sender_key(BT_NEXT) && !bt_sender_key(BT_PLAY));
	assert(key_said(l, BT_NEXT) && key_said(l, BT_PLAY) && !remote_next(l));
	for (int i = 0; i < 4; i++)
		assert(!bt_sender_key(BT_NEXT));
	assert(bt_sender_key(BT_NEXT) == -EAGAIN);
	for (int i = 0; i < 4; i++)
		assert(key_said(l, BT_NEXT));
	sender_turns(l, 1);
	assert(bt_sender_state() == 1);

	/* Ringing pauses audiod, and the sender with it; both go on afterwards, on the open stream. */
	assert(!channel_data(l, CID + 2, packet, len));
	uint32_t track = feed;
	unsigned over = ends;
	bt_sender_output(track - 1, BT_OUTPUT_PAUSED);
	assert(!remote_next(l));
	bt_sender_output(track, BT_OUTPUT_PAUSED);
	assert(key_said(l, BT_PAUSE) && ends == over + 1 && !speaker_streaming());
	sender_turns(l, 2);
	assert(!channel_data(l, CID + 2, packet, len) && feed == track);
	bt_sender_output(track, BT_OUTPUT_PLAYING);
	bt_sender_output(track, BT_OUTPUT_STOPPED);
	assert(key_said(l, BT_PLAY) && speaker_streaming());
	sender_turns(l, 1);
	assert(!channel_data(l, CID + 2, packet, len) && feed == track + 1);
	/* A call that is answered stops it. */
	bt_sender_output(feed, BT_OUTPUT_PAUSED);
	assert(key_said(l, BT_PAUSE));
	sender_turns(l, 2);
	bt_sender_output(feed, BT_OUTPUT_STOPPED);
	assert(!remote_next(l) && bt_sender_state() == 0);
	/* The user goes on at the sender, whose stream is still open. */
	sender_turns(l, 1);
	assert(!channel_data(l, CID + 2, packet, len) && feed == track + 2);

	/* A song of the phone's own takes the output: the sender pauses instead of losing its sound. */
	output_error = -EPIPE;
	assert(!channel_data(l, CID + 2, packet, len) && !l->streaming && key_said(l, BT_PAUSE));
	output_error = 0;
	bt_sender_lost(feed);
	assert(bt_sender_state() == 1);
	unsigned told = sender_changes;
	bt_sender_lost(feed + 1);
	assert(bt_sender_state() == -1);
	sender_turns(l, 2);
	assert(sender_changes > told && !channel_data(l, CID + 2, packet, len) && !l->streaming);
	/* And hands it back when the sender plays again. */
	feed++;
	sender_turns(l, 1);
	assert(bt_sender_state() == -1 && !channel_data(l, CID + 2, packet, len) && bt_sender_state() == 1);

	/* A lost remote control leaves the stream; the link's end leaves nothing. */
	close_channel(l, 0x53, 3);
	flush(l);
	assert(bt_sender_state() == 1 && bt_sender_key(BT_PLAY) == -ENOTCONN);
	/* A sender that refuses to tell: its stream does. */
	open_channel(l, 0x17, 0x53, 3);
	flush(l);
	sender_answer(l, status_label, 8, (uint8_t[]){1}, 1);
	assert(!channel_data(l, CID + 1, suspend, 3) && bt_sender_state() == 0);
	flush(l);
	assert(!remote_next(l));
	free(l);
	speaker_reset();
	remote_ended();
	assert(bt_sender_state() == -1);
	bt_speaker_handler(NULL, false);
	bt_sender_handler(NULL);
	ends = samples = 0;
}

static uint8_t *put_attribute(uint8_t *p, unsigned id, unsigned charset, const char *text) {
	unsigned n = strlen(text);
	memcpy(p, (uint8_t[]){0, 0, 0, id, charset >> 8, charset, n >> 8, n}, 8);
	memcpy(p + 8, text, n);
	return p + 8 + n;
}

/* The question for the song or its times. */
static const uint8_t *asked_for(struct link *l, unsigned pdu) {
	static uint8_t q[sizeof(questions[0])];
	flush(l);
	memcpy(q, questions[pdu], sizeof(q));
	assert(q[9] == pdu);
	memset(questions[pdu], 0, sizeof(q));
	return q;
}

static void answer_part(
        struct link *l, unsigned label, unsigned pdu, unsigned part, const uint8_t *p, unsigned n) {
	uint8_t frame[600];
	unsigned len = avrcp_metadata(frame, label << 4 | 2, 12, pdu, p, 0) + n;
	frame[10] = part;
	frame[11] = n >> 8;
	frame[12] = n;
	memcpy(frame + 13, p, n);
	assert(!channel_data(l, CID + 3, frame, len));
}

static void answer_times(struct link *l, unsigned length, unsigned at, unsigned status) {
	uint8_t p[9] = {length >> 24, length >> 16, length >> 8, length, at >> 24, at >> 16, at >> 8,
	        at, status};
	answer_part(l, asked_for(l, 0x30)[0] >> 4, 0x30, 0, p, 9);
}

static struct link *sender_link(void) {
	struct link *l = online(BT_SPEAKER);
	remote_started();
	open_channel(l, 0x17, 0x53, 3);
	return l;
}

static void test_sender_song(void) {
	enum {
		UTF8 = 106
	};
	static struct bt_sender now;
	uint8_t text[600], *end = text;
	bt_sender_get(&now);
	assert(!now.connected && !now.reachable);
	bt_sender_handler(sender_changed);
	struct link *l = sender_link();
	const uint8_t *q = asked_for(l, 0x20);
	unsigned label = q[0] >> 4;
	assert(q[12] == 37 && q[3] == 1 && q[21] == 7);
	bt_sender_get(&now);
	assert(now.connected && now.reachable && now.seeks && !now.title[0] && !now.timed);

	/* An answer in parts that end anywhere, as here after each byte in turn. */
	char longest[300];
	memset(longest, 'x', sizeof(longest));
	strcpy(longest + 126, "\xd0\x96 and what doesn't fit");
	*end++ = 7;
	end = put_attribute(end, 1, UTF8, "Песня");
	end = put_attribute(end, 2, 4, "Bj\xf6rk"); /* ISO 8859-1 */
	end = put_attribute(end, 3, UTF8, longest);
	end = put_attribute(end, 6, UTF8, "bad \xff\x01");
	end = put_attribute(end, 4, UTF8, "3");
	end = put_attribute(end, 5, UTF8, "12");
	end = put_attribute(end, 7, UTF8, "245000");
	unsigned n = end - text;
	for (unsigned cut = 1; cut < n; cut++) {
		answer_part(l, label, 0x20, 1, text, cut);
		q = asked_for(l, 0x40);
		label = q[0] >> 4;
		assert(q[3] == 0 && q[12] == 1 && q[13] == 0x20);
		if (cut + 1 < n) {
			answer_part(l, label, 0x20, 2, text + cut, 1);
			label = asked_for(l, 0x40)[0] >> 4;
		}
		unsigned rest = cut + 1 < n ? cut + 1 : cut;
		unsigned changes = sender_changes;
		answer_part(l, label, 0x20, 3, text + rest, n - rest);
		assert(sender_changes == changes + 1);
		bt_sender_get(&now);
		assert(!strcmp(now.title, "Песня") && !strcmp(now.artist, "Björk") && now.number == 3 &&
		        now.count == 12);
		assert(strlen(now.album) == 126 && now.album[125] == 'x' &&
		        !strcmp(now.genre, "bad \xef\xbf\xbd "));
		assert(now.duration == 245000);
		sender_answer(l, track_label, 13, (uint8_t[]){2, 0, 0, 0, 0, 0, 0, 0, 0}, 9);
		label = asked_for(l, 0x20)[0] >> 4;
	}

	/* A player that tells nothing. An answer to a question before this one is late. */
	end = put_attribute(text + 1, 1, UTF8, "Not Provided");
	end = put_attribute(end, 2, UTF8, "");
	text[0] = 2;
	answer_part(l, label ^ 8, 0x20, 0, text, end - text);
	bt_sender_get(&now);
	assert(now.title[0]);
	answer_part(l, label, 0x20, 0, text, end - text);
	bt_sender_get(&now);
	assert(!now.title[0] && !now.artist[0] && !now.album[0] && !now.number && !now.count);

	/* The position goes on while it plays, up to the end. */
	sender_answer(l, status_label, 15, (uint8_t[]){1, 1}, 2);
	answer_times(l, 5000, 1000, 1);
	usleep(300000);
	bt_sender_get(&now);
	assert(now.plays && now.timed && now.duration == 5000 && now.position >= 1300 &&
	        now.position < 4000);
	unsigned changes = sender_changes;
	sender_answer(l, position_label, 13, (uint8_t[]){5, 0, 0, now.position >> 8, now.position}, 5);
	assert(sender_changes == changes);
	flush(l);
	sender_answer(
	        l, position_label, 15, (uint8_t[]){5, 0, 0, 0x13, 0x74}, 5); /* 4980 ms: it jumped */
	assert(sender_changes == changes + (now.position < 3400));
	usleep(50000);
	bt_sender_get(&now);
	assert(now.position == 5000);
	sender_answer(l, status_label, 13, (uint8_t[]){1, 2}, 2);
	answer_times(l, 5000, 2000, 2);
	usleep(20000);
	bt_sender_get(&now);
	assert(!now.plays && now.position == 2000);

	/* Its user changes the player: all notifications end, and each is asked for once more. */
	flush(l);
	sender_answer(l, status_label, 10, (uint8_t[]){0x16}, 1);
	sender_answer(l, track_label, 10, (uint8_t[]){0x16}, 1);
	label = asked_for(l, 0x20)[0] >> 4;
	sender_answer(l, status_label, 15, (uint8_t[]){1, 2}, 2);
	assert(bt_sender_state() == 0);
	/* Over and over isn't a change of players. */
	for (unsigned i = 0; i < 20; i++) {
		flush(l);
		sender_answer(l, track_label, 10, (uint8_t[]){0x16}, 1);
	}
	flush(l);
	assert(!remote_any(l));

	/* A held key: pressed again while it goes on, let go of once, and by itself. */
	assert(!bt_sender_key(BT_FORWARD) && !bt_sender_key(BT_FORWARD) && !bt_sender_key(BT_SEEK_END));
	const uint8_t *p = remote_next(l);
	assert(p && p[6] == 0x49 && (p = remote_next(l)) && p[6] == 0x49 && (p = remote_next(l)) &&
	        p[6] == 0xc9);
	assert(!remote_next(l) && !bt_sender_key(BT_REWIND) && (p = remote_next(l)) && p[6] == 0x48);
	assert(!remote_next(l) && link_wait(l) <= 2000);
	usleep(2010000);
	assert((p = remote_next(l)) && p[6] == 0xc8 && !remote_next(l));
	/* One that it doesn't know. */
	assert(!bt_sender_key(BT_FORWARD) && (p = remote_next(l)) && p[6] == 0x49);
	uint8_t no[8];
	memcpy(no, p, 8);
	no[0] |= 2;
	no[3] = 8;
	assert(!channel_data(l, CID + 3, no, 8) && !remote_next(l));
	bt_sender_get(&now);
	assert(!now.seeks && now.reachable);
	free(l);
	remote_ended();

	/* A song of the phone's own that plays keeps the keys, one that waits gets them when it goes
	 * on. */
	bt_sender_output(40, BT_OUTPUT_PLAYING);
	l = sender_link();
	assert(bt_sender_state() == -1);
	free(l);
	remote_ended();
	bt_sender_output(40, BT_OUTPUT_PAUSED);
	l = sender_link();
	assert(bt_sender_state() == 0);
	bt_sender_lost(39);
	assert(bt_sender_state() == 0);
	bt_sender_lost(40);
	assert(bt_sender_state() == -1);
	free(l);
	remote_ended();
	bt_sender_output(0, BT_OUTPUT_STOPPED);
	bt_sender_handler(NULL);
}

/* What Android goes by: a controller's record, and category 2 at version 1.4. */
static void test_speaker_records(void) {
	static const uint8_t ask[] = {6, 0, 1, 0, 19, 0x35, 3, 0x19, 0x11, 0x0e, 2, 0, 0x35, 9, 9, 0, 1, 9, 0, 9, 9, 3, 0x11, 0};
	static const struct {
		unsigned mode;
		uint8_t target, controller;
	} cases[] = {{BT_SPEAKER, 2, 1}, {BT_PAIR_ONLY, 2, 1}, {BT_PROFILES, 2, 1}, {BT_HEADPHONES, 1, 2}, {BT_AUDIO, 1, 2}};
	for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		const uint8_t want[] = {0x36, 0, 61,
			0x35, 27, 9, 0, 1, 0x35, 3, 0x19, 0x11, 0x0c, 9, 0, 9, 0x35, 8, 0x35, 6, 0x19, 0x11, 0x0e, 9, 1, 4,
			9, 3, 0x11, 9, 0, cases[i].target,
			0x35, 30, 9, 0, 1, 0x35, 6, 0x19, 0x11, 0x0e, 0x19, 0x11, 0x0f, 9, 0, 9, 0x35, 8, 0x35, 6, 0x19, 0x11, 0x0e, 9, 1, 4,
			9, 3, 0x11, 9, 0, cases[i].controller};
		uint8_t out[200];
		assert(bt_sdp(ask, sizeof(ask), out, sizeof(out), cases[i].mode) == 8 + (int)sizeof(want));
		assert(!memcmp(out + 7, want, sizeof(want)));
	}
}

int main(void) {
	test_speaker_volume();
	test_speaker_plain();
	test_speaker_opens();
	test_remote_closed_early();
	test_speaker_records();
	test_joint_levels();
	test_half_rate();
	test_sender();
	test_sender_song();
	test_speaker();
	test_completions();
	test_encryption_pause();
	test_summary();
	test_policy();
	test_encryption_collision();
	test_sniff_collision();
	test_search_while_pairing();
	test_speaker_calls();
	test_media_credits();
	test_music_sniff();
	assert(!system("rm -r -f link-card link-phone"));
	assert(!mkdir("link-card", 0755) && !mkdir("link-phone", 0755));

	/* The audio channel closes in the middle of a file, and the peer asks for RFCOMM once more. */
	struct link *l = online(BT_AUDIO);
	open_channel(l, 0x19, 0x50, 1);
	open_channel(l, 3, 0x51, FILE_SLOT);
	start_file(l, FILE_SLOT);
	close_channel(l, 0x50, 1);
	flush(l);
	assert(request_channel(l, 3, 0x52) && request.mode == BT_AUDIO);
	flush(l);
	finish_file(l, FILE_SLOT);
	/* Audio comes back, and the file's channel leaves with its session. */
	open_channel(l, 0x19, 0x53, 1);
	close_channel(l, 0x51, FILE_SLOT);
	assert(!l->rf && l->channels[1].remote == 0x53);
	free(l);

	/* A main service's own RFCOMM session still ends with its channel. */
	l = online(BT_BROWSE);
	open_channel(l, 3, 0x50, 1);
	start_file(l, 1);
	close_channel(l, 0x50, 1);
	assert(!l->rf && !rmdir("link-card/Bluetooth"));
	free(l);

	avdtp_reset();
	assert(!system("rm -r -f link-card link-phone"));
	puts("PASS");
	return 0;
}
