/* SPDX-License-Identifier: MIT */
/*
 * mediad's service thread (mediad/daemon.h): the bus, the scan between requests, and the player
 * glue to audiod.
 *
 * audiod numbers every track it opens; the glue remembers the number of the track it opened
 * (atrack) and ignores audiod's events about other tracks, so the stale state events of a
 * replaced track, or a file another client opened, don't move the queue. The numbers only grow
 * (and may wrap): a TRACK event with an older one is of a track mediad replaced since. The one after
 * an END with next_started is the preloaded track (its gapless flag is clear when the output
 * restarted at another rate). Any other new track was opened by another client: the queue
 * stops where it is (mediad's state becomes "stopped", the queue stays).
 *
 * At the end of a track audiod either goes on into the preloaded next one (END with
 * next_started: mediad moves on) or stops (no next, or the next couldn't be opened): mediad then
 * opens the next track itself. A track that can't be opened is reported to mediad as failed,
 * between two messages (mediad's calls into the player must not nest).
 *
 * Player calls made while a request is handled are queued and run after the reply: opening a
 * track can take longer than a client waits (on hardware, seconds), and the client only needs to
 * know the queue was set. The preload of the next track waits PRELOAD_AFTER_MS more: mediad
 * answers nothing while audiod opens a file, and the screens a new song brings up ask mediad
 * right away (doc/mediad.md, "Opening a track").
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "audiod/audiod.h"
#include "bus/bus.h"
#include "mediad/daemon.h"
#include <platform/lagtrace.h>
#include <platform/rtc.h>
#include <safefile/safefile.h>
#include "settings/settings.h"
#include "storaged/storaged.h"
#include "tags/tags.h"

#define CALL_MS          3000
/* The queue isn't saved until this long after the last request: on a full volume it takes seconds,
 * and the UI waits for the answer to its next one. */
#ifndef SAVE_QUIET_MS
#define SAVE_QUIET_MS 2000
#endif
/* The UI reads a folder of thousands of files on its own thread. A scan in turns with it, over the
 * driver's one sector buffer, made that ten times as long, up to the watchdog's switch-off. */
#define HELD_MS 20
#ifndef SAVE_EVERY_MS /* the host test's is shorter */
#define SAVE_EVERY_MS 60000
#endif
#ifndef STACK_SIZE /* the host test's frames are larger */
#define STACK_SIZE 16384
#endif
#ifndef DEPTH
#define DEPTH 16
#endif
#define PRELOAD_AFTER_MS 500
/* A card that dropped out may be back: storaged probes again for 14 s (1, 3 and 10 s apart), and a
 * probe takes up to a second. A scan before that would take the card's songs out of the queue. */
#define CARD_BACK_MS 20000
#define LOST_MS      10000 /* from a song's failure to storaged's word that the card is out */
#define PLAYS_MS     3000  /* a song that got here was not cut off by a pulled card */

enum {
	KEY_LEGACY = 1,
	KEY_INDEX_LEGACY = 2, /* the legacy encoding of the last complete scan */
};

static const struct settings_key media_keys[] = {
        SETTINGS_KEY_INT(KEY_LEGACY, "legacy", TAGS_LEGACY_LATIN1, 0, TAGS_LEGACY_CP1251),
        SETTINGS_KEY_INT(
                KEY_INDEX_LEGACY, "index_legacy", TAGS_LEGACY_LATIN1, 0, TAGS_LEGACY_CP1251),
};

static const struct settings_ns media_ns = {
        .name = "media",
        .id = SETTINGS_NS_MEDIA,
        .version = 1,
        .keys = media_keys,
        .n_keys = sizeof(media_keys) / sizeof(media_keys[0]),
};

struct daemon {
	struct mediad_daemon_config cfg;
	struct mediad *md;
	struct bus *bus;
	struct settings *set;
	uint8_t legacy;      /* the setting */
	uint8_t scan_legacy; /* the running scan's */
	pthread_t thread;
	pthread_mutex_t mu;
	pthread_cond_t cv;
	bool started, quit;
	int start_err;

	uint32_t atrack;   /* audiod's number of the track mediad opened; 0: none */
	uint32_t broken;   /* the track that audiod couldn't read to its end */
	uint8_t astate;    /* audiod's last state for atrack */
	bool on_card, next_on_card; /* the files audiod has open: atrack and the preloaded track */
	bool fail_pending; /* the track just opened can't be played */
	bool busy_pending; /* audiod refused it: the sound is in use */
	bool at_end;       /* audiod stopped at the end: preloading would start playback */
	bool follow;       /* audiod went on into the preloaded track: its TRACK event is ours */
	bool card_away;    /* a PC has it */
	bool card_gone;    /* it was removed less than CARD_BACK_MS ago: no scan until gone_ms */
	uint32_t gone_ms;
	/* Where the queue was when a song on the card first failed: a pulled card's songs fail before
	   storaged tells that it is out. */
	struct {
		bool set;
		uint32_t pos, position_ms, generation;
		uint32_t until_ms;
	} lost;
	bool rescan;       /* a scan is wanted once the running one ends, or the card is settled */
	bool scanning;
	int scan_result; /* of the last scan: 0 or a MEDIAD_E* */
	bool dirty;      /* the queue changed since it was saved */
	int save_err;    /* the last save's: an error is logged once */
	uint32_t save_ms;
	uint32_t asked_ms; /* the last request */

	bool defer; /* a request is being handled: player calls wait for the reply */
	unsigned int n_ops;
	struct deferred_op {
		enum { OP_PLAY, OP_PRELOAD, OP_STOP } kind;
		uint32_t track, start_ms;
		char path[MDX_PATH_MAX];
	} ops[3];
	/* The preload waiting for its time (preload_ms). */
	bool preload_set;
	uint32_t preloaded_for; /* audiod track whose successor we installed */
	uint32_t preload_ms;
	struct deferred_op preload;
};

static struct daemon *dmn;

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* --- Player: audiod ------------------------------------------------------------------------ */

static bool deferred(struct daemon *d, int kind, uint32_t track, const char *path, uint32_t start_ms) {
	if (!d->defer)
		return false;
	if (d->n_ops == sizeof(d->ops) / sizeof(d->ops[0])) {
		memmove(&d->ops[0], &d->ops[1], sizeof(d->ops) - sizeof(d->ops[0]));
		d->n_ops--;
	}
	struct deferred_op *o = &d->ops[d->n_ops++];
	o->kind = kind;
	o->track = track;
	o->start_ms = start_ms;
	snprintf(o->path, sizeof(o->path), "%s", path ? path : "");
	return true;
}

static bool card_path(const char *path) {
	return !strncmp(path, MEDIAD_ROOT_CARD "/", sizeof(MEDIAD_ROOT_CARD));
}

static void op_play(void *ctx, uint32_t track, const char *path, uint32_t start_ms) {
	struct daemon *d = ctx;
	if (deferred(d, OP_PLAY, track, path, start_ms))
		return;
	d->preload_set = d->fail_pending = d->busy_pending = false;
	struct audiod_status st = {0};
	const struct audiod_open open = {.play = 1, .start_ms = start_ms};
	int err = audiod_client_open_slot(d->bus, path, &open, &st, CALL_MS);
	if (LAG_MARKED(LAG_MEDIAD))
		LAG_MARK(LAG_OPEN);
	/* audiod keeps the song before when it can't read a MIDI file: op_stop won't know it. */
	if (err && d->atrack)
		audiod_client_call(d->bus, AUDIOD_REQ_STOP, NULL, 0, NULL, CALL_MS);
	d->atrack = err ? 0 : st.track;
	d->on_card = card_path(path);
	d->next_on_card = false;
	d->astate = err ? AUDIOD_STOPPED : AUDIOD_PLAYING;
	d->at_end = d->follow = false;
	d->busy_pending = err == -EBUSY;
	d->fail_pending = err && !d->busy_pending;
	d->dirty = true;
}

static void cancel_next(struct daemon *d) {
	struct audiod_msg m = {.u.value = d->atrack};
	audiod_client_call(d->bus, AUDIOD_REQ_CANCEL_NEXT, &m, sizeof(m.u.value), NULL, CALL_MS);
	d->preloaded_for = 0;
	d->next_on_card = false;
}

static void op_preload(void *ctx, uint32_t track, const char *path) {
	struct daemon *d = ctx;
	if (deferred(d, OP_PRELOAD, track, path, 0))
		return;
	if (d->atrack && d->preloaded_for == d->atrack && !d->at_end && !d->follow) {
		/* Editing a later item must not enqueue the same song twice if the
		 * decoder already reached the successor while playback was paused. */
		if (track == d->preload.track && !strcmp(path, d->preload.path))
			return;
		cancel_next(d);
	}
	d->preload_set = track != MDX_NONE && !d->at_end && d->atrack;
	if (!d->preload_set)
		return;
	d->preload.track = track;
	snprintf(d->preload.path, sizeof(d->preload.path), "%s", path);
	d->preload_ms = now_ms() + PRELOAD_AFTER_MS;
}

static void preload_due(struct daemon *d) {
	if (!d->preload_set || (int32_t)(now_ms() - d->preload_ms) < 0)
		return;
	d->preload_set = false;
	if (d->at_end || !d->atrack)
		return;
	/* A next track that can't be opened is found again when the current one ends. */
	const struct audiod_open open = {.slot = 1, .after_track = d->atrack};
	if (audiod_client_open_slot(d->bus, d->preload.path, &open, NULL, CALL_MS) == 0) {
		d->preloaded_for = d->atrack;
		d->next_on_card = card_path(d->preload.path);
	}
	if (LAG_MARKED(LAG_MEDIAD))
		LAG_MARK(LAG_PRELOAD);
}

static void op_stop(void *ctx) {
	struct daemon *d = ctx;
	if (deferred(d, OP_STOP, 0, NULL, 0))
		return;
	d->preload_set = d->fail_pending = d->busy_pending = false;
	/* Without a track of mediad's, what plays is another client's. */
	if (d->atrack)
		audiod_client_call(d->bus, AUDIOD_REQ_STOP, NULL, 0, NULL, CALL_MS);
	d->atrack = 0;
	d->astate = AUDIOD_STOPPED;
	d->dirty = true;
}

static const struct mediad_player_ops player_ops = {
        .play = op_play, .preload = op_preload, .stop = op_stop};

/* --- Events to the bus --------------------------------------------------------------------- */

static void ev_library(void *ctx, uint32_t generation, uint32_t tracks) {
	struct daemon *d = ctx;
	struct mediad_msg m;
	memset(&m, 0, sizeof(m));
	m.type = MEDIAD_EVT_LIBRARY;
	m.u.status.generation = generation;
	m.u.status.tracks = tracks;
	bus_publish(d->bus, BUS_TOPIC_MEDIA, MEDIAD_EVT_LIBRARY, &m, sizeof(m));
}

static void ev_now(void *ctx, const struct mediad_now *now) {
	struct daemon *d = ctx;
	struct mediad_msg m;
	memset(&m, 0, sizeof(m));
	m.type = MEDIAD_EVT_NOW;
	m.u.now.generation = now->generation;
	m.u.now.track = now->track;
	m.u.now.pos = now->pos;
	m.u.now.len = now->len;
	m.u.now.position_ms = now->position_ms;
	m.u.now.state = now->state;
	m.u.now.shuffle = now->shuffle;
	m.u.now.repeat = now->repeat;
	if (LAG_MARKED(LAG_MEDIAD))
		LAG_MARK(LAG_NOW_SENT);
	bus_publish(d->bus, BUS_TOPIC_MEDIA, MEDIAD_EVT_NOW, &m, sizeof(m));
}

static const struct mediad_events events = {.library_changed = ev_library, .now_playing = ev_now};

/* --- A card that is out ---------------------------------------------------------------------- */

/* Out, or with a PC: every song on it fails, and none of them is damaged. */
static bool card_out(struct daemon *d) {
	return d->card_gone || d->card_away || access(MEDIAD_ROOT_CARD, F_OK) < 0;
}

static bool lost_valid(struct daemon *d) {
	if (d->lost.set && (int32_t)(now_ms() - d->lost.until_ms) >= 0)
		d->lost.set = false;
	return d->lost.set;
}

/* The current song, on the card, failed. */
static void lose_place(struct daemon *d) {
	if (!lost_valid(d)) {
		struct mediad_now now;
		mediad_now(d->md, &now);
		d->lost.set = true;
		d->lost.pos = now.pos;
		d->lost.position_ms = now.position_ms;
		d->lost.generation = now.generation;
	}
	d->lost.until_ms = now_ms() + LOST_MS;
}

/* Back to where the first song failed; nothing plays. */
static void find_place(struct daemon *d) {
	struct mediad_now now;
	mediad_now(d->md, &now);
	if (d->lost.set && now.generation == d->lost.generation)
		mediad_queue_place(d->md, d->lost.pos, d->lost.position_ms);
	else
		mediad_player_event(d->md, MEDIAD_PE_STOPPED, now.position_ms);
	d->lost.set = false;
	d->dirty = true;
}

/* --- audiod's events ----------------------------------------------------------------------- */

static void save(struct daemon *d) {
	int err = mediad_save_state(d->md);
	if (err != d->save_err && err)
		printf("mediad: queue not saved %d\n", err);
	d->save_err = err;
	d->dirty = false;
	d->save_ms = now_ms();
}

/* How long until a changed queue is to be saved, 0 if it is due. */
static int32_t save_in(const struct daemon *d) {
	uint32_t now = now_ms();
	int32_t left = (int32_t)(d->asked_ms + SAVE_QUIET_MS - now);
	if (d->astate == AUDIOD_PLAYING) {
		int32_t every = (int32_t)(d->save_ms + SAVE_EVERY_MS - now);
		left = every > left ? every : left;
	}
	return left > 0 ? left : 0;
}

/* audiod has the queue's track no more: the queue keeps it and the last position reported. */
static void track_gone(struct daemon *d) {
	struct mediad_now now;

	mediad_now(d->md, &now);
	d->preload_set = d->busy_pending = false;
	d->atrack = 0;
	d->astate = AUDIOD_STOPPED;
	mediad_player_event(d->md, MEDIAD_PE_STOPPED, now.position_ms);
	save(d);
}

/* Another client stopped audiod. The event names no track, so one from before mediad's track was
 * opened looks the same: audiod is asked. */
static void stopped_elsewhere(struct daemon *d) {
	struct audiod_status st;

	if (audiod_client_call(d->bus, AUDIOD_REQ_STATUS, NULL, 0, &st, CALL_MS) == 0 && !st.track)
		track_gone(d);
}

static void on_state(struct daemon *d, const struct audiod_status *st) {
	if (!d->atrack)
		return;
	if (!st->track && st->state == AUDIOD_STOPPED) {
		stopped_elsewhere(d);
		return;
	}
	if (st->track != d->atrack)
		return;
	if (st->state == d->astate) {
		if (st->state == AUDIOD_PLAYING) {
			/* One damaged song, and the next one plays. */
			if (st->position_ms > PLAYS_MS && d->broken != d->atrack)
				d->lost.set = false;
			mediad_player_event(d->md, MEDIAD_PE_POSITION, st->position_ms);
			d->dirty = true;
		}
		return;
	}
	d->astate = st->state;
	switch (st->state) {
		case AUDIOD_PLAYING:
			mediad_player_event(d->md, MEDIAD_PE_PLAYING, st->position_ms);
			break;
		case AUDIOD_PAUSED:
			mediad_player_event(d->md, MEDIAD_PE_PAUSED, st->position_ms);
			d->dirty = true;
			break;
		default:
			/* The end of the track is handled by its END event. */
			if (!d->at_end) {
				mediad_player_event(d->md, MEDIAD_PE_STOPPED, st->position_ms);
				save(d); /* the phone may be switching off */
			}
			break;
	}
}

static void on_track(struct daemon *d, uint32_t track) {
	if (d->atrack && (int32_t)(track - d->atrack) <= 0)
		return;
	/* The preloaded track (gapless, or after a restart at a new rate). */
	if (d->follow && d->atrack) {
		d->follow = false;
		d->atrack = track;
		d->on_card = d->next_on_card;
		d->next_on_card = false;
		d->astate = AUDIOD_PLAYING;
		return;
	}
	/* Another client opened a file (a game's sound): the queue stops where it is. */
	if (d->atrack)
		track_gone(d);
}

static void on_end(struct daemon *d, uint32_t track, bool next_started) {
	if (!d->atrack || track != d->atrack)
		return;
	if (next_started) {
		LAG_START(LAG_AUTO);
		d->follow = true;
		mediad_player_event(d->md, MEDIAD_PE_ENDED, 0);
		d->dirty = true;
		return;
	}
	if (d->broken == track && d->on_card && card_out(d)) {
		d->atrack = 0;
		d->astate = AUDIOD_STOPPED;
		lose_place(d);
		find_place(d);
		return;
	}
	uint32_t up = mediad_upcoming(d->md);
	d->at_end = true;
	mediad_player_event(d->md, MEDIAD_PE_ENDED, 0);
	d->at_end = false;
	if (up != MDX_NONE) {
		mediad_resume(d->md);
	} else {
		d->atrack = 0;
		d->astate = AUDIOD_STOPPED;
	}
	d->dirty = true;
}

static void playback_in(struct daemon *d, const struct bus_msg *m) {
	const struct audiod_msg *a = (const struct audiod_msg *)m->data;
	switch (m->h.type) {
		case AUDIOD_EVT_STATE:
			on_state(d, &a->u.state);
			break;
		case AUDIOD_EVT_TRACK:
			on_track(d, a->u.track.track);
			break;
		case AUDIOD_EVT_ERROR:
			if (a->u.error.source == AUDIOD_ERROR_FILE && d->atrack && d->on_card &&
			        a->u.error.track == d->atrack) {
				d->broken = d->atrack;
				lose_place(d);
			}
			break;
		case AUDIOD_EVT_END:
			on_end(d, a->u.end.track, a->u.end.next_started);
			break;
		default:
			break;
	}
}

/* --- Requests and the scan ----------------------------------------------------------------- */

static void scan_start(struct daemon *d) {
	if (d->scanning || d->card_away || d->card_gone) {
		d->rescan = true;
		return;
	}
	d->rescan = false;
	d->scanning = mediad_scan_start(d->md) == MEDIAD_EOK;
	if (d->scanning)
		d->scan_legacy = d->legacy;
}

static void scan_end(struct daemon *d) {
	if (d->scanning)
		mediad_scan_abort(d->md);
	d->scanning = false;
}

static void scan_step(struct daemon *d) {
	int r = mediad_scan_step(d->md, 1);
	if (r > 0)
		return;
	d->scanning = false;
	d->scan_result = r;
	struct mediad_scan_stats st;
	mediad_scan_stats(d->md, &st);
	printf("mediad: scan %d in %u ms, %u files, %u read\n", r, (unsigned)st.elapsed_ms,
	        (unsigned)st.files, (unsigned)st.parsed);
	if (r == MEDIAD_EOK && d->set && settings_get_int(d->set, KEY_INDEX_LEGACY) != d->scan_legacy)
		settings_set_int(d->set, KEY_INDEX_LEGACY, d->scan_legacy);
	if (d->rescan)
		scan_start(d);
}

static int16_t set_legacy(struct daemon *d, uint8_t legacy) {
	if (legacy == MEDIAD_LEGACY_GET || legacy == d->legacy)
		return MEDIAD_EOK;
	if (legacy > TAGS_LEGACY_CP1251)
		return MEDIAD_EINVAL;
	if (d->set && settings_set_int(d->set, KEY_LEGACY, legacy) < 0)
		return MEDIAD_EIO;
	d->legacy = legacy;
	mediad_set_legacy(d->md, legacy, false);
	scan_start(d);
	return MEDIAD_EOK;
}

/* MEDIAD_REQ_STOP: playback stops where it is, the queue keeps the track and the position
 * (MEDIAD_REQ_PLAY resumes there; a store write, D111). audiod's stop forgets the position, so it
 * is read first, and the stop's own state event is not taken for one. */
static int16_t stop_here(struct daemon *d) {
	struct audiod_status st;
	struct mediad_now now;
	mediad_now(d->md, &now);
	d->fail_pending = false;
	if (!d->atrack) {
		/* Between two songs: the next one doesn't start. */
		if (now.state == MEDIAD_PLAYING)
			mediad_player_event(d->md, MEDIAD_PE_STOPPED, now.position_ms);
		return MEDIAD_EOK;
	}
	uint32_t pos = now.position_ms; /* the last one told, when audiod was stopped already */
	if (audiod_client_call(d->bus, AUDIOD_REQ_STATUS, NULL, 0, &st, CALL_MS) == 0 &&
	        st.track == d->atrack)
		pos = st.position_ms;
	d->preload_set = false;
	d->atrack = 0;
	d->astate = AUDIOD_STOPPED;
	int err = audiod_client_call(d->bus, AUDIOD_REQ_STOP, NULL, 0, NULL, CALL_MS);
	mediad_player_event(d->md, MEDIAD_PE_STOPPED, pos);
	save(d);
	return err ? MEDIAD_EIO : MEDIAD_EOK;
}

static bool mutates(uint16_t type) {
	switch (type) {
		case MEDIAD_REQ_QUEUE_SET:
		case MEDIAD_REQ_QUEUE_ADD:
		case MEDIAD_REQ_QUEUE_ADD_VIEW:
		case MEDIAD_REQ_QUEUE_REMOVE:
		case MEDIAD_REQ_QUEUE_CLEAR:
		case MEDIAD_REQ_QUEUE_JUMP:
		case MEDIAD_REQ_NEXT:
		case MEDIAD_REQ_PREV:
		case MEDIAD_REQ_SHUFFLE:
		case MEDIAD_REQ_REPEAT:
		case MEDIAD_REQ_PLAY:
		case MEDIAD_REQ_PLAY_FILE:
			return true;
		default:
			return false;
	}
}

static bool plays(uint16_t type) {
	switch (type) {
		case MEDIAD_REQ_QUEUE_SET:
		case MEDIAD_REQ_QUEUE_JUMP:
		case MEDIAD_REQ_NEXT:
		case MEDIAD_REQ_PREV:
		case MEDIAD_REQ_PLAY:
		case MEDIAD_REQ_PLAY_FILE:
			return true;
		default:
			return false;
	}
}

static bool sound_busy(struct daemon *d) {
	struct audiod_status st;

	return audiod_client_call(d->bus, AUDIOD_REQ_STATUS, NULL, 0, &st, CALL_MS) == 0 &&
	       st.flags & AUDIOD_FLAG_BUSY;
}

/* audiod will refuse the song that the request chose: a MIDI file while a recording mixes in what
 * plays. */
static bool song_refused(struct daemon *d) {
	struct audiod_status st;

	for (unsigned int i = 0; i < d->n_ops; i++)
		if (d->ops[i].kind == OP_PLAY && audiod_is_midi(d->ops[i].path))
			return audiod_client_call(d->bus, AUDIOD_REQ_STATUS, NULL, 0, &st, CALL_MS) == 0 &&
			       st.flags & AUDIOD_FLAG_NO_MIDI;
	return false;
}

static void request_in(struct daemon *d, const struct bus_msg *m) {
	struct mediad_msg req, reply;
	memset(&req, 0, sizeof(req));
	memcpy(&req, m->data, sizeof(req));
	req.type = m->h.type;
	if (req.type == MEDIAD_REQ_NEXT || req.type == MEDIAD_REQ_PREV ||
	        ((req.type == MEDIAD_REQ_QUEUE_SET || req.type == MEDIAD_REQ_PLAY_FILE) &&
	                LAG_MARKED(LAG_CALL)))
		LAG_MARK(LAG_MEDIAD);
	if (req.type == MEDIAD_REQ_RESCAN) {
		scan_start(d);
		memset(&reply, 0, sizeof(reply));
		reply.type = req.type;
	} else if (req.type == MEDIAD_REQ_STOP) {
		memset(&reply, 0, sizeof(reply));
		reply.type = req.type;
		reply.status = stop_here(d);
		if (req.u.item.flag == MEDIAD_STOP_OFF) {
			if (d->dirty)
				save(d);
			if (d->save_err || !mediad_saved(d->md))
				reply.status = MEDIAD_EIO;
		}
	} else if (req.type == MEDIAD_REQ_LEGACY) {
		memset(&reply, 0, sizeof(reply));
		reply.type = req.type;
		reply.status = set_legacy(d, req.u.item.flag);
		reply.u.item.flag = d->legacy;
	} else if (plays(req.type) && sound_busy(d)) {
		/* The answer goes out before the player is asked: only now can the user be told. */
		memset(&reply, 0, sizeof(reply));
		reply.type = req.type;
		reply.status = MEDIAD_ESOUND;
	} else {
		if (mutates(req.type))
			d->lost.set = false;
		d->defer = true;
		mediad_handle(d->md, &req, &reply);
		d->defer = false;
		if (plays(req.type) && song_refused(d))
			reply.status = MEDIAD_ESOUND;
	}
	if (m->h.kind != BUS_K_SEND)
		bus_reply(d->bus, m, reply.status, &reply, sizeof(reply));
	d->asked_ms = now_ms();
	if (mutates(req.type))
		d->dirty = true;
	for (unsigned int i = 0; i < d->n_ops; i++) {
		struct deferred_op *o = &d->ops[i];
		if (o->kind == OP_PLAY)
			op_play(d, o->track, o->path, o->start_ms);
		else if (o->kind == OP_PRELOAD)
			op_preload(d, o->track, o->path);
		else
			op_stop(d);
	}
	d->n_ops = 0;
}

/* A file another client opened: mediad doesn't know its path. */
static void stop_other_on_card(struct daemon *d) {
	struct audiod_status st;

	if (d->cfg.card_in_use && d->cfg.card_in_use() &&
	        audiod_client_call(d->bus, AUDIOD_REQ_STATUS, NULL, 0, &st, CALL_MS) == 0 && st.track)
		audiod_client_call(d->bus, AUDIOD_REQ_STOP, NULL, 0, NULL, CALL_MS);
}

/* The card was pulled: its song stops where it is. */
static void card_pulled(struct daemon *d) {
	if (card_path(d->preload.path))
		d->preload_set = false;
	if (d->next_on_card && d->atrack && !d->on_card)
		cancel_next(d);
	if (d->atrack && d->on_card)
		stop_here(d);
	if (!d->atrack && lost_valid(d))
		find_place(d);
	d->lost.set = false;
}

/* A PC wants the card: closes what a scan and the player have open on it, a paused song too. No scan
 * until it is back: one without its songs would take them out of the queue. */
static void leave_card(struct daemon *d) {
	scan_end(d);
	mediad_drive_out(d->md, MEDIAD_ROOT_CARD);
	d->card_away = true;
	d->card_gone = false;
	if (card_path(d->preload.path))
		d->preload_set = false;
	if (!d->atrack)
		stop_other_on_card(d);
	else if (d->on_card || d->next_on_card)
		stop_here(d);
}

static void storage_in(struct daemon *d, const struct bus_msg *m) {
	struct storaged_card card = {0};
	switch (m->h.type) {
		case STORAGED_EVT_LEAVING:
			leave_card(d);
			break;
		case STORAGED_EVT_MOUNTED:
		case STORAGED_EVT_REMOVED:
		case STORAGED_EVT_FAILED:
			memcpy(&card, m->data, sizeof(card));
			if (card.state == STORAGED_USB) {
				if (!d->card_away)
					leave_card(d);
				break;
			}
			if (m->h.type == STORAGED_EVT_FAILED && !d->card_away)
				break;
			d->card_away = false;
			/* A scan that runs now has seen the card's folder empty, or part of it. */
			scan_end(d);
			/* This may be another card, whose scan takes the songs out of the queue. */
			if (d->card_gone && m->h.type != STORAGED_EVT_REMOVED)
				mediad_queue_hold(d->md, MEDIAD_ROOT_CARD);
			d->card_gone = m->h.type == STORAGED_EVT_REMOVED;
			mediad_drive_out(d->md, d->card_gone ? MEDIAD_ROOT_CARD : NULL);
			if (d->card_gone)
				card_pulled(d);
			d->gone_ms = now_ms() + CARD_BACK_MS;
			scan_start(d);
			break;
		case STORAGED_EVT_FILES:
			scan_start(d);
			break;
	}
}

static void handle(struct daemon *d, const struct bus_msg *m) {
	if (m->h.kind == BUS_K_REQUEST || m->h.kind == BUS_K_CALL || m->h.kind == BUS_K_SEND) {
		if ((m->h.type & 0xFF00) == 0x0300)
			request_in(d, m);
		else if (m->h.kind != BUS_K_SEND)
			bus_reply(d->bus, m, -ENOSYS, NULL, 0);
	} else if (m->h.kind == BUS_K_EVENT) {
		if ((m->h.type & 0xFF00) == 0x0400)
			playback_in(d, m);
		else if ((m->h.type & 0xFF00) == 0x0600)
			storage_in(d, m);
	}
}

/* One song at a time: requests get their answers during a run of damaged ones. */
static void song_failed(struct daemon *d) {
	d->fail_pending = false;
	if (d->on_card)
		lose_place(d);
	if (d->on_card && card_out(d))
		find_place(d);
	else
		mediad_player_event(d->md, MEDIAD_PE_FAILED, 0);
}

/* --- Thread -------------------------------------------------------------------------------- */

/* mkdir -p for the cache directory. */
static int setup(struct daemon *d) {
	struct mediad_config mc;
	d->bus = bus_open(BUS_EP_MEDIAD, DEPTH);
	if (!d->bus)
		return -errno;
	bus_subscribe(d->bus, BUS_TOPIC_PLAYBACK);
	bus_subscribe(d->bus, BUS_TOPIC_STORAGE);
	mediad_config_default(&mc);
	memcpy(mc.roots, d->cfg.roots, sizeof(mc.roots));
	mc.local_root = MEDIAD_ROOT_CARD;
	mc.local_time = rtc_local;
	mc.cache_dir = d->cfg.cache_dir;
	mc.playlist_dir = d->cfg.playlist_dir;
	for (unsigned i = 0; i < MDT_SIZES; i++)
		if (d->cfg.thumb_sizes[i])
			mc.thumb_sizes[i] = d->cfg.thumb_sizes[i];
	mc.thumb_bg = d->cfg.thumb_bg;
	mc.player = &player_ops;
	mc.player_ctx = d;
	mc.events = &events;
	mc.events_ctx = d;
	d->set = settings_open(&media_ns, d->cfg.settings_dir ? d->cfg.settings_dir : FW89_VAR_SETTINGS,
	        d->bus);
	if (d->set)
		d->legacy = (uint8_t)settings_get_int(d->set, KEY_LEGACY);
	mc.legacy = d->legacy;
	safefile_mkdirs(d->cfg.cache_dir);
	d->md = mediad_create(&mc);
	if (!d->md)
		return -ENOMEM;
	if (d->set && settings_get_int(d->set, KEY_INDEX_LEGACY) != d->legacy)
		mediad_set_legacy(d->md, d->legacy, true);
	/* Asked after subscribing: a PC may have taken the card while the phone only charged. */
	d->card_away = d->cfg.card_away && d->cfg.card_away();
	if (d->card_away)
		mediad_drive_out(d->md, MEDIAD_ROOT_CARD);
	scan_start(d);
	return 0;
}

static void *daemon_main(void *arg) {
	struct daemon *d = arg;
#ifdef __NuttX__
	pthread_setname_np(pthread_self(), "mediad");
#endif
	int err = setup(d);
	pthread_mutex_lock(&d->mu);
	d->start_err = err;
	d->started = true;
	pthread_cond_broadcast(&d->cv);
	pthread_mutex_unlock(&d->mu);
	if (err)
		return NULL;
	d->save_ms = d->asked_ms = now_ms();
	while (!d->quit) {
		struct bus_msg m;
		/* Messages wake it (mediad_stop() too); the timeouts are its own: a scan's next step,
		   the preload, and the position's save, every SAVE_EVERY_MS while playing. */
		int step = mediad_step_wait(d->md);
		bool held = (d->scanning || step == 0) && d->cfg.ui_busy && d->cfg.ui_busy();
		int wait = held ? HELD_MS : d->scanning ? 0 : step >= 0 ? step : BUS_FOREVER;
		if (d->fail_pending || d->busy_pending)
			wait = 0;
		if (d->preload_set) {
			int32_t left = (int32_t)(d->preload_ms - now_ms());
			wait = left <= 0 ? 0 : wait == BUS_FOREVER || left < wait ? left : wait;
		}
		if (d->card_gone) {
			int32_t left = (int32_t)(d->gone_ms - now_ms());
			left = left < 0 ? 0 : left;
			wait = wait == BUS_FOREVER || left < wait ? left : wait;
		}
		if (d->dirty) {
			int32_t left = save_in(d);
			wait = wait == BUS_FOREVER || left < wait ? left : wait;
		}
		int n = bus_recv(d->bus, &m, wait);
		if (n >= 0)
			handle(d, &m);
		else if (d->fail_pending)
			song_failed(d);
		else if (d->busy_pending)
			track_gone(d);
		else if (!held && mediad_step_wait(d->md) == 0)
			mediad_step(d->md);
		else if (d->scanning && !held)
			scan_step(d);
		preload_due(d);
		if (d->card_gone && (int32_t)(now_ms() - d->gone_ms) >= 0) {
			d->card_gone = false;
			mediad_queue_hold(d->md, MEDIAD_ROOT_CARD);
			scan_start(d);
		}
		if (d->dirty && !save_in(d))
			save(d);
	}
	return NULL;
}

int mediad_start(const struct mediad_daemon_config *cfg) {
	if (dmn)
		return -EALREADY;
	struct daemon *d = calloc(1, sizeof(*d));
	if (!d)
		return -ENOMEM;
	d->cfg = *cfg;
	pthread_mutex_init(&d->mu, NULL);
	pthread_cond_init(&d->cv, NULL);
	pthread_attr_t attr;
	struct sched_param sp = {.sched_priority = cfg->priority};
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
	if (cfg->priority > 0) {
		pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
		pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
		pthread_attr_setschedparam(&attr, &sp);
	}
	int err = pthread_create(&d->thread, &attr, daemon_main, d);
	if (err && cfg->priority > 0) {
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		err = pthread_create(&d->thread, &attr, daemon_main, d);
	}
	pthread_attr_destroy(&attr);
	if (err) {
		free(d);
		return -err;
	}
	pthread_mutex_lock(&d->mu);
	while (!d->started)
		pthread_cond_wait(&d->cv, &d->mu);
	pthread_mutex_unlock(&d->mu);
	if (d->start_err) {
		err = d->start_err;
		pthread_join(d->thread, NULL);
		mediad_destroy(d->md);
		if (d->set)
			settings_close(d->set);
		if (d->bus)
			bus_close(d->bus);
		free(d);
		return err;
	}
	dmn = d;
	return 0;
}

void mediad_stop(void) {
	struct daemon *d = dmn;
	if (!d)
		return;
	d->quit = true;
	bus_send(d->bus, BUS_EP_MEDIAD, 0, NULL, 0);
	pthread_join(d->thread, NULL);
	mediad_destroy(d->md);
	if (d->set)
		settings_close(d->set);
	bus_close(d->bus);
	pthread_mutex_destroy(&d->mu);
	pthread_cond_destroy(&d->cv);
	free(d);
	dmn = NULL;
}
