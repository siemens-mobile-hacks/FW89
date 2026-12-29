/* SPDX-License-Identifier: MIT */
/* AVDTP single-packet signalling. One PC sink configures one local source SEP.
 * Only the Bluetooth worker owns the codec and packetizer. */
#include "audio.h"
#include "link.h"
#include <audiod/aacenc.h>
#include "sbc_encoder.h"
#include <platform/bluetooth.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { SBC = 1, AAC = 2, QUEUE = 8192, WRITE_MAX = 1152 /* a granule of MP3 */, VOLUME_STEP = 8, VOLUME_ANSWER_MS = 1000 };
enum { ACL_PAYLOAD = 339, MEDIA_HEADERS = 17 }; /* L2CAP 4, RTP 12, SBC's frame count 1 */
/* Raw AAC bytes in one ACL buffer or two. LATM adds 8 or 9 bytes, RTP 12,
 * L2CAP 4. The two-buffer case also fits a 672-byte media MTU. */
enum { AAC_SINGLE = ACL_PAYLOAD - 24, AAC_DOUBLE = 672 - 21 };
/* 224 kbit/s takes at most 651 bytes at 44.1 kHz, 598 at 48 kHz. */
enum { AAC_DEFAULT = 128000, AAC_HIGH_MIN = 192000, AAC_FIXED_MAX = 224000 };
enum {
	SLOWEST = 3, POOL_MIN = 19,
	LONG_QUEUE = QUEUE / 4, SHORT_QUEUE = QUEUE / 8, /* stereo samples: half and a quarter full */
	BEHIND_MS = 500, URGENT_MS = 160, SHORTFALL_MS = 70, PROBE_SHORTFALL_MS = 15,
	SPARE_MS = 600, CLEAR_MS = 1250, FASTER_MS = 15000, RELAPSE_MS = 3000,
	MAX_FAILURES = 4, /* double the retry interval up to 16 times its base */
	PARTIAL_MS = 30, /* a packet waits this long for its last frames */
	PACKET_MS = 10, /* three frames */
	STALLS = 10, /* full queues dropped in a row before the player hears of it */
	PLAY_GAP_MS = 1000,
	ENCODER_IDLE_MS = 500,
};
static const uint8_t caps[][10] = {
	[SBC] = {1,0,7,6,0,0,0x33,0x15,2,53},
	[AAC] = {1,0,7,8,0,2,0xc0,1,0x84,0x85}
};
struct stream {
	int16_t queue[QUEUE], pcm[2048];
	unsigned head, tail, rate, endpoint, seq, timestamp;
	bool open, playing, bands, packed;
	struct sbc_frame frame;
	struct bt_sbc sbc;
	int16_t before[2 * BT_AUDIO_HISTORY]; /* the PCM after subbands (bt_audio_history()) */
	bool aac;
	struct aacenc *enc; /* while there is something to encode: a library of a package (D131) */
	uint32_t encoded_at;
	unsigned aac_bitrate, aac_peak; /* fixed rate and negotiated peak in bytes */
	bool vbr; /* negotiated and supported by the loaded package */
	unsigned aac_bytes, aac_frames, aac_measured;
	unsigned excess; /* bits the track's AAC is ahead of the sink's limit */
	bool passing; /* the last packet was the track's own AAC */
	unsigned limit, volume, label;
	unsigned notify_label;
	uint32_t remote_until, volume_asked;
	bool remote_pending;
	bool volume_taken; /* the sink set a level of ours on this stream */
	bool volume_held; /* it had a level already when it was asked for another */
	enum { NOTIFY_NEW, NOTIFY_WAIT, NOTIFY_ARMED, NOTIFY_OFF } notify;
	enum { VOL_UNKNOWN, VOL_SEND, VOL_WAIT, VOL_READY, VOL_FAILED } volume_state;
	uint8_t pending[1536];
	size_t pending_bytes;
	unsigned passed;
	/* A slow link gets more SBC frames per packet or one ACL buffer per AAC frame. */
	unsigned slower;
	uint8_t failures[SLOWEST]; /* backoff for each failed step up */
	uint8_t pool, pool_min;
	bool behind, confirm_slow, clear, faster_tried;
	uint32_t pool_since;
	uint32_t starved, idle; /* us with no credits and with all credits */
	uint32_t since, start_starved, start_idle, start_timestamp;
	uint32_t longest, second_longest; /* individual waits in this window, us */
	uint32_t waited, carried, watched; /* ms of the last window without credits, of music, and all */
	unsigned stalls;
	bool fed;
	uint32_t fed_at, queued_at; /* the last write asked for, and the last that found room */
	uint8_t raw[1536], latm[1552];
	size_t offset, length;
};
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static struct stream *stream;
static unsigned source_rate, source_bitrate;

static uint32_t now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec * 1000u + t.tv_nsec / 1000000u;
}

void bt_aac_source(unsigned rate, unsigned bitrate) {
	pthread_mutex_lock(&mu);
	source_rate = rate;
	source_bitrate = bitrate;
	pthread_mutex_unlock(&mu);
}

unsigned bt_audio_rate(void) {
	pthread_mutex_lock(&mu);
	unsigned rate = stream && stream->playing ? stream->rate : 0;
	pthread_mutex_unlock(&mu);
	return rate;
}

size_t bt_audio_block_words(void) {
	pthread_mutex_lock(&mu);
	size_t words = stream && !stream->aac ? 3 * 128 * 2 : 1024;
	pthread_mutex_unlock(&mu);
	return words;
}

bool bt_audio_full(void) {
	pthread_mutex_lock(&mu);
	bool full = stream && stream->playing &&
	            (stream->pending_bytes || stream->head - stream->tail > QUEUE - WRITE_MAX);
	pthread_mutex_unlock(&mu);
	return full;
}

/* Contiguous PCM words before the end of the ring. */
static size_t contiguous(unsigned index, size_t words) {
	size_t room = QUEUE - index;
	return words < room ? words : room;
}

unsigned bt_sbc_rate(void) {
	pthread_mutex_lock(&mu);
	unsigned rate = stream && stream->playing && !stream->aac ? stream->rate : 0;
	pthread_mutex_unlock(&mu);
	return rate;
}

static int enqueue(const int16_t *samples, size_t words, bool bands) {
	if (words > QUEUE || words % 2)
		return -EINVAL;
	for (unsigned i = 0;; i++) {
		pthread_mutex_lock(&mu);
		struct stream *s = stream;
		if (!s || !s->playing || (bands && s->aac)) {
			pthread_mutex_unlock(&mu);
			return -ENOTCONN;
		}
		s->fed = true;
		s->fed_at = now_ms();
		/* An incomplete last PCM frame can never drain on its own.
		 * Pad it before switching to already analyzed frames. */
		if (bands && !s->bands && s->head - s->tail < 256 && s->head != s->tail) {
			while (s->head - s->tail < 256)
				s->queue[s->head++ % QUEUE] = 0;
		}
		if ((s->bands == bands || s->head == s->tail) && s->head - s->tail + words <= QUEUE) {
			if (bands)
				memset(s->before, 0, sizeof(s->before));
			s->bands = bands;
			unsigned index = s->head % QUEUE;
			size_t first = contiguous(index, words);
			memcpy(s->queue + index, samples, first * sizeof(*samples));
			if (first < words)
				memcpy(s->queue, samples + first, (words - first) * sizeof(*samples));
			s->head += words;
			s->queued_at = now_ms();
			pthread_mutex_unlock(&mu);
			platform_bt_kick();
			return 0;
		}
		if (i == 100) {
			/* The link stands still. Drop the old sound, so that what follows is on time. The
			 * player pauses on the error: only when the link does not come back. */
			unsigned queued = (s->head - s->tail) / 2, submitted = s->head / 2;
			bool dead = ++s->stalls >= STALLS;
			s->tail = s->head;
			if (dead)
				s->stalls = 0;
			pthread_mutex_unlock(&mu);
			printf("bluetooth: A2DP queue timeout, queued=%u submitted=%u frames%s\n", queued,
			       submitted, dead ? ", giving up" : "");
			return dead ? -ETIMEDOUT : 0;
		}
		pthread_mutex_unlock(&mu);
		nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
	}
}

int bt_audio_write(const int16_t *samples, size_t words) {
	return enqueue(samples, words, false);
}

int bt_audio_write_bands(const int16_t *samples, size_t words) {
	return words % 256 ? -EINVAL : enqueue(samples, words, true);
}

void bt_audio_history(const int16_t *pcm) {
	pthread_mutex_lock(&mu);
	if (stream)
		memcpy(stream->before, pcm, sizeof(stream->before));
	pthread_mutex_unlock(&mu);
}

unsigned bt_aac_limit(void) {
	pthread_mutex_lock(&mu);
	unsigned limit = stream && stream->playing ? stream->limit : 0;
	pthread_mutex_unlock(&mu);
	return limit;
}

/* The sink's registration for the play status. It gets one CHANGED for each. */
static struct {
	bool armed;
	uint8_t label, told;
} watcher;
/* And for the song. */
static struct {
	bool armed;
	uint8_t label;
	unsigned told;
} song_watcher;
static const struct bt_songs *songs;
static size_t room = AVRCP_REPLY;
static unsigned asked_said; /* the sink's questions in the log, for one link */

/* A sink that muted itself (speech, taken off) goes by this to come back. */
static unsigned play_status(void) {
	const struct stream *s = stream;
	return s && s->playing && s->fed && now_ms() - s->fed_at < PLAY_GAP_MS ? PLAYING : PAUSED;
}

static int metadata(uint8_t *out, unsigned label, unsigned type, unsigned pdu, const uint8_t *params,
        size_t n) {
	return avrcp_metadata(out, label | 2, type, pdu, params, n);
}

void bt_song_handler(const struct bt_songs *s) {
	songs = s;
}

void avrcp_room(size_t mtu) {
	room = mtu < AVRCP_REPLY ? mtu : AVRCP_REPLY;
}

/* No more than n bytes of text, whole characters. */
static size_t cut(const char *text, size_t n) {
	size_t len = strlen(text);
	if (len <= n)
		return len;
	while (n && ((uint8_t)text[n] & 0xC0) == 0x80)
		n--;
	return n;
}

/* Each attribute that the sink asked for, one that isn't known without a value: a sink that gets
 * another answer than it asked for may ask again, or give up. All in one packet: some don't put
 * parts together. */
static int attributes(const uint8_t *p, size_t n, uint8_t *out) {
	enum { TEXT_MAX = 80 };
	unsigned count = n > 21 ? p[21] : 0, asked = 0;
	uint8_t ids[7];
	struct bt_song song, none = {.title = "", .artist = "", .album = "", .genre = ""};
	char place[12] = "", total[12] = "", length[12] = "";

	for (unsigned i = 0; i < (count ? count : 7u) && asked < 7; i++) {
		const uint8_t *id = p + 22 + 4 * i;
		if (count) {
			if (22 + 4 * (i + 1) > n)
				break;
			if (id[0] || id[1] || id[2] || !id[3] || id[3] > 7)
				continue;
		}
		ids[asked++] = count ? id[3] : i + 1;
	}
	if (!songs || !songs->now(&song)) {
		song = none;
	} else {
		if (song.place) {
			snprintf(place, sizeof(place), "%u", (unsigned)song.place);
			snprintf(total, sizeof(total), "%u", (unsigned)song.songs);
		}
		if (song.duration_ms)
			snprintf(length, sizeof(length), "%u", (unsigned)song.duration_ms);
	}
	const char *const text[] = {
	        song.title, song.artist, song.album, place, total, song.genre, length};
	uint8_t *list = out + 13, *to = list;
	size_t left = 13 + 1 + 8 * asked;
	left = room > left ? room - left : 0;
	*to++ = asked;
	for (unsigned i = 0; i < asked; i++) {
		const char *t = text[ids[i] - 1];
		size_t len = cut(t, left < TEXT_MAX ? left : TEXT_MAX);
		memcpy(to, (uint8_t[]){0, 0, 0, ids[i], 0, 106 /* UTF-8 */, 0, len}, 8);
		memcpy(to + 8, t, len);
		to += 8 + len;
		left -= len;
	}
	return metadata(out, p[0] & 0xf0, STABLE, ATTRIBUTES, list, to - list);
}

/* What AVRCP 1.3 asks of a player: capabilities, the song, the play status and their changes. */
static int player_command(const uint8_t *p, size_t n, uint8_t *out) {
	static const uint8_t company[] = {2, 1, 0, 0x19, 0x58};
	static const uint8_t events[] = {3, 2, STATUS_CHANGED, TRACK_CHANGED};
	static const uint8_t invalid[] = {1};
	unsigned label = p[0] & 0xf0, pdu = p[9], what = n > 13 ? p[13] : 0;
	if (asked_said < 16) {
		asked_said++;
		printf("bluetooth: headset asks %02x type=%u %02x\n", pdu, p[3], what);
	}
	if (pdu == CAPABILITIES && p[3] == INQUIRE) {
		if (what == company[0])
			return metadata(out, label, STABLE, pdu, company, sizeof(company));
		if (what == events[0])
			return metadata(out, label, STABLE, pdu, events, sizeof(events));
		return metadata(out, label, REJECTED, pdu, invalid, 1);
	}
	if (pdu == ATTRIBUTES && p[3] == INQUIRE)
		return attributes(p, n, out);
	pthread_mutex_lock(&mu);
	unsigned status = play_status();
	if (pdu == REGISTER && p[3] == NOTIFY && what == STATUS_CHANGED) {
		watcher.armed = true;
		watcher.label = label;
		watcher.told = status;
	}
	if (pdu == REGISTER && p[3] == NOTIFY && what == TRACK_CHANGED) {
		song_watcher.armed = true;
		song_watcher.label = label;
		song_watcher.told = songs ? songs->count() : 0;
	}
	pthread_mutex_unlock(&mu);
	if (pdu == PLAY_STATUS && p[3] == INQUIRE) {
		uint8_t times[9];
		memset(times, 0xff, 8);
		times[8] = status;
		return metadata(out, label, STABLE, pdu, times, sizeof(times));
	}
	if (pdu == REGISTER && p[3] == NOTIFY) {
		const uint8_t state[] = {STATUS_CHANGED, status};
		static const uint8_t track[9] = {TRACK_CHANGED};
		if (what == STATUS_CHANGED)
			return metadata(out, label, INTERIM, pdu, state, sizeof(state));
		if (what == TRACK_CHANGED)
			return metadata(out, label, INTERIM, pdu, track, sizeof(track));
		return metadata(out, label, REJECTED, pdu, invalid, 1);
	}
	return 0;
}

/* AVCTP single packets for the panel. Only the controller thread touches
 * the link. Never block it awaiting an ACK. */
int avrcp_poll(uint8_t *out) {
	static unsigned transaction;
	pthread_mutex_lock(&mu);
	struct stream *s = stream;
	unsigned status = play_status();
	int n = 0;
	bool changed = false;
	if (song_watcher.armed && songs && songs->count() != song_watcher.told) {
		song_watcher.told = songs->count();
		changed = songs->now(&(struct bt_song){0});
	}
	if (changed) {
		song_watcher.armed = false;
		n = metadata(out, song_watcher.label, CHANGED, REGISTER, (uint8_t[9]){TRACK_CHANGED}, 9);
	} else if (watcher.armed && status != watcher.told) {
		watcher.armed = false;
		n = metadata(out, watcher.label, CHANGED, REGISTER, (uint8_t[]){STATUS_CHANGED, status}, 2);
	} else if (s && s->playing && s->volume_state == VOL_SEND) {
		do {
			s->label = (++transaction & 15) << 4;
		} while (s->label == s->notify_label);
		uint8_t cmd[] = {s->label,0x11,0x0e,0,0x48,0,0,0x19,0x58,0x50,0,0,1,s->volume};
		memcpy(out, cmd, sizeof(cmd));
		n = sizeof(cmd);
		s->volume_state = VOL_WAIT;
		s->volume_asked = now_ms();
	} else if (s && s->playing && s->notify == NOTIFY_NEW && avrcp_has_levels()) {
		/* AVRCP RegisterNotification, EVENT_VOLUME_CHANGED, interval 0.
		 * The label remains reserved until CHANGED or rejection. */
		s->notify_label = (++transaction & 15) << 4;
		uint8_t cmd[] = {s->notify_label,0x11,0x0e,3,0x48,0,0,0x19,0x58,0x31,0,0,5,13,0,0,0,0};
		memcpy(out, cmd, sizeof(cmd));
		n = sizeof(cmd);
		s->notify = NOTIFY_WAIT;
	}
	pthread_mutex_unlock(&mu);
	return n;
}

void avrcp_closed(void) {
	pthread_mutex_lock(&mu);
	watcher.armed = song_watcher.armed = false;
	asked_said = 0;
	if (stream) {
		stream->volume_state = VOL_UNKNOWN;
		stream->volume_taken = false;
		stream->notify = NOTIFY_NEW;
		stream->remote_pending = false;
		stream->pending_bytes = 0;
	}
	pthread_mutex_unlock(&mu);
}

/* A sink answers with the level it could set, rounded to its own steps. */
static bool level_set(unsigned asked, unsigned set) {
	return set <= 127 && !set == !asked && set + VOLUME_STEP >= asked && set <= asked + VOLUME_STEP;
}

static void volume_reply(const uint8_t *p, size_t n) {
	static const uint8_t prefix[] = {0x11,0x0e,9,0x48,0,0,0x19,0x58,0x50,0,0,1};
	int initial = -1, refused = -1, asked = -1, changed = -1;
	pthread_mutex_lock(&mu);
	struct stream *s = stream;
	if (s && (s->notify == NOTIFY_WAIT || s->notify == NOTIFY_ARMED) &&
	        p[0] == (s->notify_label | 2)) {
		static const uint8_t event[] = {0x48,0,0,0x19,0x58,0x31,0,0,2,13};
		if (n < 10 || p[1] != 0x11 || p[2] != 0x0e || p[9] != 0x31) {
			pthread_mutex_unlock(&mu);
			return;
		}
		if (p[3] == 8 || p[3] == 10) {
			s->notify = NOTIFY_OFF;
			refused = p[3];
		} else if (n == 15 && !memcmp(p + 4, event, sizeof(event)) && p[14] <= 127) {
			if (p[3] == 15 && s->notify == NOTIFY_WAIT) {
				/* INTERIM reports the initial value, not a user action.
				 * bt_audio_gain() replaces it with the player's level. */
				s->notify = NOTIFY_ARMED;
				if (s->volume_state == VOL_UNKNOWN)
					initial = p[14];
			} else if (p[3] == 13 && s->notify == NOTIFY_ARMED) {
				s->notify = NOTIFY_NEW;
				changed = p[14];
				if (s->playing && !avrcp_set_level(player_level(p[14]))) {
					s->volume = p[14];
					s->remote_until = now_ms() + 500;
					s->remote_pending = true;
					s->volume_state = VOL_READY;
				}
			}
		}
	} else if (s && s->volume_state == VOL_WAIT && p[0] == (s->label | 2)) {
		bool ok = n == 14 && !memcmp(p + 1, prefix, sizeof(prefix)) && level_set(s->volume, p[13]);
		s->volume_state = ok ? VOL_READY : VOL_FAILED;
		s->volume_taken = ok;
		asked = s->volume;
	}
	pthread_mutex_unlock(&mu);
	if (initial >= 0)
		printf("bluetooth: headset volume %d\n", initial);
	if (changed >= 0)
		printf("bluetooth: headset changed its volume to %d\n", changed);
	if (refused >= 0)
		printf("bluetooth: headset has no volume events, answer %02x\n", refused);
	if (asked >= 0)
		printf("bluetooth: headset volume set to %d, answer %02x %d\n", asked, n > 3 ? p[3] : 0,
		       n == 14 ? p[13] : -1);
}

/* For passthrough tolerate a short burst above the advertised peak. */
static bool within_limit(struct stream *s, size_t bytes) {
	unsigned bits = s->excess + bytes * 8, share = (uint64_t)s->limit * 1024 / s->rate;
	unsigned excess = bits > share ? bits - share : 0;
	if (excess > s->limit / 4)
		return false;
	s->excess = excess;
	return true;
}

/* The audio bus delivers a headset change asynchronously. Do not echo a
 * stale frame's old level back to the headset before the player catches up. */
static bool sink_level(struct stream *s, unsigned level) {
	if (player_level(s->volume) == level) {
		s->remote_pending = false;
		return true;
	}
	return s->remote_pending && (int32_t)(s->remote_until - now_ms()) > 0;
}

/* A sink that accepted our registration leaves the volume to us and may stay
 * silent until it gets a level. Keep it synchronized on every kind of track.
 * Apply digital attenuation until the sink has confirmed the level. */
uint16_t bt_audio_gain(unsigned level, uint16_t digital) {
	bool send = false;
	pthread_mutex_lock(&mu);
	struct stream *s = stream;
	bool unset = s && s->volume_state == VOL_UNKNOWN && s->notify == NOTIFY_ARMED;
	if (s && s->playing && (unset || s->volume_state == VOL_READY) && level <= 20) {
		unsigned target = absolute_level(level);
		if (!unset && sink_level(s, level)) {
			digital = level ? 32768 : 0;
		} else {
			s->volume = target;
			s->volume_held = !unset;
			s->volume_state = VOL_SEND;
			send = true;
		}
	}
	/* Until it answers, the sink still turns the sound down by its old level. */
	if (s && s->playing && s->volume_held && level &&
	        (s->volume_state == VOL_SEND ||
	         (s->volume_state == VOL_WAIT && now_ms() - s->volume_asked < VOLUME_ANSWER_MS)))
		digital = 32768;
	pthread_mutex_unlock(&mu);
	if (send)
		platform_bt_kick();
	return digital;
}

int bt_audio_write_aac(const uint8_t *data, size_t bytes, unsigned level, bt_aac_gain_fn *gain) {
	if (!data || !bytes || bytes > 1536 || level > 20)
		return -ENOTSUP;
	unsigned target = absolute_level(level);
	bool local = false;
	for (unsigned i = 0;; i++) {
		pthread_mutex_lock(&mu);
		struct stream *s = stream;
		if (!s || !s->playing || !s->limit) {
			pthread_mutex_unlock(&mu);
			return -ENOTSUP;
		}
		if (!i && !within_limit(s, bytes)) {
			unsigned limit = s->limit;
			pthread_mutex_unlock(&mu);
			printf("bluetooth: AAC passthrough refused, bitrate, %u bytes, limit %u\n",
			       (unsigned)bytes, limit);
			return -ENOTSUP;
		}
		bool ready = local || s->volume_state == VOL_READY || s->volume_taken;
		bool timeout = (!ready && i == 150) || (s->volume_state == VOL_WAIT &&
		        s->volume_taken && now_ms() - s->volume_asked >= VOLUME_ANSWER_MS);
		if (!local && (timeout || s->volume_state == VOL_FAILED)) {
			s->volume_state = VOL_FAILED;
			s->volume_taken = false;
			pthread_mutex_unlock(&mu);
			if (!gain || !(bytes = gain(&data, bytes)) || !data || bytes > 1536)
				return timeout ? -ETIMEDOUT : -ENOTSUP;
			local = true;
			i = 0; /* Wait for room without charging the same frame again. */
			continue;
		}
		s->fed = true;
		s->fed_at = now_ms();
		if (!local && (s->volume_state == VOL_UNKNOWN ||
		        (s->volume_state == VOL_READY && !sink_level(s, level)))) {
			s->volume = target;
			s->volume_held = s->volume_state == VOL_READY;
			s->volume_state = VOL_SEND;
		}
		/* An AAC PCM block is only half an encoder frame. Finish a
		 * partial frame before accepting compressed data. */
		if (s->head - s->tail == 1024) {
			for (unsigned j = 0; j < 1024; j++)
				s->queue[s->head++ % QUEUE] = 0;
		}
		/* The first level must be set before anything is heard. A later one changes the volume
		 * while the music goes on. */
		if (ready && !s->pending_bytes && s->head == s->tail) {
			memcpy(s->pending, data, bytes);
			s->pending_bytes = bytes;
			pthread_mutex_unlock(&mu);
			platform_bt_kick();
			return 0;
		}
		if (i == 150) {
			/* No room for a frame is the link's fault, not the volume's: drop this one. */
			if (ready && ++s->stalls < STALLS) {
				pthread_mutex_unlock(&mu);
				puts("bluetooth: AAC passthrough stalled, a frame dropped");
				return 0;
			}
			s->stalls = 0;
			s->volume_state = VOL_FAILED;
			pthread_mutex_unlock(&mu);
			return -ETIMEDOUT;
		}
		bool send = s->volume_state == VOL_SEND;
		pthread_mutex_unlock(&mu);
		if (send)
			platform_bt_kick();
		nanosleep(&(struct timespec){.tv_nsec = 2000000}, NULL);
	}
}

void avdtp_reset(void) {
	pthread_mutex_lock(&mu);
	struct stream *s = stream;
	stream = NULL;
	pthread_mutex_unlock(&mu);
	if (s) {
		if (s->sbc.offloaded || s->sbc.fallback)
			printf("bluetooth: SBC frames DSP=%u ARM=%u\n", s->sbc.offloaded, s->sbc.fallback);
		if (s->passed)
			printf("bluetooth: AAC passthrough frames=%u\n", s->passed);
		aacenc_close(s->enc);
		free(s);
	}
}

/* The SBC frames of one media packet, which is to fit one ACL packet. */
static unsigned packet_frames(const struct sbc_frame *frame, size_t mtu) {
	unsigned bytes = sbc_get_frame_size(frame), room = ACL_PAYLOAD - MEDIA_HEADERS;
	if (mtu - 13 < room)
		room = mtu - 13;
	unsigned most = sizeof(((struct stream *)0)->pcm) / sizeof(int16_t) / 256;
	unsigned frames = room / bytes;
	return !frames ? 1 : frames > most ? most : frames;
}

/* A packet waits for its last frames: fewer packets, less time on the air. */
static bool partial(const struct stream *s, unsigned available, size_t mtu) {
	return !s->aac && available < packet_frames(&s->frame, mtu) * 128 &&
	       now_ms() - s->queued_at < PARTIAL_MS;
}

void avdtp_starved(unsigned us) {
	if (!stream)
		return;
	stream->starved += us;
	if (us > stream->longest) {
		stream->second_longest = stream->longest;
		stream->longest = us;
	} else if (us > stream->second_longest) {
		stream->second_longest = us;
	}
}

void avdtp_idle(unsigned us) {
	if (stream)
		stream->idle += us;
}

unsigned avdtp_wait(void) {
	unsigned wait = UINT_MAX;
	struct stream *s = stream;
	bool sound = false;
	pthread_mutex_lock(&mu);
	if (s && s->playing) {
		unsigned available = (s->head - s->tail) / 2;
		sound = available >= 1024;
		if (s->length || s->pending_bytes)
			wait = 1;
		else if (available >= (s->aac ? 1024u : 128u))
			wait = partial(s, available, SIZE_MAX) ? PARTIAL_MS : 1;
	}
	pthread_mutex_unlock(&mu);
	/* An open encoder keeps the apps store from writing. While sound waits for the radio the music goes
	 * on: loading the encoder again would take the CPU that the headset's buffer needs. */
	if (s && s->enc) {
		if (sound)
			s->encoded_at = now_ms();
		if (now_ms() - s->encoded_at >= ENCODER_IDLE_MS) {
			aacenc_close(s->enc);
			s->enc = NULL;
		} else if (wait > ENCODER_IDLE_MS)
			wait = ENCODER_IDLE_MS;
	}
	return wait;
}

bool avdtp_open(void) {
	return stream && stream->open;
}

static unsigned aac_rate_limit(const uint8_t *cfg) {
	return ((cfg[9] & 127) << 16) | (cfg[10] << 8) | cfg[11];
}

static void aac_set_rate(uint8_t *cfg, unsigned bps, bool vbr) {
	cfg[9] = (vbr ? 128 : 0) | (bps >> 16);
	cfg[10] = bps >> 8;
	cfg[11] = bps;
}

static unsigned aac_budget(const struct stream *s) {
	return s->slower && s->aac_peak > AAC_SINGLE ? AAC_SINGLE : s->aac_peak;
}

static bool open_encoder(struct stream *s) {
	unsigned base = s->aac_bitrate < AAC_DEFAULT ? s->aac_bitrate : AAC_DEFAULT;
	s->enc = aacenc_open(s->rate, 2, base);
	if (!s->enc)
		return false;
	s->encoded_at = now_ms();
	/* An older package still supplies the fixed-rate encoder. Recheck on
	 * every open: a package can be replaced while playback is idle. */
	s->vbr = s->aac_peak && aacenc_limit(s->enc, aac_budget(s), 0);
	if (s->aac_bitrate > base && !aacenc_limit(s->enc, AAC_DOUBLE, s->aac_bitrate)) {
		pthread_mutex_lock(&mu);
		s->aac_bitrate = base;
		pthread_mutex_unlock(&mu);
	}
	if (!s->vbr)
		s->slower = 0;
	return true;
}

static bool configure(unsigned id, const uint8_t *cfg, size_t n, unsigned preferred) {
	if (n != (id == SBC ? 10u : 12u) || memcmp(cfg, caps[id], 6))
		return false;
	struct stream *s = calloc(1, sizeof(*s));
	if (!s)
		return false;
	s->endpoint = id;
	if (id == SBC) {
		unsigned rate = cfg[6] >> 4, mode = cfg[6] & 15;
		if ((rate != 1 && rate != 2) || (mode != 1 && mode != 2) ||
		    cfg[7] != 0x15 || cfg[8] < 2 || cfg[9] < cfg[8] || cfg[9] > 53)
			goto fail;
		s->rate = rate == 1 ? 48000 : 44100;
		s->frame = (struct sbc_frame){
			.freq = rate == 1 ? SBC_FREQ_48K : SBC_FREQ_44K1,
			.mode = mode == 1 ? SBC_MODE_JOINT_STEREO : SBC_MODE_STEREO,
			.bam = SBC_BAM_LOUDNESS, .nblocks = 16, .nsubbands = 8, .bitpool = cfg[9]};
		/* Three joint stereo frames at bitpool 47 take 321 bytes.
		 * With RTP, SBC and L2CAP headers this fits one 339-byte ACL
		 * buffer. Respect sinks requiring a higher minimum. */
		unsigned target = preferred == 3 ? BITPOOL_HIGH : BITPOOL;
		if (cfg[9] > target)
			s->frame.bitpool = cfg[8] > target ? cfg[8] : target;
		s->pool = s->frame.bitpool;
		s->pool_min = cfg[8] > POOL_MIN ? cfg[8] : POOL_MIN;
		sbc_reset(&s->sbc.arm);
	} else {
		unsigned bitrate = aac_rate_limit(cfg);
		if ((cfg[6] != 0x80 && cfg[6] != 0x40) || !((cfg[7] == 1 && cfg[8] == 4) ||
		    (!cfg[7] && cfg[8] == 0x84)) || (bitrate && (bitrate < 64000 || bitrate > 327680)))
			goto fail;
		s->rate = cfg[7] ? 44100 : 48000;
		if (cfg[9] & 128) {
			unsigned peak = bitrate ? bitrate : 327680;
			if (cfg[6] == 0x40)
				s->limit = peak;
			s->aac_peak = peak * (AACENC_FRAME / 8) / s->rate;
			if (s->aac_peak > AAC_DOUBLE)
				s->aac_peak = AAC_DOUBLE;
		}
		s->aac_bitrate = bitrate && bitrate < AAC_DEFAULT ? bitrate : AAC_DEFAULT;
		if (!s->aac_peak && bitrate >= AAC_HIGH_MIN && bitrate <= AAC_FIXED_MAX)
			s->aac_bitrate = bitrate;
		/* Without an encoder only a track the sink can take as it is would be heard. */
		if (!open_encoder(s))
			goto fail;
		s->aac = true;
		printf("bluetooth: AAC config %02x %02x %02x %02x %02x %02x\n", cfg[6], cfg[7], cfg[8],
		       cfg[9], cfg[10], cfg[11]);
	}
	pthread_mutex_lock(&mu);
	stream = s;
	pthread_mutex_unlock(&mu);
	return true;
fail:
	free(s);
	return false;
}

static void set_playing(bool playing) {
	pthread_mutex_lock(&mu);
	stream->playing = playing;
	stream->remote_pending = false;
	stream->pending_bytes = 0;
	stream->volume_state = VOL_UNKNOWN;
	stream->volume_taken = false;
	stream->head = stream->tail = stream->offset = stream->length = 0;
	stream->aac_measured = stream->aac_bytes = stream->aac_frames = 0;
	stream->passing = false;
	stream->behind = stream->confirm_slow = stream->clear = stream->faster_tried = false;
	pthread_mutex_unlock(&mu);
	if (playing && !stream->aac)
		printf("bluetooth: A2DP started codec=SBC rate=%u mode=%s bitpool=%u target=%u\n",
		       stream->rate, stream->frame.mode == SBC_MODE_JOINT_STEREO ? "joint" : "stereo",
		       stream->frame.bitpool, stream->pool);
	else if (playing)
		printf("bluetooth: A2DP started codec=AAC rate=%u peak_bytes=%u fixed_bps=%u\n",
		       stream->rate, stream->vbr ? aac_budget(stream) : 0,
		       stream->vbr ? 0 : stream->aac_bitrate);
	bt_link_update(playing ? BT_CONNECTED : BT_CONFIGURING, NULL);
}

int avdtp_refuse(const uint8_t *p, uint8_t *out) {
	size_t i = 2;
	out[0] = (p[0] & 0xf0) | 3;
	out[1] = p[1];
	if (p[1] == 3 || p[1] == 5 || p[1] == 7 || p[1] == 9)
		out[i++] = 0; /* no category or stream to blame */
	out[i++] = 0x31;
	return i;
}

int avdtp_command(const uint8_t *p, size_t n, uint8_t out[20], bool media) {
	if (n < 2 || (p[0] & 15))
		return -EPROTO;
	out[0] = p[0] | 2;
	out[1] = p[1];
	unsigned id = n >= 3 ? p[2] >> 2 : 0;
	if (p[1] == 1) {
		out[2] = 4 | (stream && stream->endpoint == SBC ? 2 : 0);
		out[3] = out[5] = 0;
		out[4] = 8 | (stream && stream->endpoint == AAC ? 2 : 0);
		return 6;
	}
	unsigned error = 0x12;
	if (id == SBC || id == AAC) {
		if (p[1] == 2 || p[1] == 12) {
			memcpy(out + 2, caps[id], 10);
			if (id == AAC)
				out[12] = out[13] = 0;
			return id == AAC ? 14 : 12;
		}
		error = 0x31;
		if (p[1] == 3 && !stream && n >= 4 && p[3] >= 4 && p[3] < 252 && !(p[3] & 3)) {
			if (configure(id, p + 4, n - 4, 0))
				return 2;
			error = 0x29;
		} else if (stream && id == stream->endpoint && n == 3) {
			if (p[1] == 6 && !stream->open) {
				stream->open = true;
				return 2;
			}
			if (p[1] >= 7)
				printf("bluetooth: headset %s the stream\n", p[1] == 7 ? "starts" : p[1] == 9 ?
				       "suspends" : p[1] == 8 ? "closes" : "aborts");
			if ((p[1] == 7 || p[1] == 9) && media && stream->open) {
				set_playing(p[1] == 7);
				return 2;
			}
			if (p[1] == 8 || p[1] == 10) {
				avdtp_reset();
				bt_link_update(BT_CONFIGURING, NULL);
				return 2;
			}
		}
	}
	out[0] |= 1;
	size_t i = 2;
	if (p[1] == 3 || p[1] == 7 || p[1] == 9)
		out[i++] = p[1] == 3 ? 7 : id << 2;
	out[i++] = error;
	return i;
}

/* RFC 3016 AudioMuxElement with StreamMuxConfig in every access unit. */
static void bits(uint8_t *buf, unsigned *pos, unsigned v, unsigned count) {
	while (count--) {
		unsigned i = (*pos)++;
		buf[i / 8] |= ((v >> count) & 1) << (7 - i % 8);
	}
}

static int latm(struct stream *s, long n) {
	if (!n) {
		if (!s->enc && !open_encoder(s))
			return 0;
		s->encoded_at = now_ms();
		n = aacenc_frame(s->enc, s->pcm, s->raw, sizeof(s->raw));
		if (n > 0 && s->vbr) {
			s->aac_bytes += n;
			if (++s->aac_frames * AACENC_FRAME >= s->rate) {
				pthread_mutex_lock(&mu);
				s->aac_measured = s->aac_bytes * s->rate / (s->aac_frames * (AACENC_FRAME / 8));
				pthread_mutex_unlock(&mu);
				s->aac_bytes = s->aac_frames = 0;
			}
		}
	}
	if (n <= 0)
		return n;
	/* AudioSpecificConfig: AAC-LC, 48 or 44.1 kHz, stereo. */
	const uint8_t config[2] = {s->rate == 44100 ? 0x12 : 0x11, s->rate == 44100 ? 0x10 : 0x90};
	memset(s->latm, 0, 16); /* header and up to seven length bytes */
	unsigned pos = 0;
	bits(s->latm, &pos, 1 << 13, 16);
	bits(s->latm, &pos, config[0] * 256 + config[1], 16);
	bits(s->latm, &pos, 0xff << 2, 13);
	for (long i = n; i >= 255; i -= 255)
		bits(s->latm, &pos, 255, 8);
	bits(s->latm, &pos, n % 255, 8);
	/* 45 header bits plus an integral number of length bytes leave
	 * three bits in the current byte. Carry five bits into the next. */
	size_t at = pos / 8;
	uint8_t carry = s->latm[at];
	for (long i = 0; i < n; i++) {
		s->latm[at++] = carry | (s->raw[i] >> 5);
		carry = s->raw[i] << 3;
	}
	s->latm[at++] = carry;
	s->length = at;
	return 1;
}

_Static_assert(sizeof(((struct stream *)0)->before) == sizeof(((struct bt_sbc *)0)->history),
        "the SBC analysis' history");

/* The bitpool for one more frame in each packet per step of SLOWER, or 0: too low for the sink. */
static unsigned slower_pool(const struct stream *s, unsigned slower, size_t mtu) {
	struct sbc_frame frame = s->frame;
	frame.bitpool = s->pool;
	unsigned frames = packet_frames(&frame, mtu) + slower;
	while (packet_frames(&frame, mtu) < frames)
		if (--frame.bitpool < s->pool_min)
			return 0;
	return frame.bitpool;
}

/* The same counters measure a long queue or the time since it drained. */
static void watch(struct stream *s, uint32_t t) {
	s->since = t;
	s->start_starved = s->starved;
	s->start_idle = s->idle;
	s->start_timestamp = s->timestamp;
	s->longest = s->second_longest = 0;
}

static void measure(struct stream *s, uint32_t t) {
	s->watched = t - s->since;
	s->waited = (s->starved - s->start_starved) / 1000;
	s->carried = (uint64_t)(s->timestamp - s->start_timestamp) * 1000 / s->rate;
}

/* With N frames per full packet the next rate needs N-1 frames per packet.
 * It fits if the controller was idle for at least 1/N of the time, plus a margin.
 * Batched completions hide idle time: also allow a trial after sustained,
 * real-time delivery, later after a failure at that particular rate. */
static bool can_raise(struct stream *s, uint32_t t, size_t mtu) {
	unsigned retry = 1u << s->failures[s->slower - 1];
	/* AAC has just one lower step. Don't leave it at one buffer
	 * for 20 seconds on a link that has recovered. */
	if (s->aac && retry > 4)
		retry = 4;
	bool due = t - s->pool_since >= FASTER_MS * retry;
	if (s->behind)
		return due;
	if (!s->clear) {
		s->clear = true;
		watch(s, t);
	}
	uint32_t span = t - s->since;
	if (!due && span < (retry > 1 ? CLEAR_MS : SPARE_MS))
		return false;
	measure(s, t);
	if (due)
		return true;
	bool paced = s->carried >= span - span / 20;
	unsigned idle = (s->idle - s->start_idle) / 1000;
	unsigned divisor = s->aac ? 2 : packet_frames(&s->frame, mtu);
	if (paced && s->waited <= span / 20 && idle >= span / divisor + span / 20)
		return true;
	/* Encoding at 48 kHz can leave completions unread until all
	 * credits are used. Allow those waits if we lost at most one
	 * frame in the last interval. Back off the trials, not the
	 * measurements, so that early delays don't hide recovery. */
	if (s->aac && span >= CLEAR_MS) {
		s->clear = false;
		return t - s->pool_since >= CLEAR_MS * retry &&
		       s->carried + AACENC_FRAME * 1000 / s->rate >= span && s->waited <= span / 2;
	}
	if (span < CLEAR_MS * retry)
		return false;
	s->clear = false;
	return paced && s->waited <= span / (retry > 1 ? 50 : 20);
}

/* The controller's full packets are nearly the same size across rates. Skip
 * a step only if even its additional frame would leave us well short of real
 * time. A single late completion isn't a measurement of sustained capacity. */
static unsigned slower_step(const struct stream *s, size_t mtu, bool repeated) {
	unsigned frames = packet_frames(&s->frame, mtu);
	unsigned step = s->slower;
	while (step < SLOWEST && slower_pool(s, step + 1, mtu)) {
		step++;
		if (!repeated || (uint64_t)s->carried * (frames + step - s->slower) * 10 >=
		        (uint64_t)s->watched * frames * 9)
			break;
	}
	return step;
}

/* Judge a shortfall only with a long queue and a busy controller. */
static bool adapt(struct stream *s, unsigned queued, size_t mtu) {
	uint32_t t = now_ms();
	/* At one buffer per AAC frame there is no lower step. Keep
	 * measuring delivery through bursts of two queued frames, common
	 * at 48 kHz even when the controller is idle between packets. */
	if (queued < SHORT_QUEUE || (s->aac && s->slower))
		s->behind = false;
	else if (queued >= LONG_QUEUE && !s->behind) {
		s->behind = true;
		s->clear = false;
		watch(s, t);
	}
	bool probe = s->faster_tried && t - s->pool_since < RELAPSE_MS;
	bool slow = false, repeated = false;
	if (s->behind) {
		if (t - s->since < URGENT_MS)
			return false;
		measure(s, t);
		/* Two late completions at a restart can fill an entire short window.
		 * Require pressure beyond them before reacting early or skipping a rate. */
		unsigned pauses = (s->longest + s->second_longest) / 1000;
		/* Producing an AAC packet takes much of its 21-23 ms of audio.
		 * Even a saturated controller can spend less than half the
		 * time out of credits. Require repeated waits beyond the two
		 * longest and at least a full frame of lost ground. */
		unsigned sustained = s->watched / (s->aac ? 5 : 3);
		repeated = s->carried >= SHORTFALL_MS && s->waited >= pauses + sustained;
		if (s->aac) {
			/* A small deficit can take several windows to add up to
			 * a frame. Don't restart the measurement just short of it. */
			unsigned frame = AACENC_FRAME * 1000 / s->rate;
			unsigned loss = probe || s->watched >= BEHIND_MS ? frame : SHORTFALL_MS;
			slow = repeated && s->carried + loss < s->watched;
			if (!slow && (s->watched < BEHIND_MS || (repeated &&
			    s->carried < s->watched && s->watched < RELAPSE_MS)))
				return false;
		} else {
			unsigned loss = probe ? PROBE_SHORTFALL_MS : SHORTFALL_MS;
			unsigned busy = probe ? s->watched / 2 : s->watched * 3 / 4;
			if (s->watched < BEHIND_MS &&
			    (!repeated || s->waited < busy || s->carried + loss >= s->watched))
				return false;
			slow = s->waited * 2 >= s->watched && s->carried + PACKET_MS < s->watched;
		}
		watch(s, t);
		/* Confirm a shortfall smaller than half the queue in the next window. */
		if (slow && !(probe && repeated) && !s->confirm_slow &&
		    s->watched - s->carried < LONG_QUEUE * 1000 / s->rate) {
			s->confirm_slow = true;
			return false;
		}
	}
	s->confirm_slow = false;
	unsigned slower;
	if (slow) {
		slower = s->aac ? 1 : slower_step(s, mtu, repeated);
		if (slower == s->slower) {
			s->pool_since = t; /* Time still congested doesn't count toward recovery. */
			s->faster_tried = false;
			return false;
		}
	} else {
		if (!s->slower || !can_raise(s, t, mtu))
			return false;
		slower = s->slower - 1;
	}
	if (!s->aac) {
		unsigned pool = slower_pool(s, slower, mtu);
		if (!pool)
			return false;
		s->frame.bitpool = pool;
	}
	/* A failed probe at 47 must not keep a recovered link at 20. */
	if (s->faster_tried) {
		uint8_t *failures = &s->failures[s->slower];
		if (slow && probe) {
			if (*failures < MAX_FAILURES)
				(*failures)++;
		} else {
			*failures = 0;
		}
	}
	s->clear = false;
	s->faster_tried = slower < s->slower;
	s->slower = slower;
	s->pool_since = t;
	return true;
}

int avdtp_packet(uint8_t *out, size_t mtu) {
	struct stream *s = stream;
	if (!s || !s->playing || mtu < 48)
		return 0;
	unsigned frames = s->aac ? 1024 : 128;
	unsigned bytes = s->aac ? 0 : sbc_get_frame_size(&s->frame);
	if (!s->aac && (!bytes || bytes + 13 > mtu))
		return -EMSGSIZE;
	bool bands = false;
	if (!s->length) {
		pthread_mutex_lock(&mu);
		s->stalls = 0;
		if (s->pending_bytes) {
			size_t n = s->pending_bytes;
			s->pending_bytes = 0;
			s->passing = true;
			s->behind = s->confirm_slow = s->clear = false;
			memcpy(s->raw, s->pending, n);
			pthread_mutex_unlock(&mu);
			if (!s->passed++)
				printf("bluetooth: AAC passthrough rate=%u limit=%u\n", s->rate, s->limit);
			latm(s, n);
			goto packet;
		}
		bands = s->bands;
		unsigned available = (s->head - s->tail) / 2;
		if (available < frames || partial(s, available, mtu)) {
			pthread_mutex_unlock(&mu);
			return 0;
		}
		bool variable = !s->aac || (s->vbr && s->aac_peak > AAC_SINGLE);
		bool adapted = variable && adapt(s, available, mtu);
		if (!s->aac) {
			bytes = sbc_get_frame_size(&s->frame);
			unsigned most = packet_frames(&s->frame, mtu) * 128;
			frames = available < most ? available / 128 * 128 : most;
		}
		/* The producer can refill the queue before the next call. */
		if (available - frames < SHORT_QUEUE)
			s->behind = s->confirm_slow = false;
		unsigned index = s->tail % QUEUE;
		size_t first = contiguous(index, frames * 2);
		memcpy(s->pcm, s->queue + index, first * sizeof(*s->pcm));
		if (first < frames * 2)
			memcpy(s->pcm + first, s->queue, (frames * 2 - first) * sizeof(*s->pcm));
		s->tail += frames * 2;
		if (s->aac && (s->passing || !s->enc))
			s->aac_measured = s->aac_bytes = s->aac_frames = 0;
		s->passing = false;
		if (s->packed && !bands) {
			/* dsp: the ARM's filter builds its state from the history too. */
			s->sbc = (struct bt_sbc){.offloaded = s->sbc.offloaded, .fallback = s->sbc.fallback,
			        .dsp = true};
			memcpy(s->sbc.history, s->before, sizeof(s->sbc.history));
		}
		pthread_mutex_unlock(&mu);
		if (adapted && s->aac) {
			if (s->enc && !aacenc_limit(s->enc, aac_budget(s), 0))
				return -EIO;
			s->aac_bytes = s->aac_frames = 0;
			printf("bluetooth: AAC peak %u bytes, queued %u, sent %lu and waited %lu of %lu ms\n",
			       aac_budget(s), available, (unsigned long)s->carried,
			       (unsigned long)s->waited, (unsigned long)s->watched);
		} else if (adapted)
			printf("bluetooth: SBC bitpool %u, step %u, queued %u, sent %lu and waited %lu of %lu ms\n",
			       s->frame.bitpool, s->slower, available, (unsigned long)s->carried,
			       (unsigned long)s->waited, (unsigned long)s->watched);
		if (s->aac) {
			int rc = latm(s, 0);
			if (rc <= 0)
				return rc;
		}
	}
packet:
	memcpy(out, (uint8_t[12]) {0x80,96,s->seq >> 8,s->seq,s->timestamp >> 24,
		s->timestamp >> 16,s->timestamp >> 8,s->timestamp,'F','W','8','9'}, 12);
	s->seq++;
	if (s->aac) {
		size_t n = s->length - s->offset;
		if (n > mtu - 12)
			n = mtu - 12;
		memcpy(out + 12, s->latm + s->offset, n);
		s->offset += n;
		if (s->offset == s->length) {
			out[1] |= 128;
			s->offset = s->length = 0;
			s->timestamp += frames;
		}
		return 12 + n;
	}
	s->packed = bands;
	out[12] = frames / 128;
	for (unsigned i = 0; i < out[12]; i++) {
		int16_t *pcm = s->pcm + i * 256;
		uint8_t *dst = out + 13 + i * bytes;
		if (bands ? bt_sbc_pack(pcm, &s->frame, dst, bytes) :
		            bt_sbc_encode(&s->sbc, pcm, &s->frame, dst, bytes))
			return -EMSGSIZE;
	}
	if (bands)
		s->sbc.offloaded += frames / 128;
	s->timestamp += frames;
	return 13 + out[12] * bytes;
}

/* Prefer SBC so the ARM need not encode AAC while decoding the song.
 * Keep an AAC sink in case SBC is unavailable or rejected. */
static int command(struct avdtp_client *c, uint8_t *out, unsigned signal) {
	c->expected = signal;
	c->transaction += 16;
	out[0] = c->transaction;
	out[1] = signal;
	out[2] = c->remote;
	return signal == 1 ? 2 : 3;
}

int avdtp_discover(struct avdtp_client *c, uint8_t *out) {
	pthread_mutex_lock(&mu);
	c->source_rate = source_rate;
	c->source_bitrate = source_bitrate;
	pthread_mutex_unlock(&mu);
	return command(c, out, 1);
}

int avdtp_start(struct avdtp_client *c, uint8_t *out) {
	return command(c, out, 7);
}

static int select_codec(struct avdtp_client *c, uint8_t *out, unsigned id, const uint8_t *conf) {
	size_t bytes = id == SBC ? 10 : 12;
	if (!configure(id, conf, bytes, c->preferred))
		return -ENOTSUP;
	command(c, out, 3);
	out[3] = id << 2;
	memcpy(out + 4, conf, bytes);
	return 4 + bytes;
}

static bool can_pass(const struct avdtp_client *c, const uint8_t *cfg) {
	return cfg[6] == 0x40 && (cfg[9] & 128) && c->source_rate == (cfg[7] ? 44100u : 48000u) &&
	       c->source_bitrate && c->source_bitrate <= aac_rate_limit(cfg);
}

/* A headset may advertise several AAC endpoints. Prefer one that takes the
 * track unchanged, then the one allowing the most bits. Keep ties stable. */
static bool prefer_aac(const struct avdtp_client *c, const uint8_t *cfg) {
	if (!c->aac_id)
		return true;
	bool direct = can_pass(c, cfg);
	if (direct != can_pass(c, c->aac))
		return direct;
	return aac_rate_limit(cfg) > aac_rate_limit(c->aac);
}

static int next_sink(struct avdtp_client *c, uint8_t *out) {
	if (c->next < c->count) {
		c->remote = c->seid[c->next++];
		return command(c, out, 2);
	}
	bool compatible = can_pass(c, c->aac);
	bool sbc = c->preferred != 2 && (c->preferred || !compatible);
	if (c->aac_id && (!sbc || !c->sbc_id)) {
		c->remote = c->aac_id;
		c->aac_id = 0;
		/* For a low peak, the normal 128 kbit/s reservoir gives difficult
		 * frames more room. Keep VBR when the track can pass through. */
		if (!compatible && aac_rate_limit(c->aac) < AAC_HIGH_MIN)
			aac_set_rate(c->aac, AAC_DEFAULT, false);
		int ret = select_codec(c, out, AAC, c->aac);
		if (ret > 0 && !(c->aac[9] & 128)) {
			/* Configure the actual rate, including with an older encoder.
			 * A sink rejecting a higher rate gets one try at the default. */
			aac_set_rate(out + 4, stream->aac_bitrate, false);
			if (stream->aac_bitrate > AAC_DEFAULT) {
				c->aac_id = c->remote;
				aac_set_rate(c->aac, AAC_DEFAULT, false);
			}
		}
		if (ret != -ENOTSUP || !c->sbc_id)
			return ret;
		puts("bluetooth: no AAC encoder, SBC instead");
	}
	if (!c->sbc_id)
		return -ENOTSUP;
	c->remote = c->sbc_id;
	c->sbc_id = 0;
	return select_codec(c, out, SBC, c->sbc);
}

static int capabilities(struct avdtp_client *c, const uint8_t *p, size_t n, uint8_t *out) {
	while (n >= 2) {
		size_t len = p[1] + 2;
		if (len > n)
			return -EPROTO;
		if (p[0] == 7 && len == 8 && !p[2] && !p[3] &&
		    (p[4] & 0x30) && (p[4] & 3) && (p[5] & 0x15) == 0x15 &&
		    p[6] <= p[7] && p[6] <= 53 && p[7] >= 2) {
			uint8_t cfg[10];
			memcpy(cfg, caps[SBC], sizeof(cfg));
			cfg[6] = (p[4] & 0x20 ? 0x20 : 0x10) | (p[4] & 1 ? 1 : 2);
			cfg[8] = p[6] < 2 ? 2 : p[6];
			cfg[9] = p[7] > 53 ? 53 : p[7];
			if (!c->sbc_id) {
				memcpy(c->sbc, cfg, sizeof(cfg));
				c->sbc_id = c->remote;
				c->supported |= SINK_SBC;
				if (cfg[9] > BITPOOL)
					c->supported |= SINK_SBC_HIGH;
			}
		}
		if (p[0] == 7 && len == 10 && !p[2] && p[3] == 2 && (p[4] & 0xc0) &&
		    (p[6] & 4) && ((p[5] & 1) || (p[6] & 0x80))) {
			unsigned max = ((p[7] & 127) << 16) | (p[8] << 8) | p[9];
			uint8_t cfg[12] = {1,0,7,8,0,2,0x80,1,4};
			if (p[4] & 0x40)
				cfg[6] = 0x40;
			if (p[7] & 128)
				aac_set_rate(cfg, max && max < 327680 ? max : 327680, true);
			else if (max >= AAC_HIGH_MIN)
				aac_set_rate(cfg, max < AAC_FIXED_MAX ? max : AAC_FIXED_MAX, false);
			else
				aac_set_rate(cfg, AAC_DEFAULT, false);
			if (!(p[5] & 1) || (c->source_rate == 48000 && (p[6] & 0x80))) {
				cfg[7] = 0;
				cfg[8] = 0x84;
			}
			if ((!max || max >= AAC_DEFAULT) && prefer_aac(c, cfg)) {
				memcpy(c->aac, cfg, sizeof(cfg));
				c->aac_id = c->remote;
				c->supported |= SINK_AAC;
			}
		}
		n -= len;
		p += len;
	}
	return next_sink(c, out);
}

int avdtp_response(struct avdtp_client *c, const uint8_t *p, size_t n, uint8_t *out) {
	if (n < 2 || (p[0] & 0xfc) != c->transaction || p[1] != c->expected)
		return -EPROTO;
	/* Both sides can send Start at once. If we already accepted theirs,
	 * a Bad State response to ours leaves that stream running. */
	if (c->expected == 7 && (p[0] & 3) == 3 && n == 4 && p[2] == c->remote &&
	    p[3] == 0x31 && stream && stream->playing) {
		c->expected = 0;
		return 0;
	}
	if ((p[0] & 3) != 2) {
		if (c->expected == 2 || c->expected == 3) {
			avdtp_reset();
			return next_sink(c, out);
		}
		return -ECONNREFUSED;
	}
	switch (c->expected) {
	case 1:
		for (size_t i = 2; i + 1 < n && c->count < sizeof(c->seid); i += 2)
			if (p[i] >= 4 && p[i] < 252 && !(p[i] & 3) && p[i+1] == 8)
				c->seid[c->count++] = p[i];
		return next_sink(c, out);
	case 2:
		return capabilities(c, p + 2, n - 2, out);
	case 3:
		return command(c, out, 6);
	case 6:
		if (!stream)
			return -EPROTO;
		c->expected = 0;
		stream->open = true;
		return 0;
	case 7:
		if (!stream)
			return -EPROTO;
		c->expected = 0;
		if (!stream->playing)
			set_playing(true);
		return 0;
	default:
		return -EPROTO;
	}
}

void avdtp_format(unsigned *rate, bool *aac, unsigned *kbps) {
	pthread_mutex_lock(&mu);
	if (stream && stream->playing) {
		*rate = stream->rate;
		*aac = stream->aac;
		unsigned bps = stream->aac_measured ? stream->aac_measured : stream->aac_bitrate;
		if (!stream->aac)
			bps = sbc_get_frame_bitrate(&stream->frame);
		else if (stream->passing)
			bps = source_bitrate;
		*kbps = (bps + 500) / 1000;
	}
	pthread_mutex_unlock(&mu);
}

static bool player_key(unsigned key) {
	switch (key) {
	case BT_VOLUME_UP: case BT_VOLUME_DOWN: case BT_PLAY: case BT_STOP:
	case BT_PAUSE: case BT_NEXT: case BT_PREVIOUS:
		return true;
	default:
		return false;
	}
}

int avrcp_command(const uint8_t *p, size_t n, uint8_t out[AVRCP_REPLY]) {
	if (n >= 3 && (p[0] & 15) == 2) {
		volume_reply(p, n);
		return 0;
	}
	return avrcp_target(p, n, out, player_command, player_key);
}
