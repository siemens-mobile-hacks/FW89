/* SPDX-License-Identifier: MIT */
/* A peer that uses one service and sends a file beside it, against link.c's own channels. */
#include "link.c"

#include "inbox.h"
#include <assert.h>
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
static uint8_t last[16];
static unsigned written;
int platform_bt_write(const uint8_t *data, size_t size) {
	written++;
	memcpy(last, data, size < sizeof(last) ? size : sizeof(last));
	return 0;
}
int platform_bt_write_polled(const uint8_t *data, size_t size) { return platform_bt_write(data, size); }
int platform_bt_read(uint8_t *data, size_t size) { (void)data, (void)size; return 0; }
void platform_bt_wait(size_t count, unsigned ms) { (void)count, (void)ms; }
void platform_bt_wait_idle(size_t count, unsigned ms) { (void)count, (void)ms; }
uint64_t cpu_time_us(void) {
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

int main(void) {
	test_completions();
	test_encryption_pause();
	test_summary();
	test_policy();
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
	assert(!l->rf && access("link-card/Bluetooth/receiving.part", F_OK));
	free(l);

	avdtp_reset();
	assert(!system("rm -r -f link-card link-phone"));
	puts("PASS");
	return 0;
}
