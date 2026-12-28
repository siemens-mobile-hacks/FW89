/* SPDX-License-Identifier: MIT */
#include "remote.h"
#include "speaker.h"
#include <platform/bluetooth.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <text/text.h>
#include <time.h>

enum {
	ANSWER_MS = 500, /* the player sets the sender's level within this time */
	/* Android sends the level it remembers for this speaker as soon as it has registered. The
	 * phone's own is to stay: until then a level is answered with the phone's. */
	KEEP_MS = 2000,
	SEEK_MS = 2000, /* a held key counts as let go after this, as AVRCP has it */
	POSITION_S = 10,
};

static atomic_uint player; /* the player's level, told by its thread */
static atomic_bool linked;
static struct {
	bool known;      /* the sender has registered on this link */
	bool armed;      /* and waits for a change */
	bool correct;    /* it believes in a level that wasn't taken */
	bool setting;    /* its level is on the way to the player */
	uint8_t label, told;
	uint8_t asked;   /* the sender's last level, more exact than the player's */
	uint32_t keep_until, set_until;
} volume;

/* What the phone asks the sender. A notification is asked for again after each change. */
enum {
	STATUS,
	TRACK,
	POSITION,
	SONG,
	TIMES,
	QUESTIONS
};
static const uint8_t events[] = {
        [STATUS] = STATUS_CHANGED, [TRACK] = TRACK_CHANGED, [POSITION] = POSITION_CHANGED};
struct question {
	enum {
		ASK,
		ASKED,
		ANSWERED,
		REFUSED
	} state;
	uint8_t label;
};

/* The sender's player. The worker's, but for the atomics and what the lock guards. */
static struct {
	struct question ask[QUESTIONS];
	bool known, plays; /* as it told */
	bool streams;
	bool held;         /* paused because audiod paused */
	bool more;         /* the next part of its answer about the song */
	bool news;
	uint8_t label;
	uint8_t release;   /* the key whose press has gone out */
	uint8_t seeking;
	uint32_t seek_until;
	unsigned turned_away; /* questions in a row that its change of players ended */
	int shown;
} sender = {.shown = -1};
/* An answer about the song, in up to several parts that end anywhere. */
static struct {
	uint8_t head[8], attributes;
	unsigned filled, left, kept;
	bool counted;
	char value[BT_SENDER_TEXT];
	struct bt_sender song;
} parse;
static struct bt_sender song = {.seeks = true}; /* under the lock */
static uint32_t position_at;
static atomic_bool reachable, in_charge;
static atomic_uint feed_track, output_track;
static atomic_int output_state;
static atomic_bool playing;
static atomic_int output_event = -1; /* the last of audiod's that the worker hasn't seen */
static void (*sender_changed)(void);
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t keys[4];
static unsigned key_count;

static uint32_t now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec * 1000u + t.tv_nsec / 1000000u;
}

static bool before(uint32_t deadline) {
	return (int32_t)(deadline - now_ms()) > 0;
}

void bt_volume_level(unsigned level) {
	atomic_store(&player, level);
	if (atomic_load(&linked))
		platform_bt_kick();
}

/* Only zero is silent. */
static unsigned level_of(unsigned absolute) {
	unsigned level = player_level(absolute);
	return absolute && !level ? 1 : level;
}

/* The sender gets its own number back while the player has the level that it stands for. Rounded
 * to the player's steps it would move the sender's slider. */
static unsigned present(void) {
	unsigned level = atomic_load(&player);
	bool same = level_of(volume.asked) == level;
	if (same || !before(volume.set_until))
		volume.setting = false;
	return same || volume.setting ? volume.asked : absolute_level(level);
}

int bt_sender_state(void) {
	return atomic_load(&in_charge) ? atomic_load(&playing) : -1;
}

void bt_sender_handler(void (*changed)(void)) {
	sender_changed = changed;
}

static void announce(void) {
	atomic_store(&playing, sender.known ? sender.plays : sender.streams);
	int now = bt_sender_state();
	if (now == sender.shown && !sender.news)
		return;
	sender.shown = now;
	sender.news = false;
	if (sender_changed)
		sender_changed();
}

int bt_sender_key(enum bt_media_key key) {
	int err = 0;
	pthread_mutex_lock(&lock);
	if (!atomic_load(&reachable))
		err = -ENOTCONN;
	else if (key_count == sizeof(keys))
		err = -EAGAIN;
	else
		keys[key_count++] = key;
	pthread_mutex_unlock(&lock);
	if (!err)
		platform_bt_kick();
	return err;
}

void bt_sender_took(uint32_t track) {
	atomic_store(&feed_track, track);
	atomic_store(&output_event, -1);
	atomic_store(&in_charge, true);
	sender.held = false;
	sender.news = true;
}

/* A song that waits here takes the keys only when it plays, under the number that it has. */
void remote_started(void) {
	pthread_mutex_lock(&lock);
	song.connected = true;
	pthread_mutex_unlock(&lock);
	atomic_store(&feed_track, atomic_load(&output_track) - 1);
	atomic_store(&in_charge, atomic_load(&output_state) != BT_OUTPUT_PLAYING);
	sender.news = true;
	announce();
}

void bt_sender_lost(uint32_t track) {
	if ((int32_t)(track - atomic_load(&feed_track)) > 0)
		atomic_store(&in_charge, false);
}

void bt_sender_output(uint32_t track, enum bt_output state) {
	atomic_store(&output_track, track);
	atomic_store(&output_state, state);
	if (track != atomic_load(&feed_track))
		return;
	/* The rest of a held feed that goes on can end at once. */
	if (state == BT_OUTPUT_STOPPED && atomic_load(&output_event) == BT_OUTPUT_PLAYING)
		return;
	atomic_store(&output_event, state);
	if (atomic_load(&reachable))
		platform_bt_kick();
}

void remote_stream(bool on) {
	sender.streams = on;
	announce();
}

void remote_outdone(void) {
	if (sender.known ? sender.plays : sender.streams)
		bt_sender_key(BT_PAUSE);
}

/* A sender that doesn't tell its state may not take keys either: its sound then goes on after the
 * phone's, as it would without a remote control. */
static void follow_output(void) {
	int state = atomic_exchange(&output_event, -1);
	if (state == BT_OUTPUT_PAUSED && !sender.held && sender.known && sender.plays) {
		sender.held = !bt_sender_key(BT_PAUSE);
		if (sender.held)
			speaker_hold();
	} else if ((state == BT_OUTPUT_PLAYING || state == BT_OUTPUT_STOPPED) && sender.held) {
		sender.held = false;
		if (state == BT_OUTPUT_PLAYING)
			bt_sender_key(BT_PLAY);
	}
}

/* Not one that waits for an answer: a notification can wait for hours. */
static uint8_t new_label(void) {
	for (;;) {
		uint8_t label = sender.label++ & 15;
		bool used = false;
		for (unsigned i = 0; i < QUESTIONS; i++)
			used |= sender.ask[i].state == ASKED && sender.ask[i].label == label;
		if (!used)
			return label;
	}
}

static unsigned next_key(void) {
	unsigned key = 0;
	if (sender.seeking && !before(sender.seek_until))
		return BT_SEEK_END;
	pthread_mutex_lock(&lock);
	if (key_count) {
		key = keys[0];
		memmove(keys, keys + 1, --key_count);
	}
	pthread_mutex_unlock(&lock);
	return key;
}

static int send_key(uint8_t *out) {
	unsigned key = sender.release;
	sender.release = 0;
	if (!key) {
		key = next_key();
		if (!key || (key == BT_SEEK_END && !sender.seeking))
			return 0;
		if (key != sender.seeking)
			printf("bluetooth: key %02x to the sender\n",
			        key == BT_SEEK_END ? sender.seeking | 128 : key);
		if (key == BT_SEEK_END) {
			key = sender.seeking | 128;
			sender.seeking = 0;
			sender.ask[TIMES].state = ASK;
		} else if (key == BT_FORWARD || key == BT_REWIND) {
			sender.seeking = key;
			sender.seek_until = now_ms() + SEEK_MS;
		} else {
			sender.release = key | 128;
		}
		/* Its stream stays open for some seconds after a pause: no new Start then. */
		if (key == BT_PLAY)
			speaker_resume();
	}
	memcpy(out, (uint8_t[]){new_label() << 4, 0x11, 0x0e, CONTROL, 0x48, 0x7c, key, 0}, 8);
	return 8;
}

static int ask(uint8_t *out) {
	/* All but the cover: title, artist, album, number, count, genre, length. */
	static const uint8_t wanted[] = {0, 0, 0, 0, 0, 0, 0, 0, 7, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3,
	        0, 0, 0, 4, 0, 0, 0, 5, 0, 0, 0, 6, 0, 0, 0, 7};
	for (unsigned i = 0; i < QUESTIONS; i++) {
		struct question *q = &sender.ask[i];
		if (q->state != ASK)
			continue;
		q->label = new_label();
		q->state = ASKED;
		unsigned label = q->label << 4;
		if (i < sizeof(events))
			return avrcp_metadata(out, label, NOTIFY, REGISTER,
			        (uint8_t[]){events[i], 0, 0, 0, i == POSITION ? POSITION_S : 0}, 5);
		if (i == TIMES)
			return avrcp_metadata(out, label, INQUIRE, PLAY_STATUS, wanted, 0);
		if (sender.more) {
			sender.more = false;
			return avrcp_metadata(out, label, CONTROL, CONTINUE, (uint8_t[]){ATTRIBUTES}, 1);
		}
		memset(&parse, 0, sizeof(parse));
		return avrcp_metadata(out, label, INQUIRE, ATTRIBUTES, wanted, sizeof(wanted));
	}
	return 0;
}

static uint32_t position(void) {
	uint32_t at = song.position;
	if (song.plays && song.timed)
		at += now_ms() - position_at;
	return song.duration && at > song.duration ? song.duration : at;
}

void bt_sender_get(struct bt_sender *out) {
	pthread_mutex_lock(&lock);
	*out = song;
	out->position = position();
	pthread_mutex_unlock(&lock);
	out->plays = atomic_load(&playing);
	out->reachable = atomic_load(&reachable);
}

/* All ones: it doesn't know. */
static void sender_at(uint32_t ms) {
	enum {
		JUMP_MS = 1500
	}; /* less is only the clocks' drift */
	pthread_mutex_lock(&lock);
	bool timed = ms != UINT32_MAX;
	uint32_t shown = position();
	if (timed != song.timed || (timed && ms - shown + JUMP_MS > 2 * JUMP_MS))
		sender.news = true;
	song.timed = timed;
	song.position = timed ? ms : 0;
	position_at = now_ms();
	pthread_mutex_unlock(&lock);
}

static void sender_plays(unsigned status) {
	enum { FORWARD_SEEK = 3, REVERSE_SEEK };
	bool plays = status == PLAYING || status == FORWARD_SEEK || status == REVERSE_SEEK;
	if (!sender.known || plays != sender.plays) {
		printf("bluetooth: the sender %s\n", plays ? "plays" : "has paused");
		pthread_mutex_lock(&lock);
		song.position = position();
		position_at = now_ms();
		song.plays = plays;
		pthread_mutex_unlock(&lock);
		sender.ask[TIMES].state = ASK;
	}
	if (plays && sender.known && !sender.plays)
		speaker_resume();
	sender.known = true;
	sender.plays = plays;
}

static uint32_t word(const uint8_t *p) {
	return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static uint32_t number(void) {
	uint32_t n = 0;
	for (const char *p = parse.value; *p >= '0' && *p <= '9' && n < UINT32_MAX / 10 - 1; p++)
		n = n * 10 + (uint32_t)(*p - '0');
	return n;
}

static void attribute_done(void) {
	enum {
		ASCII = 3,
		UTF8 = 106
	};
	unsigned id = word(parse.head), charset = parse.head[4] << 8 | parse.head[5];
	struct bt_sender *to = &parse.song;
	char *texts[] = {to->title, to->artist, to->album, NULL, NULL, to->genre};
	parse.value[parse.kept] = 0;
	if (id >= 1 && id <= 6 && texts[id - 1]) {
		/* What Android says for a player that tells nothing. */
		if (!strcmp(parse.value, "Not Provided"))
			return;
		texts[id - 1][0] = 0;
		bool utf8 = charset == UTF8 || charset == ASCII;
		tx_append_utf8(utf8 ? TX_UTF8 : TX_LATIN1, (const uint8_t *)parse.value,
		        utf8 ? tx_utf8_truncate(parse.value, parse.kept, parse.kept) : parse.kept,
		        texts[id - 1], BT_SENDER_TEXT);
	} else if (id == 4) {
		to->number = number();
	} else if (id == 5) {
		to->count = number();
	} else if (id == 7) {
		to->duration = number();
	}
}

static void song_part(const uint8_t *p, size_t n) {
	size_t i = 0;
	if (n && !parse.counted) {
		parse.attributes = p[i++];
		parse.counted = true;
	}
	while (i < n && parse.attributes) {
		if (parse.filled < sizeof(parse.head)) {
			parse.head[parse.filled++] = p[i++];
			if (parse.filled < sizeof(parse.head))
				continue;
			parse.left = parse.head[6] << 8 | parse.head[7];
			parse.kept = 0;
		} else {
			if (parse.kept < sizeof(parse.value) - 1)
				parse.value[parse.kept++] = p[i];
			i++;
			parse.left--;
		}
		if (!parse.left) {
			attribute_done();
			parse.filled = 0;
			parse.attributes--;
		}
	}
}

static void song_done(void) {
	const struct bt_sender *got = &parse.song;
	pthread_mutex_lock(&lock);
	memcpy(song.title, got->title, sizeof(song.title));
	memcpy(song.artist, got->artist, sizeof(song.artist));
	memcpy(song.album, got->album, sizeof(song.album));
	memcpy(song.genre, got->genre, sizeof(song.genre));
	song.number = got->number;
	song.count = got->count;
	if (got->duration)
		song.duration = got->duration;
	pthread_mutex_unlock(&lock);
	sender.news = true;
}

/* A new song: the old one's text stays until the new one's is there, its times don't. */
static void song_changed(void) {
	pthread_mutex_lock(&lock);
	song.duration = 0;
	song.timed = false;
	pthread_mutex_unlock(&lock);
	sender.more = false;
	sender.ask[SONG].state = sender.ask[TIMES].state = ASK;
}

static void told(unsigned which, bool interim, const uint8_t *p, size_t n) {
	sender.turned_away = 0;
	if (!interim)
		sender.ask[which].state = ASK;
	if (which == TRACK && !interim)
		song_changed();
	else if (which == STATUS && n >= 1)
		sender_plays(p[0]);
	else if (which == POSITION && n >= 4)
		sender_at(word(p));
}

static void refuses(unsigned which, const uint8_t *p, size_t n) {
	enum {
		PLAYER_CHANGED = 0x16
	};
	bool again = which < sizeof(events) && n > AVRCP_HEADER && p[3] == REJECTED &&
	             p[13] == PLAYER_CHANGED && sender.turned_away++ < 2 * sizeof(events);
	sender.ask[which].state = again ? ASK : REFUSED;
	if (again)
		song_changed();
	else if (which == STATUS) {
		printf("bluetooth: the sender doesn't tell whether it plays\n");
		sender.known = false;
	}
}

static void key_answered(const uint8_t *p) {
	unsigned key = p[6] & 127;
	if (p[3] == ACCEPTED || (p[6] & 128))
		return;
	printf("bluetooth: the sender doesn't take key %02x\n", key);
	if (key == BT_FORWARD || key == BT_REWIND) {
		sender.seeking = 0;
		pthread_mutex_lock(&lock);
		song.seeks = false;
		pthread_mutex_unlock(&lock);
		sender.news = true;
	}
}

static void response(const uint8_t *p, size_t n) {
	if (n >= 8 && p[5] == 0x7c) {
		key_answered(p);
		announce();
		return;
	}
	unsigned i = 0;
	while (i < QUESTIONS && (sender.ask[i].state != ASKED || sender.ask[i].label != p[0] >> 4))
		i++;
	if (i == QUESTIONS)
		return;
	const uint8_t *param = p + AVRCP_HEADER;
	size_t size = n > AVRCP_HEADER ? n - AVRCP_HEADER : 0;
	if ((p[0] & 1) || n < AVRCP_HEADER || p[3] == UNKNOWN || p[3] == REJECTED) {
		refuses(i, p, n);
	} else if ((size_t)(p[11] << 8 | p[12]) > size) {
		sender.ask[i].state = REFUSED;
	} else if (i < sizeof(events)) {
		if (p[9] == REGISTER && size && param[0] == events[i] &&
		        (p[3] == INTERIM || p[3] == CHANGED))
			told(i, p[3] == INTERIM, param + 1, size - 1);
	} else if (i == TIMES) {
		sender.ask[i].state = ANSWERED;
		if (p[9] == PLAY_STATUS && size >= 9) {
			uint32_t length = word(param);
			pthread_mutex_lock(&lock);
			if (length != UINT32_MAX && length != song.duration) {
				song.duration = length;
				sender.news = true;
			}
			pthread_mutex_unlock(&lock);
			sender_at(word(param + 4));
		}
	} else if (p[9] == ATTRIBUTES) {
		enum {
			WHOLE,
			START,
			MIDDLE,
			END
		};
		song_part(param, p[11] << 8 | p[12]);
		sender.more = (p[10] & 3) == START || (p[10] & 3) == MIDDLE;
		sender.ask[i].state = sender.more ? ASK : ANSWERED;
		if (!sender.more)
			song_done();
	}
	announce();
}

static int reject(uint8_t *out, unsigned label, unsigned pdu, uint8_t why) {
	return avrcp_metadata(out, label, REJECTED, pdu, &why, 1);
}

static int set_volume(uint8_t *out, unsigned label, unsigned asked) {
	uint8_t now = present();
	if (volume.known && before(volume.keep_until)) {
		volume.correct = asked != now;
		printf("bluetooth: sender's volume %u, the phone keeps %u\n", asked, now);
	} else if (!avrcp_set_level(level_of(asked))) {
		volume.asked = volume.told = now = asked;
		volume.setting = true;
		volume.set_until = now_ms() + ANSWER_MS;
		printf("bluetooth: sender set volume %u, level %u\n", asked, level_of(asked));
	}
	return avrcp_metadata(out, label, ACCEPTED, SET_VOLUME, &now, 1);
}

static int metadata_command(const uint8_t *p, size_t n, uint8_t *out) {
	enum { INVALID_COMMAND, INVALID_PARAMETER };
	static const uint8_t company[] = {2, 1, 0, 0x19, 0x58}, events[] = {3, 1, VOLUME_CHANGED};
	unsigned label = (p[0] & 0xf0) | 2, pdu = p[9], size = p[11] << 8 | p[12];
	const uint8_t *param = p + AVRCP_HEADER;
	if (p[3] > NOTIFY)
		return 0;
	if (size > n - AVRCP_HEADER)
		return reject(out, label, pdu, INVALID_PARAMETER);
	if (pdu == CAPABILITIES && p[3] == INQUIRE) {
		if (size == 1 && *param == company[0])
			return avrcp_metadata(out, label, STABLE, pdu, company, sizeof(company));
		if (size == 1 && *param == events[0])
			return avrcp_metadata(out, label, STABLE, pdu, events, sizeof(events));
		return reject(out, label, pdu, INVALID_PARAMETER);
	}
	if (pdu == REGISTER && p[3] == NOTIFY) {
		if (size != 5 || *param != VOLUME_CHANGED)
			return reject(out, label, pdu, INVALID_PARAMETER);
		uint8_t now = present();
		if (!volume.known) {
			printf("bluetooth: sender follows the volume, now %u\n", now);
			volume.keep_until = now_ms() + KEEP_MS;
		}
		volume.known = volume.armed = true;
		volume.correct = false;
		volume.label = label;
		volume.told = now;
		atomic_store(&linked, true);
		return avrcp_metadata(out, label, INTERIM, pdu, (uint8_t[]){VOLUME_CHANGED, now}, 2);
	}
	if (pdu == SET_VOLUME && p[3] == CONTROL)
		return size == 1 ? set_volume(out, label, *param & 127) : reject(out, label, pdu, INVALID_PARAMETER);
	return reject(out, label, pdu, INVALID_COMMAND);
}

static bool amplifier_key(unsigned key) {
	return key == BT_VOLUME_UP || key == BT_VOLUME_DOWN;
}

int remote_command(const uint8_t *p, size_t n, uint8_t out[AVRCP_REPLY]) {
	if (n >= 3 && (p[0] & 14) == 2) {
		response(p, n);
		return 0;
	}
	return avrcp_target(p, n, out, metadata_command, amplifier_key);
}

static int tell_volume(uint8_t *out) {
	uint8_t now = present();
	if (!volume.armed || (now == volume.told && !volume.correct))
		return 0;
	volume.armed = volume.correct = false;
	volume.told = now;
	printf("bluetooth: volume %u told to the sender\n", now);
	return avrcp_metadata(out, volume.label, CHANGED, REGISTER, (uint8_t[]){VOLUME_CHANGED, now}, 2);
}

int remote_poll(uint8_t *out) {
	atomic_store(&reachable, true);
	follow_output();
	int len = send_key(out);
	if (!len)
		len = tell_volume(out);
	return len ? len : ask(out);
}

unsigned remote_wait(void) {
	unsigned wait = UINT_MAX;
	const struct {
		bool on;
		uint32_t until;
	} ends[] = {{volume.setting, volume.set_until}, {sender.seeking, sender.seek_until}};
	for (unsigned i = 0; i < 2; i++) {
		int32_t left = (int32_t)(ends[i].until - now_ms());
		if (ends[i].on && (left <= 0 || (unsigned)left < wait))
			wait = left > 0 ? left : 1;
	}
	return wait;
}

void remote_closed(void) {
	memset(&volume, 0, sizeof(volume));
	atomic_store(&linked, false);
	pthread_mutex_lock(&lock);
	atomic_store(&reachable, false);
	key_count = 0;
	song = (struct bt_sender){.connected = song.connected, .seeks = true};
	pthread_mutex_unlock(&lock);
	memset(sender.ask, 0, sizeof(sender.ask));
	sender.known = sender.plays = sender.held = sender.more = false;
	sender.release = sender.seeking = 0;
	sender.turned_away = 0;
	sender.news = song.connected;
	announce();
}

void remote_ended(void) {
	remote_closed();
	sender.streams = false;
	pthread_mutex_lock(&lock);
	sender.news = song.connected;
	song.connected = false;
	pthread_mutex_unlock(&lock);
	atomic_store(&in_charge, false);
	announce();
}
