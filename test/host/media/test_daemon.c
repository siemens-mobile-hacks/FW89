/* SPDX-License-Identifier: MIT */
/*
 * mediad's service thread (services/mediad/src/daemon.c) with an audiod of the test's own: which
 * of audiod's events move or stop the queue, when the position is saved, what is stopped when
 * a PC takes the card, and what a card that drops out leaves of the library and the queue. Built
 * with a short SAVE_EVERY_MS and a queue depth Linux allows.
 * Usage: test_daemon WORKDIR
 */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "audiod/audiod.h"
#include "bus/bus.h"
#include "mediad/daemon.h"
#include "mediad/folder.h"
#include "mediad/index.h"
#include "storaged/storaged.h"

time_t rtc_local(time_t utc);
time_t rtc_local(time_t utc) {
	return utc;
}

#define SONGS 8
#define CARD  5 /* the first one on the card, as those after it */

static int failures;

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

static void sleep_ms(long ms) {
	nanosleep(&(struct timespec){ms / 1000, ms % 1000 * 1000000}, NULL);
}

/* daemon.c's clock: it can stand still, and be moved on. */
static atomic_llong frozen, skew;

static long long real_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

int test_clock(clockid_t id, struct timespec *ts);
int test_clock(clockid_t id, struct timespec *ts) {
	(void)id;
	long long ms = (frozen ? frozen : real_ms()) + skew;
	*ts = (struct timespec){ms / 1000, ms % 1000 * 1000000};
	return 0;
}

/* --- audiod --------------------------------------------------------------------------------- */

/* On a busy disk the real one takes longer than call() waits for an answer. */
int fsync(int fd) {
	(void)fd;
	return 0;
}

static struct bus *ab;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static char paths[2][512]; /* of the slots */
static uint32_t ids = UINT32_MAX - 2, cur; /* the numbers wrap during the test */
static atomic_bool quit, card_used, refuse;
static atomic_bool busy, flagged; /* the sound is in use; STATUS says so */
static atomic_bool no_midi;       /* a recording mixes in what plays */
static atomic_uint stops, preloads, at_ms, started_at, refused;

static void state_event(uint8_t state, uint32_t track, uint32_t ms) {
	struct audiod_msg m = {.u.state = {.state = state, .track = track, .position_ms = ms}};
	bus_publish(ab, BUS_TOPIC_PLAYBACK, AUDIOD_EVT_STATE, &m, sizeof(m.u.state));
}

static uint32_t new_track(void) {
	pthread_mutex_lock(&mu);
	if (!++ids)
		ids++;
	uint32_t t = cur = ids;
	pthread_mutex_unlock(&mu);
	struct audiod_msg m = {.u.track.track = t};
	bus_publish(ab, BUS_TOPIC_PLAYBACK, AUDIOD_EVT_TRACK, &m, sizeof(m.u.track));
	state_event(AUDIOD_PLAYING, t, 0);
	return t;
}

static uint32_t now_open(void) {
	pthread_mutex_lock(&mu);
	uint32_t t = cur;
	pthread_mutex_unlock(&mu);
	return t;
}

/* The track goes, whoever asked: its event names none. */
static void stop(void) {
	pthread_mutex_lock(&mu);
	cur = 0;
	pthread_mutex_unlock(&mu);
	state_event(AUDIOD_STOPPED, 0, 0);
}

static void *audiod_main(void *arg) {
	struct bus_msg m;
	(void)arg;
	while (!quit) {
		if (bus_recv(ab, &m, 50) < 0)
			continue;
		struct audiod_msg q;
		struct audiod_status st = {0};
		memcpy(&q, m.data, sizeof(q));
		if (m.h.type == AUDIOD_REQ_PATH && q.u.part.slot < 2 &&
		        q.u.part.offset + (size_t)q.u.part.len < sizeof(paths[0])) {
			pthread_mutex_lock(&mu);
			char *to = paths[q.u.part.slot] + q.u.part.offset;
			memcpy(to, q.u.part.data, q.u.part.len);
			to[q.u.part.len] = 0;
			pthread_mutex_unlock(&mu);
		}
		if ((busy && (m.h.type == AUDIOD_REQ_PATH || m.h.type == AUDIOD_REQ_OPEN)) ||
		        (no_midi && m.h.type == AUDIOD_REQ_OPEN && !q.u.open.slot && audiod_is_midi(paths[0]))) {
			refused++;
			bus_reply(ab, &m, -EBUSY, NULL, 0);
			continue;
		}
		/* As with a MIDI file that can't be read: the song before plays on. */
		if (m.h.type == AUDIOD_REQ_OPEN &&
		        (refuse || (q.u.open.slot < 2 && strstr(paths[q.u.open.slot], "bad")))) {
			sleep_ms(refuse ? 0 : 20);
			bus_reply(ab, &m, -EIO, NULL, 0);
			continue;
		}
		if (m.h.type == AUDIOD_REQ_OPEN && q.u.open.slot == 0) {
			started_at = q.u.open.start_ms;
			sleep_ms(100);
			new_track();
		} else if (m.h.type == AUDIOD_REQ_OPEN) {
			preloads++;
		} else if (m.h.type == AUDIOD_REQ_STOP) {
			stops++;
			stop();
		}
		st.track = now_open();
		st.state = st.track ? AUDIOD_PLAYING : AUDIOD_STOPPED;
		st.position_ms = at_ms;
		st.flags = (flagged ? AUDIOD_FLAG_BUSY : 0) | (no_midi ? AUDIOD_FLAG_NO_MIDI : 0);
		bus_reply(ab, &m, 0, &st, sizeof(st));
	}
	return NULL;
}

/* The track ends and the preloaded one goes on. */
static void end_gapless(void) {
	struct audiod_msg m = {.u.end = {.track = now_open(), .next_started = 1}};
	bus_publish(ab, BUS_TOPIC_PLAYBACK, AUDIOD_EVT_END, &m, sizeof(m.u.end));
	new_track();
}

/* --- mediad --------------------------------------------------------------------------------- */

static struct bus *client;
static char root[256], cache[256];

static struct mediad_msg call(uint16_t type, struct mediad_msg q) {
	struct bus_msg r;
	struct mediad_msg out = {0};
	q.type = type;
	int n = bus_call(client, BUS_EP_MEDIAD, type, &q, sizeof(q), &r, 5000);
	CHECK(n >= 0);
	if (n >= 0)
		memcpy(&out, r.data, sizeof(out));
	return out;
}

static struct mediad_msg ask(uint16_t type) {
	return call(type, (struct mediad_msg){0});
}

/* Waits up to 3 s for the queue's state and place. */
static bool reaches(uint8_t state, uint32_t pos) {
	for (int i = 0; i < 60; i++) {
		struct mediad_msg n = ask(MEDIAD_REQ_NOW);
		if (n.u.now.state == state && n.u.now.pos == pos)
			return true;
		sleep_ms(50);
	}
	return false;
}

static void play_from(uint32_t pos) {
	struct mediad_msg q = {.u.query = {.view = MDX_V_SONGS, .parent = MDX_NONE, .offset = pos}};
	CHECK(call(MEDIAD_REQ_QUEUE_SET, q).status == 0);
	CHECK(reaches(MEDIAD_PLAYING, pos));
	sleep_ms(300); /* its events are read */
}

struct file {
	char data[4096];
	size_t n;
};

/* The newer of the state's two files, by the number before the sum at its end. */
static struct file saved(void) {
	struct file s[2] = {0};
	uint32_t seq[2] = {0};
	for (int i = 0; i < 2; i++) {
		char path[300];
		snprintf(path, sizeof(path), "%s/queue.state%s", cache, i ? "2" : "");
		FILE *f = fopen(path, "rb");
		if (!f)
			continue;
		s[i].n = fread(s[i].data, 1, sizeof(s[i].data), f);
		fclose(f);
		if (s[i].n > 8)
			memcpy(&seq[i], s[i].data + s[i].n - 8, 4);
	}
	return s[seq[1] > seq[0]];
}

/* Waits for it up to 3 s: the write has a thread of its own. */
static bool saved_song(unsigned i) {
	char name[20];
	snprintf(name, sizeof(name), "s%02u.mp3", i);
	size_t k = strlen(name);
	for (int t = 0; t < 60; t++) {
		struct file s = saved();
		for (size_t at = 0; at + k <= s.n; at++)
			if (!memcmp(s.data + at, name, k))
				return true;
		sleep_ms(50);
	}
	return false;
}

static void test_two_nexts(void) {
	play_from(0);
	uint32_t before = now_open();
	/* The second is asked while audiod opens the first: that one's TRACK event comes late. */
	ask(MEDIAD_REQ_NEXT);
	ask(MEDIAD_REQ_NEXT);
	for (int i = 0; i < 60 && now_open() - before < 2; i++)
		sleep_ms(50);
	CHECK(now_open() - before >= 2);
	CHECK(reaches(MEDIAD_PLAYING, 2));
	unsigned had = preloads;
	for (int i = 0; i < 30 && preloads == had; i++)
		sleep_ms(50);
	CHECK(preloads > had || had > 1);
	end_gapless();
	CHECK(reaches(MEDIAD_PLAYING, 3));
	/* Its TRACK event was followed: the queue still moves with it. */
	sleep_ms(300);
	end_gapless();
	CHECK(reaches(MEDIAD_PLAYING, 4));
	sleep_ms(300);
	new_track(); /* another client's */
	CHECK(reaches(MEDIAD_STOPPED, 4));
}

static void test_saves(void) {
	play_from(0);
	sleep_ms(SAVE_EVERY_MS);
	end_gapless();
	CHECK(reaches(MEDIAD_PLAYING, 1));
	sleep_ms(300);
	state_event(AUDIOD_PLAYING, now_open(), 1000);
	sleep_ms(SAVE_EVERY_MS);
	CHECK(saved_song(1));
	/* Again while the same song plays, though not at every report. */
	struct file a = saved();
	state_event(AUDIOD_PLAYING, now_open(), 2000);
	sleep_ms(200);
	unsigned changes = 0;
	time_t from = time(NULL);
	for (uint32_t ms = 3000; ms < 23000; ms += 1000) {
		state_event(AUDIOD_PLAYING, now_open(), ms);
		sleep_ms(SAVE_EVERY_MS / 10);
		struct file b = saved();
		changes += memcmp(&a, &b, sizeof(a)) != 0;
		a = b;
	}
	CHECK(changes >= 1 && changes <= 2 + (unsigned)(time(NULL) - from) * 1000 / SAVE_EVERY_MS);
}

/* Switching off: the answer comes once the place is written. */
static void test_stop_for_off(void) {
	play_from(3);
	state_event(AUDIOD_PLAYING, now_open(), 4000);
	struct file before = saved();
	struct mediad_msg off = {.u.item.flag = MEDIAD_STOP_OFF};
	CHECK(call(MEDIAD_REQ_STOP, off).status == MEDIAD_EOK);
	struct file after = saved();
	CHECK(memcmp(&before, &after, sizeof(after)) != 0);
	bool there = false;
	for (size_t at = 0; at + 7 <= after.n; at++)
		there |= !memcmp(after.data + at, "s03.mp3", 7);
	CHECK(there);
}

/* Song after song: nothing is written until the keys rest. */
static void test_saves_when_quiet(void) {
	play_from(0);
	sleep_ms(SAVE_EVERY_MS + SAVE_QUIET_MS);
	struct file a = saved();
	unsigned changes = 0;
	for (int i = 0; i < 12; i++) {
		ask(i & 1 ? MEDIAD_REQ_PREV : MEDIAD_REQ_NEXT);
		sleep_ms(SAVE_QUIET_MS / 4);
		struct file b = saved();
		changes += memcmp(&a, &b, sizeof(a)) != 0;
		a = b;
	}
	CHECK(changes == 0);
	ask(MEDIAD_REQ_NEXT);
	CHECK(saved_song(1));
}

static void test_stopped_elsewhere(void) {
	play_from(2);
	state_event(AUDIOD_PLAYING, now_open(), 54321);
	sleep_ms(200);
	/* A stop from before the track was opened: audiod still has it. */
	state_event(AUDIOD_STOPPED, 0, 0);
	sleep_ms(300);
	struct mediad_msg n = ask(MEDIAD_REQ_NOW);
	CHECK(n.u.now.state == MEDIAD_PLAYING && n.u.now.pos == 2);
	stop();
	CHECK(reaches(MEDIAD_STOPPED, 2));
	n = ask(MEDIAD_REQ_NOW);
	CHECK(n.u.now.position_ms == 54321);
	CHECK(saved_song(2));
	/* Another client's file, then its stop: neither is the queue's. */
	play_from(1);
	state_event(AUDIOD_PLAYING, now_open(), 7000);
	sleep_ms(200);
	new_track();
	CHECK(reaches(MEDIAD_STOPPED, 1));
	n = ask(MEDIAD_REQ_NOW);
	CHECK(n.u.now.position_ms == 7000);
	CHECK(saved_song(1));
	stop();
	sleep_ms(300);
	n = ask(MEDIAD_REQ_NOW);
	CHECK(n.u.now.state == MEDIAD_STOPPED && n.u.now.pos == 1 && n.u.now.position_ms == 7000);
}

static _Atomic bool ui_works;

static bool ui_busy(void) {
	return ui_works;
}

/* A scan lets the UI read its folder first; requests are answered meanwhile. */
static void test_scan_waits(void) {
	ui_works = true;
	ask(MEDIAD_REQ_RESCAN);
	sleep_ms(500);
	CHECK(ask(MEDIAD_REQ_STATUS).u.status.scanning);
	ui_works = false;
	for (int i = 0; i < 60 && ask(MEDIAD_REQ_STATUS).u.status.scanning; i++)
		sleep_ms(50);
	CHECK(!ask(MEDIAD_REQ_STATUS).u.status.scanning);
}

static bool card_in_use(void) {
	return card_used;
}

static void storage_event(uint16_t type, uint8_t state) {
	struct storaged_card card = {.state = state};
	bus_publish(ab, BUS_TOPIC_STORAGE, type, &card, sizeof(card));
	sleep_ms(400);
}

static void test_card_leaves(void) {
	/* The queue's song isn't on the card, whoever has a file there open. */
	play_from(0);
	card_used = true;
	unsigned had = stops;
	storage_event(STORAGED_EVT_LEAVING, STORAGED_USB);
	CHECK(stops == had && now_open());
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	/* Another client's song. */
	new_track();
	CHECK(reaches(MEDIAD_STOPPED, 0));
	card_used = false;
	storage_event(STORAGED_EVT_LEAVING, STORAGED_USB);
	CHECK(stops == had && now_open());
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	card_used = true;
	storage_event(STORAGED_EVT_LEAVING, STORAGED_USB);
	for (int i = 0; i < 60 && now_open(); i++)
		sleep_ms(50);
	CHECK(stops == had + 1 && !now_open());
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	/* Nothing open in audiod: the file is an app's. */
	storage_event(STORAGED_EVT_LEAVING, STORAGED_USB);
	CHECK(stops == had + 1);
}

/* A waiting preload of a song on the card isn't opened once the card leaves. */
static void test_preload_leaves(void) {
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	frozen = real_ms();
	play_from(CARD - 1);
	unsigned had = preloads;
	storage_event(STORAGED_EVT_LEAVING, STORAGED_USB);
	skew += 60000;
	ask(MEDIAD_REQ_STATUS);
	ask(MEDIAD_REQ_STATUS);
	CHECK(preloads == had);
	frozen = 0;
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
}

static void test_clear(void) {
	play_from(0);
	unsigned had = stops;
	new_track(); /* another client's */
	CHECK(reaches(MEDIAD_STOPPED, 0));
	ask(MEDIAD_REQ_QUEUE_CLEAR);
	CHECK(ask(MEDIAD_REQ_NOW).u.now.len == 0);
	CHECK(stops == had && now_open());
	play_from(0);
	ask(MEDIAD_REQ_QUEUE_CLEAR);
	CHECK(ask(MEDIAD_REQ_NOW).u.now.len == 0);
	CHECK(stops == had + 1 && !now_open());
}

static void test_open_fails(void) {
	play_from(0);
	refuse = true;
	ask(MEDIAD_REQ_NEXT);
	CHECK(reaches(MEDIAD_STOPPED, SONGS - 1));
	CHECK(!now_open());
	refuse = false;
}

static bool stays(uint32_t pos, uint32_t ms) {
	if (!reaches(MEDIAD_STOPPED, pos))
		return false;
	sleep_ms(400);
	struct mediad_msg n = ask(MEDIAD_REQ_NOW);
	return n.u.now.state == MEDIAD_STOPPED && n.u.now.pos == pos && n.u.now.position_ms == ms;
}

/* A call, a ringing alarm or a recording has the sound: no song failed, and the queue waits. */
static void test_sound_busy(void) {
	static const uint16_t steps[] = {MEDIAD_REQ_PLAY, MEDIAD_REQ_NEXT, MEDIAD_REQ_PREV,
	        MEDIAD_REQ_QUEUE_JUMP, MEDIAD_REQ_QUEUE_SET, MEDIAD_REQ_PLAY_FILE};
	play_from(2);
	state_event(AUDIOD_PLAYING, now_open(), 5000);
	sleep_ms(200);
	stop();
	CHECK(reaches(MEDIAD_STOPPED, 2));
	busy = flagged = true;
	unsigned had = refused;
	for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
		struct mediad_msg q = {.u.item.id = 6};
		if (steps[i] == MEDIAD_REQ_QUEUE_SET)
			q = (struct mediad_msg){.u.query = {.view = MDX_V_SONGS, .parent = MDX_NONE}};
		CHECK(call(steps[i], q).status == MEDIAD_ESOUND);
	}
	CHECK(stays(2, 5000) && refused == had);
	/* It became busy after mediad had asked. */
	flagged = false;
	CHECK(ask(MEDIAD_REQ_PLAY).status == MEDIAD_EOK);
	CHECK(stays(2, 5000) && refused == had + 1);
	ask(MEDIAD_REQ_NEXT);
	CHECK(stays(3, 0));
	busy = false;
	CHECK(ask(MEDIAD_REQ_PLAY).status == MEDIAD_EOK);
	CHECK(reaches(MEDIAD_PLAYING, 3));
	/* Between songs: neither the preload nor the next song gets in. */
	play_from(2);
	busy = true;
	had = refused;
	for (int i = 0; i < 30 && refused == had; i++)
		sleep_ms(50);
	struct audiod_msg end = {.u.end.track = now_open()};
	bus_publish(ab, BUS_TOPIC_PLAYBACK, AUDIOD_EVT_END, &end, sizeof(end.u.end));
	CHECK(stays(3, 0));
	busy = false;
	CHECK(ask(MEDIAD_REQ_PLAY).status == MEDIAD_EOK);
	CHECK(reaches(MEDIAD_PLAYING, 3));
}

static bool tracks(unsigned n) {
	for (int i = 0; i < 400; i++) {
		struct mediad_msg s = ask(MEDIAD_REQ_STATUS);
		if (s.u.status.tracks == n && !s.u.status.scanning)
			return true;
		sleep_ms(50);
	}
	return false;
}

static void test_card_drops(void) {
	char away[sizeof(MEDIAD_ROOT_CARD) + 8];
	snprintf(away, sizeof(away), "%s-away", MEDIAD_ROOT_CARD);
	play_from(1);
	stop();
	CHECK(reaches(MEDIAD_STOPPED, 1));
	CHECK(tracks(SONGS));
	uint32_t before = ask(MEDIAD_REQ_STATUS).u.status.generation;
	frozen = real_ms();
	CHECK(rename(MEDIAD_ROOT_CARD, away) == 0);
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	ask(MEDIAD_REQ_RESCAN);
	sleep_ms(300);
	CHECK(ask(MEDIAD_REQ_STATUS).u.status.generation == before);
	/* The same card is back: scanned at once, and the queue is whole. */
	CHECK(rename(away, MEDIAD_ROOT_CARD) == 0);
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	for (int i = 0; i < 400 && ask(MEDIAD_REQ_STATUS).u.status.generation == before; i++)
		sleep_ms(50);
	CHECK(ask(MEDIAD_REQ_STATUS).u.status.generation != before);
	CHECK(tracks(SONGS));
	struct mediad_msg n = ask(MEDIAD_REQ_NOW);
	CHECK(n.u.now.len == SONGS && n.u.now.pos == 1);
	/* It stays out: its songs go. */
	CHECK(rename(MEDIAD_ROOT_CARD, away) == 0);
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	CHECK(tracks(SONGS));
	skew += 19000;
	ask(MEDIAD_REQ_STATUS);
	CHECK(tracks(SONGS));
	skew += 1000;
	CHECK(tracks(CARD));
	CHECK(ask(MEDIAD_REQ_NOW).u.now.len == CARD);
	frozen = 0;
	CHECK(rename(away, MEDIAD_ROOT_CARD) == 0);
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	CHECK(tracks(SONGS));
}

/* audiod can't read on: an error, and once the sound before it is out, the end. */
static void read_fails(void) {
	struct audiod_msg m = {.u.error = {.error = -EIO, .track = now_open(), .source = AUDIOD_ERROR_FILE}};
	bus_publish(ab, BUS_TOPIC_PLAYBACK, AUDIOD_EVT_ERROR, &m, sizeof(m.u.error));
	m = (struct audiod_msg){.u.end.track = now_open()};
	bus_publish(ab, BUS_TOPIC_PLAYBACK, AUDIOD_EVT_END, &m, sizeof(m.u.end));
}

static bool stands(uint32_t pos, uint32_t ms) {
	if (!reaches(MEDIAD_STOPPED, pos))
		return false;
	struct mediad_msg n = ask(MEDIAD_REQ_NOW);
	return n.u.now.len == SONGS && n.u.now.position_ms == ms;
}

static bool plays_on(uint32_t pos, uint32_t ms) {
	ask(MEDIAD_REQ_PLAY);
	bool on = reaches(MEDIAD_PLAYING, pos) && started_at == ms;
	sleep_ms(300);
	return on;
}

static void play_card(uint32_t ms) {
	play_from(CARD);
	state_event(AUDIOD_PLAYING, now_open(), at_ms = ms);
	sleep_ms(200);
}

/* The queue waits where it was for a card that was pulled. */
static void test_card_pulled(void) {
	char away[sizeof(MEDIAD_ROOT_CARD) + 8];
	snprintf(away, sizeof(away), "%s-away", MEDIAD_ROOT_CARD);

	/* storaged tells first. */
	play_card(41000);
	CHECK(rename(MEDIAD_ROOT_CARD, away) == 0);
	refuse = true;
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	CHECK(stands(CARD, 41000) && !now_open());
	/* Play without the card. */
	ask(MEDIAD_REQ_PLAY);
	sleep_ms(300);
	CHECK(stands(CARD, 41000));
	refuse = false;
	CHECK(rename(away, MEDIAD_ROOT_CARD) == 0);
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	CHECK(tracks(SONGS));
	CHECK(plays_on(CARD, 41000));

	/* The song fails first, the card's folder gone. */
	play_card(30000);
	CHECK(rename(MEDIAD_ROOT_CARD, away) == 0);
	refuse = true;
	read_fails();
	CHECK(stands(CARD, 30000));
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	CHECK(stands(CARD, 30000));
	CHECK(rename(away, MEDIAD_ROOT_CARD) == 0);
	refuse = false;
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	CHECK(tracks(SONGS));

	/* Every song fails before the card's folder is gone. */
	play_card(20000);
	refuse = true;
	read_fails();
	CHECK(reaches(MEDIAD_STOPPED, SONGS - 1));
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	CHECK(stands(CARD, 20000));
	refuse = false;
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	CHECK(tracks(SONGS));

	/* One damaged song on a card that is there is skipped, and stays behind. */
	play_card(10000);
	at_ms = 0;
	read_fails();
	CHECK(reaches(MEDIAD_PLAYING, CARD + 1));
	sleep_ms(300);
	state_event(AUDIOD_PLAYING, now_open(), at_ms = 5000);
	sleep_ms(200);
	refuse = true;
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	CHECK(stands(CARD + 1, 5000));
	refuse = false;
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	CHECK(tracks(SONGS));

	/* Out for so long that its songs leave the queue: it comes back with the card. */
	play_card(50000);
	CHECK(rename(MEDIAD_ROOT_CARD, away) == 0);
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	skew += 20000;
	CHECK(tracks(CARD));
	CHECK(ask(MEDIAD_REQ_NOW).u.now.len == CARD);
	CHECK(rename(away, MEDIAD_ROOT_CARD) == 0);
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	CHECK(tracks(SONGS));
	CHECK(stands(CARD, 50000));
	CHECK(plays_on(CARD, 50000));

	/* Another card at once, without them: the queue waits for its own. */
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	CHECK(rename(MEDIAD_ROOT_CARD, away) == 0 && mkdir(MEDIAD_ROOT_CARD, 0755) == 0);
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	CHECK(tracks(CARD));
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	CHECK(rmdir(MEDIAD_ROOT_CARD) == 0 && rename(away, MEDIAD_ROOT_CARD) == 0);
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	CHECK(tracks(SONGS));
	CHECK(stands(CARD, 50000));

	/* Not if something else was played meanwhile. */
	CHECK(rename(MEDIAD_ROOT_CARD, away) == 0);
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	skew += 20000;
	CHECK(tracks(CARD));
	at_ms = 0;
	play_from(2);
	CHECK(rename(away, MEDIAD_ROOT_CARD) == 0);
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	CHECK(tracks(SONGS));
	struct mediad_msg n = ask(MEDIAD_REQ_NOW);
	CHECK(n.u.now.len == CARD && n.u.now.pos == 2 && n.u.now.state == MEDIAD_PLAYING);
}

static struct mediad_msg play_file(const char *path) {
	size_t n = strlen(path);
	for (size_t at = 0; at < n; at += MEDIAD_PART_MAX) {
		struct mediad_msg q = {.u.part.offset = (uint32_t)at};
		memcpy(q.u.part.text, path + at, n - at < MEDIAD_PART_MAX ? n - at : MEDIAD_PART_MAX);
		CHECK(call(MEDIAD_REQ_PATH, q).status == 0);
	}
	return call(MEDIAD_REQ_PLAY_FILE, (struct mediad_msg){.u.item.id = mdx_path_hash(path, MDX_HASH_INIT)});
}

static bool opened(const char *name) {
	for (int i = 0; i < 100; i++) {
		pthread_mutex_lock(&mu);
		const char *slash = strrchr(paths[0], '/');
		bool there = slash && !strcmp(slash + 1, name) && cur;
		pthread_mutex_unlock(&mu);
		if (there)
			return true;
		sleep_ms(50);
	}
	return false;
}

static void put_file(const char *dir, const char *name) {
	char path[600];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	FILE *f = fopen(path, "w");
	CHECK(f != NULL);
	if (f)
		fclose(f);
}

#define BAD 60

/* A folder outside the library: files that can't be opened are passed over, and mediad answers
 * meanwhile. */
static void test_folder(const char *work) {
	char dir[300], path[600], name[32];
	snprintf(dir, sizeof(dir), "%s/folder", work);
	mkdir(dir, 0755);
	put_file(dir, "a.mp3");
	put_file(dir, "b.mid");
	put_file(dir, "z.mp3");
	put_file(dir, "z.txt");
	for (int i = 0; i < BAD; i++) {
		snprintf(name, sizeof(name), "c-bad%02d.mp3", i);
		put_file(dir, name);
	}
	at_ms = 0;
	snprintf(path, sizeof(path), "%s/a.mp3", dir);
	struct mediad_msg r = play_file(path);
	CHECK(r.status == 0 && mediad_is_file(r.u.now.track));
	/* Asked before the folder can be read. */
	ask(MEDIAD_REQ_NEXT);
	CHECK(opened("b.mid"));
	CHECK(reaches(MEDIAD_PLAYING, 1));
	CHECK(ask(MEDIAD_REQ_NOW).u.now.len == BAD + 3);
	sleep_ms(300);
	ask(MEDIAD_REQ_NEXT);
	long long worst = 0, from = real_ms();
	while (real_ms() - from < 600) {
		long long t = real_ms();
		ask(MEDIAD_REQ_STATUS);
		if (real_ms() - t > worst)
			worst = real_ms() - t;
	}
	CHECK(worst < 500); /* all of them take 1200 ms */
	CHECK(opened("z.mp3"));
	CHECK(reaches(MEDIAD_PLAYING, BAD + 2));
	/* Parts of another path than the one asked for. */
	CHECK(call(MEDIAD_REQ_PLAY_FILE, (struct mediad_msg){.u.item.id = 1}).status != 0);
	CHECK(ask(MEDIAD_REQ_NOW).u.now.len == BAD + 3);
	/* A library view takes the folder's place. */
	play_from(2);
	CHECK(ask(MEDIAD_REQ_NOW).u.now.len == SONGS);
}

/* A recording that mixes in what plays can't have a MIDI file: whoever starts one is told, and the queue
 * waits at it. */
static void test_no_midi(const char *work) {
	char dir[300], path[600];
	snprintf(dir, sizeof(dir), "%s/midi", work);
	mkdir(dir, 0755);
	put_file(dir, "a.mp3");
	put_file(dir, "b.mid");
	put_file(dir, "c.mp3");
	at_ms = 0;
	no_midi = true;
	unsigned had = refused;
	snprintf(path, sizeof(path), "%s/b.mid", dir);
	CHECK(play_file(path).status == MEDIAD_ESOUND);
	CHECK(reaches(MEDIAD_STOPPED, 1));
	CHECK(refused == had + 1 && !now_open());
	CHECK(ask(MEDIAD_REQ_PLAY).status == MEDIAD_ESOUND);
	snprintf(path, sizeof(path), "%s/a.mp3", dir);
	CHECK(play_file(path).status == MEDIAD_EOK);
	CHECK(reaches(MEDIAD_PLAYING, 0));
	for (int i = 0; i < 60 && ask(MEDIAD_REQ_NOW).u.now.len != 3; i++)
		sleep_ms(50);
	sleep_ms(300);
	CHECK(ask(MEDIAD_REQ_NEXT).status == MEDIAD_ESOUND);
	CHECK(reaches(MEDIAD_STOPPED, 1));
	CHECK(ask(MEDIAD_REQ_NEXT).status == MEDIAD_EOK);
	CHECK(opened("c.mp3") && reaches(MEDIAD_PLAYING, 2));
	no_midi = false;
	CHECK(ask(MEDIAD_REQ_PREV).status == MEDIAD_EOK);
	CHECK(opened("b.mid") && reaches(MEDIAD_PLAYING, 1));
}

/* The card's folder is the queue when the card is pulled. */
static void test_folder_pulled(void) {
	char away[sizeof(MEDIAD_ROOT_CARD) + 8], path[300], name[16];
	snprintf(away, sizeof(away), "%s-away", MEDIAD_ROOT_CARD);
	snprintf(name, sizeof(name), "s%02u.mp3", CARD + 1);
	snprintf(path, sizeof(path), "%s/%s", MEDIAD_ROOT_CARD, name);
	CHECK(play_file(path).status == 0);
	CHECK(opened(name) && reaches(MEDIAD_PLAYING, 1));
	sleep_ms(300);
	state_event(AUDIOD_PLAYING, now_open(), at_ms = 12000);
	sleep_ms(200);
	CHECK(rename(MEDIAD_ROOT_CARD, away) == 0);
	refuse = true;
	read_fails();
	storage_event(STORAGED_EVT_REMOVED, STORAGED_NONE);
	CHECK(reaches(MEDIAD_STOPPED, 1));
	skew += 20000;
	CHECK(tracks(CARD));
	struct mediad_msg n = ask(MEDIAD_REQ_NOW);
	CHECK(n.u.now.len == SONGS - CARD && n.u.now.pos == 1 && n.u.now.position_ms == 12000);
	refuse = false;
	CHECK(rename(away, MEDIAD_ROOT_CARD) == 0);
	storage_event(STORAGED_EVT_MOUNTED, STORAGED_MOUNTED);
	CHECK(tracks(SONGS));
	CHECK(plays_on(1, 12000));
	CHECK(ask(MEDIAD_REQ_NOW).u.now.len == SONGS - CARD);
}

int main(int argc, char **argv) {
	pthread_t thread;
	char path[300], prefix[24];

	if (argc != 2) {
		fprintf(stderr, "usage: test_daemon WORKDIR\n");
		return 2;
	}
	mkdir(argv[1], 0755);
	snprintf(root, sizeof(root), "%s/music", argv[1]);
	snprintf(cache, sizeof(cache), "%s/cache", argv[1]);
	mkdir(root, 0755);
	mkdir(cache, 0755);
	/* A run that was stopped in test_card_drops() leaves the card's folder under its other name. */
	for (unsigned i = CARD; i < SONGS; i++) {
		snprintf(path, sizeof(path), "%s-away/s%02u.mp3", MEDIAD_ROOT_CARD, i);
		unlink(path);
	}
	rmdir(MEDIAD_ROOT_CARD "-away");
	mkdir(MEDIAD_ROOT_CARD, 0755);
	static const char *const old[] = {"library.idx", "queue.m3u8", "queue.state", "queue.state2"};
	for (size_t i = 0; i < sizeof(old) / sizeof(old[0]); i++) {
		snprintf(path, sizeof(path), "%s/%s", cache, old[i]);
		unlink(path);
	}
	for (unsigned i = 0; i < SONGS; i++) {
		snprintf(path, sizeof(path), "%s/s%02u.mp3", i >= CARD ? MEDIAD_ROOT_CARD : root, i);
		FILE *f = fopen(path, "w");
		CHECK(f != NULL);
		if (f)
			fclose(f);
	}
	snprintf(prefix, sizeof(prefix), "/fw89d%d.", (int)getpid());
	bus_set_prefix(prefix);
	ab = bus_open(BUS_EP_AUDIOD, 8);
	client = bus_open(BUS_EP_TEST0, 8);
	CHECK(ab && client);
	if (!ab || !client)
		return 1;
	pthread_create(&thread, NULL, audiod_main, NULL);
	struct mediad_daemon_config cfg = {.roots = {MEDIAD_ROOT_CARD, root}, .cache_dir = cache, .playlist_dir = root,
	        .settings_dir = cache, .card_in_use = card_in_use, .ui_busy = ui_busy};
	CHECK(mediad_start(&cfg) == 0);
	for (int i = 0; i < 60 && ask(MEDIAD_REQ_STATUS).u.status.tracks != SONGS; i++)
		sleep_ms(50);
	if (!failures) {
		test_two_nexts();
		test_saves();
		test_saves_when_quiet();
		test_stop_for_off();
		test_scan_waits();
		test_stopped_elsewhere();
		test_card_leaves();
		test_preload_leaves();
		test_clear();
		test_open_fails();
		test_sound_busy();
		test_card_drops();
		test_card_pulled();
		test_folder(argv[1]);
		test_no_midi(argv[1]);
		test_folder_pulled();
	}
	mediad_stop();
	quit = true;
	pthread_join(thread, NULL);
	bus_close(ab);
	bus_close(client);
	if (failures)
		fprintf(stderr, "%d check(s) failed\n", failures);
	return failures ? 1 : 0;
}
