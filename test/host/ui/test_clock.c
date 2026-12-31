/* SPDX-License-Identifier: MIT */
/* Who may move the clock and by how much (ui/sdk/clock.c), and the time server's answers. */
#include <fw89/system/settings.h>
#include <fw89/system/clock.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "../../../ui/sdk/sntp.h"

int test_fetch(const char *host, unsigned port, int64_t *offset_ns);
int test_gettime(clockid_t c, struct timespec *ts);
int test_settime(clockid_t c, const struct timespec *ts);
time_t test_time(time_t *t);
#define clock_settime test_settime
#define clock_gettime test_gettime
#define time(p)       test_time(p)
#define sntp_fetch    test_fetch
#include "../../../ui/sdk/clock.c"
#undef sntp_fetch
#undef clock_settime
#undef clock_gettime
#undef time
const char ui_build_date[] = "2026-12-06";
#undef NDEBUG
#include <assert.h>
#include <string.h>

#define BUILD INT64_C(1796515200)

static int64_t real_ms, mono_ms;
static int32_t automatic = 1;
static struct ui_zone z;
static unsigned sets, events, zones;
static int64_t moved_by, moved_all;

int test_gettime(clockid_t c, struct timespec *ts) {
	int64_t ms = c == CLOCK_REALTIME ? real_ms : mono_ms;
	*ts = (struct timespec){.tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000};
	return 0;
}

int test_settime(clockid_t c, const struct timespec *ts) {
	assert(c == CLOCK_REALTIME);
	real_ms = ts->tv_sec * 1000 + ts->tv_nsec / 1000000;
	sets++;
	return 0;
}

time_t test_time(time_t *t) {
	assert(!t);
	return real_ms / 1000;
}

struct bus *sdk_port_bus(void) {
	return (struct bus *)&events;
}

int bus_publish(struct bus *b, enum bus_topic topic, uint16_t type, const void *d, size_t n) {
	struct ui_clock_moved m;
	assert(b && topic == BUS_TOPIC_TIME && type == TIMED_EVT_CLOCK && n == sizeof(m));
	memcpy(&m, d, n);
	moved_by = m.moved_s;
	moved_all += m.moved_s;
	events++;
	return 1;
}

int fw89_system_setting_get(enum fw89_system_setting id, int32_t *v) {
	*v = id == FW89_SYSTEM_SETTING_AUTOMATIC_TIME ? automatic : zone_by_region(&z) ? z.region : 0;
	return 0;
}

int fw89_system_setting_set(enum fw89_system_setting id, int32_t v) {
	assert(id == FW89_SYSTEM_SETTING_AUTOMATIC_TIME);
	automatic = v;
	return 0;
}

void ui_zone_network(int min, int64_t utc_min) {
	struct ui_zone was = z;
	zone_network(&z, min, utc_min);
	if (z.min != was.min) {
		zones++;
		ui_clock_zone_changed();
	}
}

static void network_told(int64_t utc, int zone_min, bool has_utc, bool has_zone) {
	ui_clock_network(&(struct telephony_time){.utc = utc, .mono_ms = mono_ms - 500,
	        .zone_min = (int16_t)zone_min, .has_utc = has_utc, .has_zone = has_zone});
}

static void check_network(void) {
	mono_ms = 100000;
	real_ms = BUILD * 1000;
	network_told(BUILD + 3600, 60, true, true);
	assert(sets == 1 && real_ms == (BUILD + 3600) * 1000 + 500 && moved_all == 3600);
	assert(zones == 1 && z.min == 60 && events == 2);
	/* As good as it was: nothing moves. */
	network_told(BUILD + 3601, 60, true, true);
	network_told(BUILD + 3599, 60, true, true);
	assert(sets == 1 && zones == 1 && events == 2);
	/* The zone alone, also a quarter of an hour and one no setting holds. */
	network_told(0, -225, false, true);
	assert(sets == 1 && z.min == -225 && moved_by == 0 && events == 3);
	network_told(0, 855, false, true);
	assert(zones == 2);
	/* The time without a zone; backwards too. */
	network_told(BUILD + 10, 0, true, false);
	assert(sets == 2 && z.min == -225 && moved_by == -3590);
	/* Before the build, or after the clock's end: the zone is not believed either. */
	network_told(BUILD - 1, 60, true, true);
	network_told(CLOCK_END, 60, true, true);
	assert(sets == 2 && z.min == -225);
	/* Off: kept, and taken when it is turned on, moved on by the time since. */
	automatic = 0;
	network_told(BUILD + 86400, 120, true, true);
	assert(sets == 2 && z.min == -225);
	automatic = 1;
	mono_ms += 60000;
	ui_clock_auto_on();
	assert(sets == 3 && z.min == 120 && real_ms == (BUILD + 86460) * 1000 + 500);
}

#define MIN(day, h, m) (INT64_C(day) * 1440 + (h) * 60 + (m))
#define SPRING         MIN(20905, 1, 0) /* 28 March 2027, 01:00 UTC */
#define AUTUMN         MIN(21122, 1, 0) /* 31 October 2027 */
#define BERLIN         4
#define DUBAI          15

/* Summer time by the region's rules, and what the network says about it. */
static void check_region(void) {
	z = (struct ui_zone){.region = BERLIN, .min = 60};
	assert(!zone_follow(&z, SPRING - 1) && z.min == 60);
	assert(zone_follow(&z, SPRING) && z.min == 120);
	assert(zone_offset(&z, AUTUMN - 1) == 120 && zone_offset(&z, AUTUMN) == 60);
	/* Off over the change: right at the next start. */
	assert(zone_follow(&z, AUTUMN + 9000) && z.min == 60);

	/* The network's offset has summer time in it: nothing is added. */
	z = (struct ui_zone){.region = BERLIN, .min = 60};
	zone_network(&z, 120, SPRING + 5);
	assert(!z.away && z.min == 120 && zone_offset(&z, SPRING + 5) == 120);
	/* Some hours late or early: the region is right. */
	zone_network(&z, 60, SPRING + 600);
	assert(!z.away && z.min == 120);
	zone_network(&z, 120, SPRING - 600);
	assert(!z.away && z.min == 60);
	zone_network(&z, 120, AUTUMN + 600);
	assert(!z.away && z.min == 60);
	/* Abroad: the network's offset holds, and no rule of the region moves it. */
	zone_network(&z, 240, SPRING - 5000);
	assert(z.away && z.min == 240 && !zone_follow(&z, SPRING) && z.min == 240);
	assert(zone_offset(&z, AUTUMN) == 240);
	/* Back: the region again. */
	zone_network(&z, 120, SPRING + 5000);
	assert(!z.away && z.min == 120 && zone_offset(&z, AUTUMN) == 60);
	/* A network without summer time is believed for good. */
	zone_network(&z, 60, SPRING + 5000);
	assert(z.away && z.min == 60);
	/* No region: only the network moves the offset. */
	z = (struct ui_zone){.min = 60};
	assert(!zone_follow(&z, SPRING) && z.min == 60);
	zone_network(&z, 120, SPRING);
	assert(!z.away && z.min == 120);

	/* What the network said in winter doesn't argue with the summer. */
	z = (struct ui_zone){.region = BERLIN, .min = 60};
	automatic = 0;
	mono_ms = 1000000;
	real_ms = (SPRING - 5000) * 60000;
	network_told((SPRING - 5000) * 60, 60, true, true);
	mono_ms += INT64_C(10000) * 60000;
	real_ms += INT64_C(10000) * 60000;
	automatic = 1;
	ui_clock_auto_on();
	assert(!z.away && z.min == 60);
	assert(zone_follow(&z, real_ms / 60000) && z.min == 120);
	/* So too without a time in the message. */
	network_told(0, 120, false, true);
	assert(!z.away && z.min == 120);

	/* A region against the network's word: the user's choice, so the network's time goes off. */
	ui_clock_region_chosen();
	assert(automatic);
	z = (struct ui_zone){.region = DUBAI, .min = 240};
	ui_clock_region_chosen();
	assert(!automatic);
	automatic = 1;
	z = (struct ui_zone){0};
}

static void (*meanwhile)(void);

/* The server says two hours after the build's day; the monotonic clock is at mono_ms. */
int test_fetch(const char *host, unsigned port, int64_t *offset_ns) {
	assert(!strcmp(host, TIME_SERVER) && port == 123);
	*offset_ns = ((BUILD + 7200) * 1000 - mono_ms) * 1000000;
	if (meanwhile)
		meanwhile();
	return 0;
}

static void user_sets_clock(void) {
	assert(!ui_clock_set(&(struct timespec){.tv_sec = BUILD + 500000}));
}

static void network_sets_clock(void) {
	network_told(BUILD + 9000, 0, true, false);
}

static int sync_now(void (*during)(void)) {
	meanwhile = during;
	real_ms = BUILD * 1000;
	assert(!fw89_clock_sync_start());
	int ret;
	while ((ret = fw89_clock_sync_result()) == -EAGAIN)
		usleep(1000);
	return ret;
}

/* The user's clock is newer than the answer of a server asked before; the network's is not. */
static void check_sync(void) {
	int64_t before, after;
	assert(!sync_now(NULL) && real_ms == (BUILD + 7200) * 1000 && moved_by == 7200);
	ui_clock_now(&before);
	unsigned told = events;
	assert(sync_now(user_sets_clock) == -ECANCELED);
	assert(real_ms == (BUILD + 500000) * 1000 && moved_by == 500000 && events == told + 1);
	assert(ui_clock_now(&after) == BUILD + 500000 && after - before == 500000);
	assert(!sync_now(NULL) && real_ms == (BUILD + 7200) * 1000);
	assert(!sync_now(network_sets_clock) && real_ms == (BUILD + 7200) * 1000);
}

static void put(uint8_t *p, uint32_t v) {
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (24 - 8 * i));
}

#define NTP_1970 2208988800u
#define SECOND   INT64_C(1000000000)

static const uint8_t cookie[8] = {1, 2, 3, 4, 5, 6, 7, 8};

static void answer(uint8_t r[48], uint32_t unix_s) {
	memset(r, 0, 48);
	r[0] = 0x24;
	r[1] = 2;
	memcpy(r + 24, cookie, 8);
	put(r + 32, unix_s + NTP_1970);
	put(r + 40, unix_s + NTP_1970);
}

static void check_decode(void) {
	uint8_t r[48];
	int64_t utc;
	answer(r, 1798135509);
	assert(!sntp_decode(r, 48, cookie, 2 * SECOND, &utc) && utc == 1798135510 * SECOND);
	assert(sntp_decode(r, 47, cookie, SECOND, &utc) == -EBADMSG);
	assert(sntp_decode(r, 48, cookie, 9 * SECOND, &utc) == -EBADMSG);
	r[24] ^= 1; /* not the answer to this request */
	assert(sntp_decode(r, 48, cookie, SECOND, &utc) == -EBADMSG);
	answer(r, 1798135509);
	r[0] = 0x23; /* a client's packet */
	assert(sntp_decode(r, 48, cookie, SECOND, &utc) == -EBADMSG);
	r[0] = 0xe4; /* the server's own clock is not set */
	assert(sntp_decode(r, 48, cookie, SECOND, &utc) == -EBADMSG);
	r[0] = 0x24;
	r[1] = 0;
	assert(sntp_decode(r, 48, cookie, SECOND, &utc) == -EBUSY);
	r[1] = 16;
	assert(sntp_decode(r, 48, cookie, SECOND, &utc) == -EBADMSG);
	r[1] = 1;
	put(r + 32, 1798135510 + NTP_1970); /* received after it was sent */
	assert(sntp_decode(r, 48, cookie, SECOND, &utc) == -EBADMSG);
	memset(r + 32, 0, 16);
	assert(sntp_decode(r, 48, cookie, SECOND, &utc) == -EBADMSG);
	answer(r, 0);
	put(r + 32, 100); /* past the rollover of 2036 */
	put(r + 40, 100);
	assert(!sntp_decode(r, 48, cookie, 0, &utc) && utc == ((INT64_C(1) << 32) - NTP_1970 + 100) * SECOND);
}

static int server;
static int good;

static void *serve(void *arg) {
	struct sockaddr_in from;
	socklen_t len = sizeof(from);
	uint8_t q[64], r[48];
	(void)arg;
	assert(recvfrom(server, q, sizeof(q), 0, (struct sockaddr *)&from, &len) == 48);
	assert(q[0] == 0x23);
	answer(r, 1798135509);
	if (good)
		memcpy(r + 24, q + 40, 8);
	assert(sendto(server, r, 48, 0, (struct sockaddr *)&from, len) == 48);
	return NULL;
}

static void check_exchange(void) {
	struct sockaddr_in sa = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t len = sizeof(sa);
	server = socket(AF_INET, SOCK_DGRAM, 0);
	assert(server >= 0 && !bind(server, (struct sockaddr *)&sa, sizeof(sa)));
	assert(!getsockname(server, (struct sockaddr *)&sa, &len));
	for (good = 1; good >= 0; good--) {
		pthread_t t;
		int64_t offset = 0;
		assert(!pthread_create(&t, NULL, serve, NULL));
		int ret = sntp_fetch("127.0.0.1", ntohs(sa.sin_port), &offset);
		pthread_join(t, NULL);
		assert(ret == (good ? 0 : -EBADMSG));
		if (!good)
			continue;
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		int64_t utc = offset / SECOND + now.tv_sec;
		assert(utc >= 1798135508 && utc <= 1798135512);
	}
	close(server);
}

int main(void) {
	check_network();
	check_region();
	check_sync();
	check_decode();
	check_exchange();
	return 0;
}
