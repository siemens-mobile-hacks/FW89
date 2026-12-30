/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <midi/midi.h>
#include <srt/srt.h>

#include "audiod/flac_dsp.h"
#include "audiod/feed.h"
#include <platform/lagtrace.h>
#include <tags/tags.h>

#include "audiod/aac_synth.h"
#include "audiod/mp3_synth.h"
#include "overload.h"
#include "player.h"
#include "audiod/capture.h"
#include "thread.h"

#define MARKS         8
#define EVENTS        16
#define DEC_CHUNK_MAX 2048 /* source frames per dec_decode() */
#define DEC_CHUNK_OUT 4096 /* stereo frames one decode step may give */
#define PREFILL_MS    200  /* PCM in the ring before the output starts */
#define BEEP_REQ_TONE 0x40000000u /* beep_req holds a tone (beeps' ids are below 0x10000) */
#define FILL_MS       300  /* below this much PCM in the ring the decoder stays above the UI */
#define SINK_WAIT_MS  20000 /* for a wireless sink that comes back: paging and setup took 2 s */
#define SINK_POLL_MS  50
#define PEAK_STEP     15   /* odd: both channels */
#define FEED_FILL_MS  600  /* the video thread can be decoding a picture before it feeds us */
#define SLOT_NONE     0xFFu
#define MIDI_RATE     32000u /* the DSP synth's output rate */
#define QUEUE_LOW_MS  25     /* below this much in the output's queue a block goes out unfinished */
#define SENT_LOW_MS   60     /* the same for a headset, where some of it is still to be encoded and sent */
#define SENT_LAST_MS  30     /* a headset with less than this has run dry before a new block reaches it */
#define REFILL_MS     200    /* PCM in the ring before a headset that ran dry gets sound again, */
#define REFILL_MAX_MS 500    /* or what there is after this long */
#define FULL_WAIT_MS  1000   /* at most, for a headset's radio before a write waits for it */
#define VOICE_AGAIN_MS 300 /* before a call route that failed is opened once more */
#define EQ_PAST       40u    /* blocks whose EQ state is kept, more than the output takes back */
struct jq_entry {
	uint16_t words; /* JQ_WRAP: the next entry is at the start */
	uint16_t head, frames;
	uint8_t job; /* 0: silence, or with again the last job's output */
	uint8_t codec : 2, again : 1;
};

#define JOB_MAX_WORDS (MP3_JOB_MAX_WORDS > AAC_JOB_MAX_WORDS ? MP3_JOB_MAX_WORDS : AAC_JOB_MAX_WORDS)
#define JQ_ENTRY_MAX  (sizeof(struct jq_entry) + 2u * JOB_MAX_WORDS + 3u)
/* One decode call: two MP3 frames of two granules after a seek's pre-roll of 7 frames, or two AAC
 * frames of two halves after one of a frame. */
#define JQ_RESERVE    (20u * JQ_ENTRY_MAX)
/* FLAC emits at most one full frame, including after a seek. Allow a wrap
 * with almost an entire entry left at the end of the queue. */
_Static_assert(JQ_RESERVE >= 2 * (sizeof(struct jq_entry) + DEC_FLAC_DSP_MAX_FRAME + 12),
        "direct FLAC frame and wrap");
#define JQ_WRAP       0xFFFFu

enum { BANK_UNKNOWN, BANK_SEARCHING, BANK_READY };

struct track {
	bool used;
	unsigned int slot; /* the cache slot */
	struct dec *dec;
	struct acache_file af;
	struct audiod_feed *feed; /* instead of a file (af unused); the track holds a reference */
	struct dec_mem_reader mem; /* a stock tone, instead of a file (data NULL: no) */
	struct dec_info info;
	struct audiod_resampler rs;
	unsigned int out_rate;
	bool direct; /* the decoder sends granules to the job queue (doc/mp3-dsp.md) */
	bool raw;    /* they are the file's own AAC frames, for a sink that decodes them */
	unsigned refused; /* the AAC sink's limit that kept it from going direct, 0 */
	bool mono;   /* the decoder mixes to mono for a mono output (dec_set_mono()) */
	uint32_t id;
	char path[AUDIOD_PATH_MAX];
};

/* What the output is playing: the track of the frames at the ring's read position. */
struct play_info {
	uint32_t id;
	uint8_t format, channels;
	uint32_t sample_rate, bitrate, duration_ms, out_rate;
	bool direct, raw;
	unsigned refused; /* the AAC sink's limit that kept the track from going direct, 0 */
};

/* A change in the ring at frame `at`: a new track, or the same one after a seek. */
struct mark {
	uint64_t at;
	uint64_t jq; /* the job queue's write position there */
	uint32_t ms; /* position of the frame at `at` */
	uint64_t start; /* the same in frames at the output's rate */
	struct play_info pi;
	bool announce; /* publish TRACK (and END of the previous) when the output gets there */
	bool gapless;
	uint32_t ended; /* the track that ended there */
};

struct event {
	uint16_t type;
	size_t len;
	struct audiod_msg m;
};

struct player {
	struct player_config cfg;
	pthread_mutex_t mu;
	pthread_cond_t dec_cv;  /* to the decode thread */
	pthread_cond_t out_cv;  /* to the output thread */
	pthread_cond_t busy_cv; /* dec_busy cleared; the output went idle */
	pthread_t dec_th, out_th;
	bool dec_started, out_started;
	bool quit;
	struct acache *cache;

	/* Decode side. */
	struct track tracks[2];
	struct track *cur, *next;
	struct track *previous; /* replaces next while the output still plays the previous tail */
	uint32_t track_ids;
	bool dec_busy; /* a thread is using cur's decoder outside the lock */
	unsigned int dec_waiters; /* threads in wait_not_busy(): the decoder starts no chunk */
	uint32_t gen;  /* bumped when the ring is flushed; older decode results are dropped */
	bool dec_done; /* cur decoded to its end and nothing follows */
	bool dec_fill;  /* the decoder decodes a chunk at AUDIOD_PRIO_FILL as it has enough ready, */
	bool dec_below; /* or as it was overloaded */
	uint32_t dec_t0;
	struct overload overload;
	int16_t *pcm, *rsout;
	uint8_t stock_tones; /* how many the output's stock_tone() has */

	/* The ring: stereo frames; wr and rd count frames since creation. */
	int16_t *ring;
	size_t ring_frames;
	uint64_t wr, rd;
	/* The ring keeps the frames from `back` on that the output may give back, up to `hold`. Nothing
	 * before a mark, a flush, silence or a beep comes back. */
	uint64_t back;
	size_t hold;
	bool drop; /* flushed: what the output holds isn't wanted either */
	int32_t eq_past[EQ_PAST][AUDIOD_EQ_BANDS][2][4]; /* the EQ's state before each block */
	uint32_t n_blk;
	struct mark marks[MARKS];
	unsigned int n_marks;
	bool eos;
	uint64_t eos_at;
	bool filled; /* the ring has held half its size since the last flush */

	/* Output side. */
	uint8_t state; /* enum audiod_state */
	bool at_end;   /* stopped at the end of the track */
	struct play_info pi;
	uint64_t pos_frame, pos_start;
	uint32_t pos_ms;
	size_t skip;  /* frames of the ring before the position the track goes on from */
	bool resumed; /* it goes on from the DSP, and a headset plays what it was sent meanwhile */
	bool running;
	bool voice_wanted;
	struct player_voice voice; /* its output and microphone */
	unsigned int call_level;
	struct audiod_capture *cap_wanted, *cap_on; /* each holds a reference */
	unsigned int cap_output; /* the output whose microphone cap_on has */
	struct audiod_capture *cap_switching; /* held by the output thread during start or stop */
	unsigned int run_rate, run_output;
	unsigned int output, level;
	struct audiod_volume vol;
	bool vol_dirty;
	unsigned int eq_preset;
	int8_t eq_gains[AUDIOD_EQ_BANDS];
	bool eq_dirty;
	struct audiod_eq eq;
	struct audiod_beep_gen beep;
	int beep_req; /* a beep's id and level, a tone's value | BEEP_REQ_TONE, -1 for none */
	bool beep_off; /* the beep that sounds ends; the output thread mixes it without the lock */
	bool tone_pending;           /* tone_req waits for the output thread */
	struct player_tone tone_req; /* without words and number: only stop the tone */
	bool tone_on;                /* `tone` plays, or its route is still open */
	struct player_tone tone;
	bool no_click;     /* the output has no key click: key beeps are the software's */
	int click_err;     /* the last key click's error, logged when it changes */
	int16_t *blk;
	size_t blk_cap;

	struct event ev[EVENTS];
	unsigned int n_ev;
	bool delivering;
	pthread_cond_t ev_cv; /* delivering cleared */
	struct player_stats st;
	struct player_levels lv;
	uint32_t lv_t0;

	/* Direct output (doc/mp3-dsp.md): the DSP synthesizes and plays MP3 granules itself. The
	 * job queue holds the granules of the ring's direct frames, entries of struct jq_entry and
	 * the job's words, never across the end (JQ_WRAP marks the jump); byte counts since its
	 * creation: the decoder writes from jq_put and publishes with jq_wr, the output reads at
	 * jq_rd. Direct output stops with an unsupported EQ, a beep or an error (no_direct). */
	uint8_t *jq;
	size_t jq_bytes; /* as many as the ring's: about 1.1 to 1.9 s of granules at 44.1 kHz */
	uint64_t jq_rd, jq_wr, jq_put;
	uint64_t jq_end; /* the decoder may write below it: jq_rd + jq_bytes at its start */
	bool no_direct;
	bool try_direct; /* the sink is back: the next start may go direct again */
	bool run_direct;
	bool run_live; /* started with a short queue (player_out_ops.live) */
	bool led;      /* a headset has had all it is sent ahead of time */
	bool refill;   /* a headset has run dry: nothing is sent until there is enough to go on with */
	uint32_t refill_t0;
	bool full;     /* a write would wait for the radio, since full_t0 */
	uint32_t full_t0;
	unsigned int run_channels; /* the FIFO's, while run_direct */
	unsigned int sink; /* the wireless sink's rate since playback started on it, 0 */
	/* It has gone for a moment, as the user asked (player_config.sink_returns). */
	enum { SINK_KEPT, SINK_AWAITED, SINK_AWAITED_PAUSED } sink_gone;
	uint32_t sink_gone_us;
	unsigned int direct_cookie;

	/* MIDI (doc/audiod.md "MIDI"): the DSP synth plays the current track instead of the ring.
	 * midi and its data change with the lock held; the output thread renders frames with it held
	 * and drives the synth. */
	struct midi_player *midi;
	uint8_t *midi_data;
	char midi_path[AUDIOD_PATH_MAX];
	struct midi_pcm *midi_pcm; /* output thread only, while playing over Bluetooth */
	bool midi_on;      /* the synth runs */
	bool midi_restart; /* stop the synth; it starts again at the player's position */
	unsigned int midi_output;
	/* The bank is asked for once, at the first MIDI track, on a thread of its own (bank_main);
	 * until it is known that track waits. */
	struct midi_bank bank;
	int bank_state; /* BANK_UNKNOWN, BANK_SEARCHING, BANK_READY or a -errno */
	pthread_t bank_th;
	bool bank_started;
	uint16_t frame[MIDI_FRAME_WORDS];
};

static int seek_locked(struct player *p, uint32_t ms);

/* A track was opened: lagtrace's LAG_RING waits for its first full ring. */
static bool lag_fill;

static uint64_t mono_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)(ts.tv_nsec / 1000000);
}

static void timed_wait(pthread_cond_t *cv, pthread_mutex_t *mu, unsigned int ms) {
	struct timespec ts;

	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_sec += ms / 1000;
	ts.tv_nsec += (long)(ms % 1000) * 1000000L;
	if (ts.tv_nsec >= 1000000000L) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000L;
	}
	pthread_cond_timedwait(cv, mu, &ts);
}

/* --- Events ---------------------------------------------------------------------------------- */

static void emit(struct player *p, uint16_t type, const struct audiod_msg *m, size_t len) {
	if (!p->cfg.event)
		return;
	if (p->n_ev == EVENTS) {
		/* A STATE is a snapshot a later one replaces; END, ERROR and TRACK are each told once.
		 * Only a queue without any STATE (16 track changes undelivered) loses its oldest. */
		unsigned int i = 0;

		while (i < p->n_ev && p->ev[i].type != AUDIOD_EVT_STATE)
			i++;
		if (i == p->n_ev && type == AUDIOD_EVT_STATE) {
			p->st.events_dropped++;
			return;
		}
		if (i == p->n_ev)
			i = 0;
		memmove(&p->ev[i], &p->ev[i + 1], (p->n_ev - i - 1) * sizeof(p->ev[0]));
		p->n_ev--;
		p->st.events_dropped++;
	}
	p->ev[p->n_ev].type = type;
	p->ev[p->n_ev].len = len;
	p->ev[p->n_ev].m = *m;
	p->n_ev++;
}

/* Delivers queued events; called with the lock held, which it drops around each callback.
 * Several threads deliver: one callback at a time keeps the events in order, and a caller
 * returns only once its own events have been delivered. The player's own threads don't wait for
 * another thread's callback, which may be below the UI: that thread delivers theirs too. Returns
 * whether it dropped the lock. */
static bool deliver(struct player *p) {
	bool dropped = false;
	bool own = pthread_equal(pthread_self(), p->out_th) || pthread_equal(pthread_self(), p->dec_th);

	while (p->n_ev || p->delivering) {
		if (p->delivering && own)
			break;
		dropped = true;
		if (p->delivering) {
			pthread_cond_wait(&p->ev_cv, &p->mu);
			continue;
		}
		struct event e = p->ev[0];

		memmove(&p->ev[0], &p->ev[1], (p->n_ev - 1) * sizeof(p->ev[0]));
		p->n_ev--;
		p->delivering = true;
		pthread_mutex_unlock(&p->mu);
		p->cfg.event(p->cfg.event_arg, e.type, &e.m, e.len);
		pthread_mutex_lock(&p->mu);
		p->delivering = false;
		pthread_cond_broadcast(&p->ev_cv);
	}
	return dropped;
}

static void emit_error(struct player *p, int err, unsigned int where, uint32_t track,
        enum audiod_error_source source) {
	struct audiod_msg m = {0};

	m.u.error.error = err;
	m.u.error.where = (uint8_t)where;
	m.u.error.track = track;
	m.u.error.source = (uint8_t)source;
	emit(p, AUDIOD_EVT_ERROR, &m, sizeof(m.u.error));
}

static void emit_track(struct player *p, const struct play_info *pi, bool gapless) {
	struct audiod_msg m = {0};

	m.u.track.track = pi->id;
	m.u.track.sample_rate = pi->sample_rate;
	m.u.track.out_rate = pi->out_rate;
	m.u.track.bitrate = pi->bitrate;
	m.u.track.duration_ms = pi->duration_ms;
	m.u.track.format = pi->format;
	m.u.track.channels = pi->channels;
	m.u.track.gapless = gapless;
	emit(p, AUDIOD_EVT_TRACK, &m, sizeof(m.u.track));
}

static void status_locked(struct player *p, struct audiod_status *st);

static bool eq_flat(const struct player *p);

static void emit_state(struct player *p) {
	if (p->cfg.out->aac_source) {
		bool aac = p->state != AUDIOD_STOPPED && p->pi.channels == 2 &&
		        (p->pi.format == TAGS_FMT_AAC || p->pi.format == TAGS_FMT_M4A) &&
		        eq_flat(p);
		p->cfg.out->aac_source(aac ? p->pi.sample_rate : 0, aac ? p->pi.bitrate : 0);
	}
	struct audiod_msg m = {0};

	status_locked(p, &m.u.state);
	emit(p, AUDIOD_EVT_STATE, &m, sizeof(m.u.state));
}

static int dec_errno(long e) {
	switch (e) {
		case DEC_ERR_IO:
			return -EIO;
		case DEC_ERR_FORMAT:
			return -EPROTO;
		case DEC_ERR_UNSUPPORTED:
			return -ENOTSUP;
		case DEC_ERR_NOMEM:
			return -ENOMEM;
		case DEC_ERR_CORRUPT:
			return -EBADMSG;
		default:
			return -EINVAL;
	}
}

/* --- Ring ------------------------------------------------------------------------------------ */

/* Played frames the output may still give back. */
static size_t held(const struct player *p) {
	uint64_t n = p->rd - p->back;

	return n < p->hold ? (size_t)n : p->hold;
}

static size_t ring_free(const struct player *p) {
	return p->ring_frames - (size_t)(p->wr - p->rd) - held(p);
}

static void ring_put(struct player *p, const int16_t *f, size_t n) {
	size_t at = (size_t)(p->wr % p->ring_frames), first = p->ring_frames - at;

	if (first > n)
		first = n;
	memcpy(p->ring + 2 * at, f, first * 4);
	memcpy(p->ring, f + 2 * first, (n - first) * 4);
	p->wr += n;
}

static void ring_get(struct player *p, int16_t *f, size_t n) {
	size_t at = (size_t)(p->rd % p->ring_frames), first = p->ring_frames - at;

	if (first > n)
		first = n;
	memcpy(f, p->ring + 2 * at, first * 4);
	memcpy(f + 2 * first, p->ring, (n - first) * 4);
	p->rd += n;
}

static size_t jq_free(const struct player *p) {
	return p->jq_bytes - (size_t)(p->jq_put - p->jq_rd);
}

/* The decoder's sink (dec_set_direct()), in the decode thread without the lock: the output
 * reads only up to jq_wr, and frees no less than jq_end leaves. */
static void jq_sink(void *ctx, const struct dec_direct_granule *g) {
	struct player *p = ctx;
	size_t n = sizeof(struct jq_entry) + (g->job ? g->words * 2 : 0);
	size_t at = (size_t)(p->jq_put % p->jq_bytes);

	size_t padding = p->jq_bytes - at < n ? p->jq_bytes - at : 0;
	if (p->jq_put + padding + ((n + 3) & ~(size_t)3) > p->jq_end)
		return; /* can't happen: decode_main keeps JQ_RESERVE free */
	if (padding) {
		if (p->jq_bytes - at >= sizeof(struct jq_entry))
			((struct jq_entry *)(p->jq + at))->words = JQ_WRAP;
		p->jq_put += p->jq_bytes - at;
		at = 0;
	}
	struct jq_entry *e = (struct jq_entry *)(p->jq + at);
	e->words = (uint16_t)(g->job ? g->words : 0);
	e->head = g->head;
	e->frames = g->frames;
	e->job = g->job != NULL;
	e->codec = g->codec;
	e->again = g->again;
	if (g->job)
		memcpy(e + 1, g->job, g->words * 2);
	p->jq_put += (n + 3) & ~(size_t)3;
}

/* The next entry, or NULL. Lock held. */
static struct jq_entry *jq_peek(struct player *p) {
	for (;;) {
		if (p->jq_rd >= p->jq_wr)
			return NULL;
		size_t at = (size_t)(p->jq_rd % p->jq_bytes);
		struct jq_entry *e = (struct jq_entry *)(p->jq + at);
		if (p->jq_bytes - at < sizeof(*e) || e->words == JQ_WRAP) {
			p->jq_rd += p->jq_bytes - at;
			continue;
		}
		return e;
	}
}

static void jq_pop(struct player *p, const struct jq_entry *e) {
	p->jq_rd += (sizeof(*e) + (e->job ? e->words * 2u : 0u) + 3u) & ~(size_t)3;
}

static unsigned required_rate(const struct player *p) {
	unsigned rate = p->cfg.out->preferred_rate ? p->cfg.out->preferred_rate() : 0;
	return rate ? rate : p->cfg.out->fixed_rate;
}

static unsigned output_rate(struct player *p, unsigned input) {
	unsigned rate = required_rate(p);
	return rate ? rate : audiod_out_rate(input);
}

static bool native_rate(unsigned int rate) {
	return rate == 16000 || rate == 22050 || rate == 24000 || rate == 32000 || rate == 44100 ||
	       rate == 48000;
}

static bool eq_flat(const struct player *p) {
	for (unsigned int b = 0; b < AUDIOD_EQ_BANDS; b++)
		if (p->eq_gains[b])
			return false;
	return true;
}

/* Lock held. */
static bool direct_eq_supported(const struct player *p) {
	return p->cfg.out->direct_eq && (!p->cfg.out->preferred_rate || !p->cfg.out->preferred_rate());
}

static bool direct_wanted(const struct player *p) {
	return !audiod_monitor_active() && p->cfg.out->direct_granule && !p->no_direct &&
	       (eq_flat(p) || direct_eq_supported(p)) && p->beep_req < 0 &&
	       !audiod_beep_active(&p->beep) &&
	       (!p->cfg.out->direct_ready || p->cfg.out->direct_ready(p->cfg.out_ctx));
}

static unsigned sink_aac_limit(const struct player *p) {
	return p->cfg.out->aac_limit ? p->cfg.out->aac_limit() : 0;
}

/* RATE: what the output requires, 0: any. Lock held. */
static bool direct_possible(const struct player *p, const struct track *t, unsigned rate) {
	return !t->feed && p->jq && t->info.seekable && native_rate(t->info.sample_rate) &&
	       (!rate || rate == t->info.sample_rate) && direct_wanted(p) &&
	       (t->info.format != TAGS_FMT_FLAC || p->cfg.out->direct_flac);
}

static void set_direct(struct player *p, struct track *t) {
	unsigned limit = sink_aac_limit(p);
	int err = limit ? dec_set_passthrough(t->dec, jq_sink, p, limit) :
	                  dec_set_direct(t->dec, jq_sink, p);

	if (err != DEC_OK) {
		t->refused = limit;
		if (limit)
			printf("audiod: track %lu encoded again for the AAC sink: format %u, %lu bit/s, limit %u: %d\n",
			        (unsigned long)t->id, t->info.format, (unsigned long)t->info.bitrate, limit, err);
		return;
	}
	t->direct = true;
	t->raw = limit != 0;
	t->out_rate = t->info.sample_rate;
}

static void add_mark(struct player *p, const struct mark *m) {
	if (p->n_marks == MARKS) {
		/* Can't happen with a 2 s ring unless tracks are milliseconds long; keep the newest. */
		memmove(&p->marks[0], &p->marks[1], (MARKS - 1) * sizeof(p->marks[0]));
		p->n_marks--;
	}
	p->marks[p->n_marks++] = *m;
	p->marks[p->n_marks - 1].at = p->wr;
	p->marks[p->n_marks - 1].jq = p->jq_wr;
}

/* Applies the marks the read position has reached. */
static void pass_marks(struct player *p) {
	while (p->n_marks && p->marks[0].at <= p->rd) {
		struct mark m = p->marks[0];

		memmove(&p->marks[0], &p->marks[1], (p->n_marks - 1) * sizeof(p->marks[0]));
		p->n_marks--;
		if (m.announce) {
			struct audiod_msg e = {0};

			e.u.end.track = m.ended;
			e.u.end.next_started = 1;
			emit(p, AUDIOD_EVT_END, &e, sizeof(e.u.end));
		}
		p->pi = m.pi;
		p->pos_frame = m.at;
		p->pos_ms = m.ms;
		p->pos_start = m.start;
		p->back = p->rd;
		if (m.announce) {
			pthread_cond_signal(&p->dec_cv);
			emit_track(p, &p->pi, m.gapless);
			emit_state(p);
		}
	}
}

static unsigned int fill_ms(const struct track *t) {
	return t && t->feed ? FEED_FILL_MS : FILL_MS;
}

/* The output has a headset that is sent sound ahead of time (lead.h). */
static bool to_headset(const struct player *p) {
	return p->running && p->sink && !p->run_live && p->cfg.out->ahead_ms;
}

static uint32_t sound_ahead(const struct player *p) {
	return p->running && p->cfg.out->ahead_ms ? p->cfg.out->ahead_ms(p->cfg.out_ctx) : 0;
}

static uint32_t ring_has(const struct player *p, unsigned int rate) {
	return (uint32_t)((p->wr - p->rd) * 1000 / rate);
}

/* A headset has run dry, or will before a block gets there. Single blocks, sent as they are decoded,
 * would each be followed by a gap of their own, and silence sent meanwhile would delay the song. */
static void refill_start(struct player *p) {
	p->refill = true;
	p->refill_t0 = audiod_now_us();
	p->st.underruns++;
	p->lv.shorts++;
}

/* Whether to go on waiting. */
static bool refilling(struct player *p, unsigned int rate) {
	uint32_t ms = (audiod_now_us() - p->refill_t0) / 1000, ring = ring_has(p, rate);

	if (!p->eos && ring < REFILL_MS && (ms < REFILL_MAX_MS || ring < SENT_LAST_MS))
		return true;
	p->refill = false;
	p->st.underrun_ms += ms;
	p->lv.short_ms += ms;
	return false;
}

/* At a start the headset's part is filled from the prefill, and the UI has its turn as early as ever. */
static bool dec_enough(struct player *p, const struct track *t, unsigned int rate) {
	uint32_t ahead = sound_ahead(p);

	if (to_headset(p) && ahead >= OVERLOAD_LEAD_MS)
		p->led = true;
	return overload_fill(ring_has(p, rate), ahead, fill_ms(t), p->led);
}

/* Whether to wait for the radio here: it can't take more, and there is something to look after. A write
 * that waits for it looks after nothing, and a chunk that the decoder has begun below the UI would stay
 * there while the headset runs dry. */
static bool radio_full(struct player *p, unsigned int rate) {
	if (!to_headset(p) || !p->cfg.out->full || !p->cfg.out->full(p->cfg.out_ctx)) {
		p->full = false;
		return false;
	}
	uint32_t now = audiod_now_us();

	if (!p->full)
		p->full_t0 = now;
	p->full = true;
	return now - p->full_t0 < FULL_WAIT_MS * 1000u && (sound_ahead(p) || !dec_enough(p, p->cur, rate));
}

/*
 * Above fill_ms() of PCM in the ring the decoder decodes below the UI (doc/audiod.md, "Threads"): a
 * new track's 2 s fill would otherwise hold back the frame that shows it. Only the decoding drops:
 * the lock is taken and held at AUDIOD_PRIO_DECODE, as without priority inheritance the output
 * thread would wait on it behind the UI. The output thread raises a chunk that is still being
 * decoded when the ring runs low. Called with the lock held.
 */
static bool dec_fill_start(struct player *p, const struct track *t) {
	p->dec_fill = p->cfg.priorities && dec_enough(p, t, t->out_rate);
	return p->dec_fill;
}

/* Called with the lock held, after each chunk. */
static void dec_overload(struct player *p, uint32_t now, uint32_t busy, unsigned int rate) {
	if (overload_add(&p->overload, now, busy, ring_has(p, rate), sound_ahead(p)))
		printf("audiod: decoder %s\n",
		        p->overload.known ? "overloaded, at times below the UI" : "keeps up again");
}

static void dec_fill_check(struct player *p, unsigned int rate) {
	if (!p->dec_fill && !p->dec_below)
		return;
	if ((p->dec_below && overload_end(&p->overload, ring_has(p, rate) + sound_ahead(p))) ||
	        overload_lift(p->dec_fill, p->dec_t0, audiod_now_us(), !dec_enough(p, p->cur, rate)))
		/* Every round until the chunk is done: the decoder drops itself after it has let go of
		 * the lock, so the first time may come before that. */
		pthread_setschedprio(p->dec_th, AUDIOD_PRIO_DECODE);
}

static void flush_ring(struct player *p) {
	p->gen++;
	p->wr = p->back = p->rd;
	p->drop = p->running;
	p->jq_rd = p->jq_wr;
	p->n_marks = 0;
	p->eos = false;
	p->skip = 0;
	p->filled = false;
	p->dec_done = false;
	p->at_end = false;
	pthread_cond_broadcast(&p->dec_cv);
	pthread_cond_broadcast(&p->out_cv);
}

static uint32_t position_ms(const struct player *p) {
	if (p->midi)
		return midi_player_position_ms(p->midi);
	if (!p->pi.out_rate)
		return 0;
	/* What is heard, not what the output's queue holds. */
	uint64_t ahead = p->hold && p->running ? p->cfg.out->queued(p->cfg.out_ctx) / 2 : 0;
	uint64_t played = p->rd - p->pos_frame;

	return p->pos_ms + (uint32_t)((played > ahead ? played - ahead : 0) * 1000 / p->pi.out_rate);
}

/* --- Tracks ---------------------------------------------------------------------------------- */

/* Fails the reads of the tracks' feeds, which the decoder may be waiting in. Lock held. */
static void abort_feeds(struct player *p) {
	if (p->cur && p->cur->feed)
		audiod_feed_abort(p->cur->feed);
	if (p->next && p->next->feed)
		audiod_feed_abort(p->next->feed);
}

static void wait_not_busy(struct player *p) {
	p->dec_waiters++;
	while (p->dec_busy)
		pthread_cond_wait(&p->busy_cv, &p->mu);
	if (--p->dec_waiters == 0)
		pthread_cond_signal(&p->dec_cv);
}

static void track_close(struct player *p, struct track *t) {
	if (!t)
		return;
	if (t->dec)
		dec_close(t->dec);
	audiod_resampler_free(&t->rs);
	if (t->feed)
		audiod_feed_unref(t->feed);
	else if (!t->mem.data)
		acache_close(p->cache, t->slot);
	t->feed = NULL;
	t->mem.data = NULL;
	t->dec = NULL;
}

static void track_release(struct player *p, struct track *t) {
	pthread_mutex_lock(&p->mu);
	t->used = false;
	pthread_cond_broadcast(&p->busy_cv);
	pthread_mutex_unlock(&p->mu);
}

static void play_info_of(const struct track *t, struct play_info *pi) {
	pi->id = t->id;
	pi->format = t->info.format;
	pi->channels = t->info.channels;
	pi->sample_rate = t->info.sample_rate;
	pi->bitrate = t->info.bitrate;
	pi->duration_ms = t->info.duration_ms;
	pi->out_rate = t->out_rate;
	pi->direct = t->direct;
	pi->raw = t->raw;
	pi->refused = t->refused;
}

static bool mono_output(const struct player *p) {
	return p->cfg.out->mono && !(p->cfg.out->preferred_rate && p->cfg.out->preferred_rate());
}

/* Lock held or the track not in use yet; the caller seeks. */
static void set_mono(struct player *p, struct track *t) {
	bool mono = mono_output(p) && !t->direct;

	if (mono || t->mono)
		t->mono = dec_set_mono(t->dec, mono ? t->out_rate : 0) == DEC_OK && mono;
}

/* A mono output gets one channel, mixed by the decoder (t->mono) or before the resampler. */
static int init_resampler(struct player *p, struct track *t) {
	const struct dec_info *in = &t->info;

	if (mono_output(p) || t->mono || in->format == TAGS_FMT_AMR || in->format == TAGS_FMT_AMR_WB)
		return audiod_resampler_init_mono(&t->rs, in->sample_rate, t->out_rate, t->mono);
	if (p->cfg.out->short_filter)
		return audiod_resampler_init_short(&t->rs, in->sample_rate, in->channels, t->out_rate);
	return audiod_resampler_init(&t->rs, in->sample_rate, in->channels, t->out_rate);
}

/* Opens path into t (cache slot `slot`); seeks to start_ms. Returns the position reached in
 * *pos_ms. Without the lock. */
/* A file, or a feed (path names it for the status) whose stream starts at start_ms. */
static int track_open(struct player *p, struct track *t, unsigned int slot, const char *path,
        struct audiod_feed *feed, uint32_t start_ms, uint32_t *pos_ms) {
	uint32_t id = t->id;
	int err;

	memset(t, 0, sizeof(*t));
	t->used = true;
	t->id = id;
	t->slot = slot;
	if (strlen(path) >= sizeof(t->path))
		return -ENAMETOOLONG;
	strcpy(t->path, path);
	if (feed) {
		struct dec_probe pr;

		audiod_feed_ref(feed);
		t->feed = feed;
		audiod_feed_reader(feed, &t->af.r);
		audiod_feed_probe(feed, &pr);
		err = dec_open_known(&t->dec, &t->af.r, &pr);
	} else if (!strncmp(path, AUDIOD_STOCK_TONE, sizeof(AUDIOD_STOCK_TONE) - 1)) {
		const uint8_t *data;
		size_t size;

		const unsigned int n = (unsigned int)atoi(path + sizeof(AUDIOD_STOCK_TONE) - 1);
		err = p->cfg.out->stock_tone ? p->cfg.out->stock_tone(n, &data, &size) : -ENOENT;
		if (err)
			return err;
		dec_reader_mem(&t->mem, data, size);
		err = dec_open(&t->dec, &t->mem.r, path);
	} else {
		err = acache_open(p->cache, slot, path, &t->af);
		if (err)
			return err;
		err = dec_open(&t->dec, &t->af.r, path);
	}
	if (err) {
		t->dec = NULL;
		if (feed)
			audiod_feed_unref(feed);
		else if (!t->mem.data)
			acache_close(p->cache, slot);
		t->feed = NULL;
		t->mem.data = NULL;
		return dec_errno(err);
	}
	dec_get_info(t->dec, &t->info);
	if (feed) {
		/* The writer seeks by opening another feed. */
		t->info.seekable = false;
		t->info.duration_ms = 0;
	}
	unsigned rate = required_rate(p);
	t->out_rate = rate ? rate : audiod_out_rate(t->info.sample_rate);
	pthread_mutex_lock(&p->mu);
	bool direct = direct_possible(p, t, rate);
	pthread_mutex_unlock(&p->mu);
	if (direct)
		set_direct(p, t);
	set_mono(p, t);
	err = init_resampler(p, t);
	if (err) {
		track_close(p, t);
		return err;
	}
	*pos_ms = 0;
	if (feed) {
		*pos_ms = start_ms;
		return 0;
	}
	if (start_ms) {
		long r = t->info.seekable ? dec_seek(t->dec, start_ms) : DEC_ERR_UNSUPPORTED;

		if (r >= 0)
			*pos_ms = (uint32_t)r;
	}
	return 0;
}

static struct track *free_track(struct player *p) {
	for (;;) {
		for (unsigned int i = 0; i < 2; i++)
			if (!p->tracks[i].used) {
				p->tracks[i].used = true;
				return &p->tracks[i];
			}
		pthread_cond_wait(&p->busy_cv, &p->mu);
	}
}

/* Keep the audible decoder until the output crosses the mark. Removing or
 * replacing the successor before then must leave the current file seekable. */
static void advance(struct player *p) {
	struct track *old = p->cur;

	if (!p->next) {
		p->dec_done = true;
		p->eos = true;
		p->eos_at = p->wr;
		pthread_cond_broadcast(&p->out_cv);
		return;
	}
	struct mark m = {0};

	p->previous = old;
	p->cur = p->next;
	p->next = NULL;
	acache_set_active(p->cache, p->cur->slot);
	play_info_of(p->cur, &m.pi);
	m.ms = 0;
	m.announce = true;
	m.ended = old ? old->id : 0;
	m.gapless = old && old->out_rate == p->cur->out_rate && old->direct == p->cur->direct;
	add_mark(p, &m);
	p->dec_done = false;
}

/* --- Decode thread --------------------------------------------------------------------------- */

static size_t chunk_frames(const struct track *t) {
	size_t n = DEC_CHUNK_MAX;

	if (t->out_rate > t->info.sample_rate)
		n = (size_t)((uint64_t)(DEC_CHUNK_OUT - 8) * t->info.sample_rate / t->out_rate);
	return n > DEC_CHUNK_MAX ? DEC_CHUNK_MAX : n;
}

static void *decode_main(void *arg) {
	struct player *p = arg;

	pthread_mutex_lock(&p->mu);
	while (!p->quit) {
		struct track *t = p->cur;

		if (p->previous && p->previous->id != p->pi.id && !p->dec_busy) {
			struct track *old = p->previous;
			p->previous = NULL;
			p->dec_busy = true;
			pthread_mutex_unlock(&p->mu);
			track_close(p, old);
			pthread_mutex_lock(&p->mu);
			old->used = false;
			p->dec_busy = false;
			pthread_cond_broadcast(&p->busy_cv);
			continue;
		}
		/* dec_busy would be set again before the lock is free, and a waiter would only get its
		 * turn once the ring is full. */
		if (p->dec_waiters) {
			pthread_cond_wait(&p->dec_cv, &p->mu);
			continue;
		}
		size_t chunk = t && !p->dec_done && !p->dec_busy ? chunk_frames(t) : 0;
		size_t room = chunk ? audiod_resampler_max_out(&t->rs, chunk) : 0;
		if (!chunk || ring_free(p) < room || (t->direct && jq_free(p) < JQ_RESERVE)) {
			if (lag_fill && t && !p->dec_busy) {
				lag_fill = false;
				LAG_MARK(LAG_RING);
			}
			pthread_cond_wait(&p->dec_cv, &p->mu);
			continue;
		}
		uint32_t gen = p->gen, t0 = audiod_now_us();
		p->jq_end = p->jq_rd + p->jq_bytes;
		uint32_t wait = t->feed ? audiod_feed_wait_us(t->feed) : acache_waited_ms(p->cache) * 1000u;
		size_t out = 0;

		/* Reserve below the write cursor's wrap point while holding the
		 * lock. The decoder is the only producer. Readers cannot see
		 * these samples until wr advances after the generation check. */
		size_t at = (size_t)(p->wr % p->ring_frames);
		bool direct = room <= p->ring_frames - at;
		int16_t *dst = direct ? p->ring + 2 * at : p->rsout;
		/* Native mono upmixes backwards in place. */
		int16_t *pcm = t->rs.st || t->rs.fast ? p->pcm : dst;
		p->dec_busy = true;
		/* The initial prefill has no deadline. Once output starts, restore
		 * half a ring of PCM before spending time on more DSP round trips. */
		bool low = p->running && p->wr - p->rd < p->ring_frames / 2;
		/* Give video a quick start and refill an almost empty ring on
		 * the ARM. The DSP filter frees CPU but can take longer to finish. Direct output of the
		 * track before waits for the DSP too, which a filter below the UI would hold. */
		bool filter = !p->run_direct &&
		        p->wr - p->rd >= (uint64_t)t->out_rate * PREFILL_MS / 1000;
		bool background = dec_fill_start(p, t);
		p->dec_below = !background && p->cfg.priorities && p->overload.below &&
		        !overload_end(&p->overload, ring_has(p, t->out_rate) + sound_ahead(p));
		p->dec_t0 = t0;
		bool fill = background || p->dec_below;
		pthread_mutex_unlock(&p->mu);
		if (fill)
			pthread_setschedprio(pthread_self(), AUDIOD_PRIO_FILL);
		/* On compressed files, the 2x interpolation filter frees ARM
		 * time without sending intermediate decoder state over the bus.
		 * The first 200 ms and any low-reserve refill stay on ARM. */
		bool file_fir = t->out_rate == 2 * t->info.sample_rate &&
		        (t->info.format == TAGS_FMT_MP3 || t->info.format == TAGS_FMT_AAC ||
		                t->info.format == TAGS_FMT_M4A);
		if (t->rs.st && (t->feed || file_fir))
			audiod_resampler_set_fir(&t->rs, filter ? p->cfg.out->fir : NULL);
		dec_set_urgent(t->dec, low);
		long n = dec_decode(t->dec, pcm, chunk);

		if (n > 0 && t->direct) {
			out = (size_t)n; /* the granules went to the job queue */
		} else if (n > 0) {
			if (t->rs.channels == 1 && t->info.channels == 2 && !t->mono) {
				for (long i = 0; i < n; ++i)
					pcm[i] = (pcm[2 * i] + pcm[2 * i + 1]) / 2;
			}
			out = audiod_resample(&t->rs, pcm, (size_t)n, dst, room);
		}
		if (fill)
			pthread_setschedprio(pthread_self(), AUDIOD_PRIO_DECODE);
		pthread_mutex_lock(&p->mu);
		p->dec_fill = p->dec_below = false;
		p->dec_busy = false;
		pthread_cond_broadcast(&p->busy_cv);
		uint32_t t1 = audiod_now_us();
		p->st.decode_us += t1 - t0;
		/* Not the time blocked on the writer or the card, and not a chunk below the UI, which
		 * waits for the UI and video: neither says that the decoder is slow. */
		uint32_t busy = t1 - t0;
		wait = (t->feed ? audiod_feed_wait_us(t->feed) : acache_waited_ms(p->cache) * 1000u) - wait;
		busy = fill || wait >= busy ? 0 : busy - wait;
		dec_overload(p, t1, busy, t->out_rate);
		if (gen != p->gen || t != p->cur) {
			p->jq_put = p->jq_wr;
			continue;
		}
		p->jq_wr = p->jq_put;
		if (n > 0) {
			p->st.decoded_frames += (uint64_t)n;
			if (direct || t->direct)
				p->wr += out;
			else
				ring_put(p, dst, out);
			pthread_cond_broadcast(&p->out_cv);
			continue;
		}
		/* A video stop or seek can cancel a blocked read before STOP reaches us.
		   Check what the reader saw, since a later abort can race a genuine error. */
		if (n < 0 && !(n == DEC_ERR_IO && t->feed && audiod_feed_read_aborted(t->feed)))
			emit_error(p, dec_errno(n), AUDIOD_AT_DECODE, t->id,
			        t->feed ? AUDIOD_ERROR_FEED : AUDIOD_ERROR_FILE);
		advance(p);
		deliver(p);
	}
	pthread_mutex_unlock(&p->mu);
	return NULL;
}

/* --- Output thread --------------------------------------------------------------------------- */

/* Sets the current track up for the output as it is now, or for its ARM path. The caller seeks.
 * Lock held, the decoder idle. */
static int output_path(struct player *p, struct track *t, bool arm) {
	if (t->direct)
		dec_set_direct(t->dec, NULL, NULL);
	t->direct = t->raw = false;
	t->refused = 0;
	audiod_resampler_free(&t->rs);
	t->out_rate = output_rate(p, t->info.sample_rate);
	if (!arm && direct_possible(p, t, required_rate(p)))
		set_direct(p, t);

	p->pi.out_rate = t->out_rate;
	p->pi.direct = t->direct;
	p->pi.raw = t->raw;
	p->pi.refused = t->refused;
	if (t->info.seekable)
		set_mono(p, t);
	return init_resampler(p, t);
}

/* The frame a seek to MS went to. The decoders return its time rounded down again. */
static uint64_t seek_frame(uint32_t ms, uint32_t returned, unsigned int rate) {
	return (uint64_t)(ms - returned == 1 ? ms : returned) * rate / 1000;
}

/* The current track can't go on: an output error, and it pauses. */
static void track_failed(struct player *p, int err) {
	flush_ring(p);
	emit_error(p, err, AUDIOD_AT_OUTPUT, p->pi.id, AUDIOD_ERROR_OUTPUT);
	if (p->state == AUDIOD_PLAYING)
		p->state = AUDIOD_PAUSED;
	emit_state(p);
}

/*
 * The current track goes on through the ARM (resampling, EQ, beeps) from where the output is, to
 * the frame: a seek to that position in the other mode (doc/mp3-dsp.md "Direct output"). What the
 * DSP synthesized and a headset hasn't been sent is played by the ARM. After an error
 * direct output stays off until a track is opened (not a gapless next one). Not while the
 * decoder is on the next track already (rewind_next()). Returns whether the output's track
 * switched. The seek goes PLAYER_HISTORY frames further back, for skip_history(). Lock held, may
 * drop it.
 */
static bool leave_direct(struct player *p, bool error) {
	p->no_direct |= error;
	if (!p->cur || p->cur->id != p->pi.id)
		return false;
	wait_not_busy(p);
	struct track *t = p->cur;

	if (!t || !t->direct || t->id != p->pi.id)
		return false;
	uint32_t ms = position_ms(p);
	unsigned int rate = p->pi.out_rate;
	uint64_t frame = p->pos_start + p->rd - p->pos_frame;
	size_t left = !p->at_end && p->run_direct && p->cfg.out->direct_left ?
	              p->cfg.out->direct_left(p->cfg.out_ctx) : 0;
	unsigned refused = t->raw ? sink_aac_limit(p) : 0;
	int err = output_path(p, t, true);

	t->refused = p->pi.refused = refused;
	/* At its end the track stays stopped there; the next play seeks to its start. */
	if (!err && !p->at_end) {
		bool exact = p->pi.out_rate == rate && frame >= left;
		uint32_t from = ms;

		if (exact) {
			frame -= left;
			ms = (uint32_t)(frame * 1000 / rate);
			from = (uint32_t)((frame < PLAYER_HISTORY ? 0 : frame - PLAYER_HISTORY) * 1000 / rate);
		}
		err = seek_locked(p, from);
		if (!err && exact && frame - p->pos_start < rate / 100 + PLAYER_HISTORY)
			p->skip = (size_t)(frame - p->pos_start);
		p->resumed = p->running;
	}
	printf("audiod: direct output off at %lu ms: %d\n", (unsigned long)ms, err);
	if (err)
		track_failed(p, err);
	return true;
}

/* The output takes another rate than the current track was set up for: a Bluetooth sink connected
 * or went away since the track was opened. */
static bool rate_changed(struct player *p) {
	unsigned int rate = required_rate(p);

	if (!rate)
		rate = p->pi.direct ? p->pi.out_rate : audiod_out_rate(p->pi.sample_rate);
	return rate != p->pi.out_rate;
}

/* The track's granules are AAC frames for a sink that decodes them and the output isn't one, or the
 * other way round: it was opened before the sink connected, went away or took another codec. Or an
 * AAC sink couldn't take the track, and that sink is gone. */
static bool path_changed(const struct player *p) {
	unsigned limit = sink_aac_limit(p);

	if (p->pi.direct)
		return p->pi.raw != (limit != 0);
	/* The decoder can be in the next track already (match_rate() takes it back). */
	const struct track *t = p->cur && p->cur->id == p->pi.id ? p->cur : p->previous;

	return p->pi.refused && p->pi.refused != limit && t && t->id == p->pi.id &&
	       direct_possible(p, t, required_rate(p));
}

/* The track went on through the ARM when its sink went away, and the new one may take it direct. */
static bool direct_again(struct player *p) {
	bool again = p->try_direct && !p->pi.direct && p->cur && p->cur->id == p->pi.id &&
	             direct_possible(p, p->cur, required_rate(p));

	p->try_direct = false;
	return again;
}

static struct track *detach_next(struct player *p);

/*
 * The decoder is in the next track already: takes it back to the track that is heard, with the
 * next one at its start again. If that can't be rewound it is closed, and the client opens it
 * after the END. The end of the track is held back: the caller seeks, or calls advance(). Returns
 * false when the output has got to the next track. Lock held, the decoder idle; may drop the lock.
 */
static bool rewind_next(struct player *p) {
	struct track *next = detach_next(p);

	if (!next)
		return false;
	p->eos = false;
	p->next = next;
	p->dec_busy = true;
	pthread_mutex_unlock(&p->mu);
	bool again = next->info.seekable && dec_seek(next->dec, 0) >= 0;

	if (again)
		audiod_resampler_reset(&next->rs);
	else
		track_close(p, next);
	pthread_mutex_lock(&p->mu);
	if (!again) {
		p->next = NULL;
		next->used = false;
	}
	p->dec_busy = false;
	pthread_cond_broadcast(&p->busy_cv);
	return true;
}

/*
 * The DSP can't play the current track: it goes on through the ARM, or else it pauses. The output
 * loop must not come back with the same granule, as it would never sleep. A DSP held by GSM and
 * AAC that can't pass through aren't errors: the next tracks go direct again. Lock held, may
 * drop it.
 */
static void direct_failed(struct player *p, int err, bool passthrough) {
	uint32_t gen = p->gen;
	bool busy = err == -ENOTSUP && p->cfg.out->direct_ready &&
	            !p->cfg.out->direct_ready(p->cfg.out_ctx);

	if (passthrough)
		printf("audiod: AAC passthrough to PCM %d\n", err);
	else
		printf("audiod: direct output %s %d\n", busy ? "busy" : "failed", err);
	wait_not_busy(p);
	if (gen != p->gen)
		return; /* flushed meanwhile: what failed is gone */
	if ((p->cur && p->cur->id != p->pi.id && !rewind_next(p)) ||
	        !leave_direct(p, !busy && !passthrough))
		track_failed(p, err);
}

/*
 * Before the output starts: the current track goes on as the output takes it now, by a seek to its
 * position. A stream that can't seek loses what the ring held. A next track that the
 * decoder is in already starts over; it gets its own rate when it plays. Returns false when
 * nothing could be done. Lock held, may drop it.
 */
static bool match_rate(struct player *p) {
	wait_not_busy(p);
	struct track *t = p->cur;

	if (!t || p->state != AUDIOD_PLAYING)
		return true; /* stopped meanwhile */
	if (t->id != p->pi.id) {
		if (!rewind_next(p))
			return false;
		t = p->cur;
	}
	uint32_t ms = position_ms(p);
	bool seekable = t->info.seekable;

	if (!seekable)
		ms += (uint32_t)((p->wr - p->rd) * 1000 / p->pi.out_rate);
	p->try_direct = false;
	int err = output_path(p, t, !seekable);

	if (!err && seekable) {
		err = seek_locked(p, ms);
	} else if (!err) {
		struct mark m = {.pi = p->pi, .ms = ms, .start = (uint64_t)ms * p->pi.out_rate / 1000};

		flush_ring(p);
		add_mark(p, &m);
		pass_marks(p);
	}
	printf("audiod: output rate %u from %lu ms: %d\n", (unsigned int)p->pi.out_rate,
	        (unsigned long)ms, err);
	if (err)
		track_failed(p, err);
	return true;
}

/*
 * What the output has queued and the DSP hasn't asked for goes back into the ring, or away after a
 * flush: a pause, a seek, another volume, EQ or a beep is heard at once although the queue is deep.
 * The output thread's; the lock is held, and dropped around the call.
 */
static void out_take_back(struct player *p) {
	bool drop = p->drop;
	size_t max = drop ? SIZE_MAX : held(p) * 2;
	uint32_t gen = p->gen;

	p->drop = false;
	if (!max || !p->running || p->run_direct || !p->cfg.out->take_back)
		return;
	pthread_mutex_unlock(&p->mu);
	size_t block = p->cfg.out->block(p->cfg.out_ctx);
	size_t n = p->cfg.out->take_back(p->cfg.out_ctx, max);
	pthread_mutex_lock(&p->mu);
	p->st.taken_back += (uint32_t)(n / 2);
	if (n && p->eq.active && n / block < EQ_PAST) {
		p->n_blk -= (uint32_t)(n / block);
		memcpy(p->eq.z, p->eq_past[p->n_blk % EQ_PAST], sizeof(p->eq.z));
	}
	if (!drop && gen == p->gen) {
		/* What lies before the reserve may be overwritten already: the reserve shrinks by what
		 * goes back. */
		if (p->rd - p->back > p->hold)
			p->back = p->rd - p->hold;
		p->rd -= n / 2;
	}
}

static void levels_start(struct player *p) {
	memset(&p->lv, 0, sizeof(p->lv));
	p->lv.ring_ms = UINT32_MAX;
	p->lv_t0 = audiod_now_us();
}

/* The lowest level while streaming: not the prefill after a flush, nor the drain after the last
 * track's end. */
static void level(struct player *p, unsigned int rate) {
	uint32_t ms = (uint32_t)((p->wr - p->rd) * 1000 / rate);

	if (p->wr - p->rd >= p->ring_frames / 2)
		p->filled = true;
	if (!p->filled || p->eos)
		return;
	if (ms < p->st.ring_min_ms)
		p->st.ring_min_ms = ms;
	if (ms < p->lv.ring_ms)
		p->lv.ring_ms = ms;
}

/* The output thread's; the lock is held, and dropped around the call. */
static void report(struct player *p, unsigned int min_ms) {
	uint32_t ms = (audiod_now_us() - p->lv_t0) / 1000;

	if (!p->cfg.out->report || ms < min_ms)
		return;
	struct player_levels lv = p->lv;

	lv.ms = ms;
	lv.direct = p->run_direct;
	lv.volume = (uint8_t)p->level;
	lv.output = (uint8_t)p->run_output;
	pthread_mutex_unlock(&p->mu);
	lv.read_ms = acache_slowest_ms(p->cache);
	p->cfg.out->report(p->cfg.out_ctx, &lv);
	pthread_mutex_lock(&p->mu);
	levels_start(p);
}

/* Returns whether it dropped the lock. */
static bool out_stop(struct player *p) {
	if (!p->running)
		return false;
	report(p, 1000);
	out_take_back(p);
	pthread_mutex_unlock(&p->mu);
	p->cfg.out->stop(p->cfg.out_ctx);
	pthread_mutex_lock(&p->mu);
	p->running = false;
	p->run_direct = false;
	return true;
}

/* The output failed: playback pauses, with what the ring holds. Lock held, may drop it. */
static void output_failed(struct player *p, int err) {
	emit_error(p, err, AUDIOD_AT_OUTPUT, p->pi.id, AUDIOD_ERROR_OUTPUT);
	if (p->state == AUDIOD_PLAYING)
		p->state = AUDIOD_PAUSED;
	emit_state(p);
	p->sink = 0;
	/* A failed write still owns the PCM route and the audio clock request. */
	out_stop(p);
}

/* The wireless sink that played has gone: playback waits for it when it comes back, else it pauses.
 * Lock held, may drop it. */
static void sink_failed(struct player *p, int err) {
	if (p->state != AUDIOD_PLAYING || !p->cfg.sink_returns || !p->cfg.sink_returns(false)) {
		output_failed(p, err);
		return;
	}
	p->sink = 0;
	p->sink_gone = SINK_AWAITED;
	p->sink_gone_us = audiod_now_us();
	out_stop(p);
}

/* Whether playback still waits for the sink; pauses it when that stays away. Lock held, may drop
 * it. */
static bool sink_awaited(struct player *p) {
	uint32_t us = audiod_now_us() - p->sink_gone_us;

	if (p->cfg.out->preferred_rate()) {
		printf("audiod: the headset is back after %u ms\n", (unsigned int)(us / 1000));
		p->try_direct = true;
	} else if (us < SINK_WAIT_MS * 1000u && p->cfg.sink_returns(false)) {
		p->sink_gone = SINK_AWAITED;
		return true;
	} else if (p->sink_gone == SINK_AWAITED) {
		output_failed(p, -ENOTCONN);
	}
	p->sink_gone = SINK_KEPT;
	return false;
}

/* A wireless sink connected while the track plays on the phone's own output, which must start again
 * to move there. The second half of an AAC frame goes out with its first. */
static bool sink_came(struct player *p) {
	if (p->sink || !p->cfg.out->preferred_rate || !p->cfg.out->preferred_rate())
		return false;
	if (!p->run_direct)
		return true;
	struct jq_entry *next = jq_peek(p);
	return next && !next->again;
}

/* The wireless sink that playback started on has gone: a restart would open the loudspeaker. */
static bool sink_lost(const struct player *p) {
	return p->sink && p->cfg.out->preferred_rate() != p->sink;
}

static bool tone_stop(struct player *p) {
	if (!p->tone_on)
		return false;
	pthread_mutex_unlock(&p->mu);
	p->cfg.out->tone(p->cfg.out_ctx, NULL);
	pthread_mutex_lock(&p->mu);
	p->tone_on = false;
	return true;
}

static uint16_t output_gain(const struct player *p) {
	return p->cfg.out->digital_gain ? p->cfg.out->digital_gain(p->level, p->vol.gain) : p->vol.gain;
}

/* The ring begins before the place the track goes on from: the last of those frames are what the
 * output sent before it. Lock held, dropped around the output's call. */
static void skip_history(struct player *p) {
	int16_t before[2 * PLAYER_HISTORY] = {0};
	size_t have = (size_t)(p->wr - p->rd), n = have < p->skip ? have : p->skip;
	size_t last = n < PLAYER_HISTORY ? n : PLAYER_HISTORY;
	uint16_t gain = output_gain(p);

	p->rd += n - last;
	ring_get(p, before + 2 * (PLAYER_HISTORY - last), last);
	p->back = p->rd;
	p->skip = 0;
	if (!p->cfg.out->history)
		return;
	pthread_mutex_unlock(&p->mu);
	audiod_gain(before, 2 * PLAYER_HISTORY, gain);
	p->cfg.out->history(p->cfg.out_ctx, before);
	pthread_mutex_lock(&p->mu);
}

/* live: player_out_ops.live. */
static int out_start(struct player *p, unsigned int rate, bool direct, bool live) {
	int err;

	out_stop(p);
	tone_stop(p);
	unsigned int output = p->output, step = p->vol.step, channels = p->pi.channels;
	uint16_t gain = output_gain(p);

	if (p->eq.rate != rate) {
		audiod_eq_init(&p->eq, rate);
		audiod_eq_set(&p->eq, p->eq_gains);
	}
	p->vol_dirty = false;
	unsigned int sink = p->cfg.out->preferred_rate ? p->cfg.out->preferred_rate() : 0;
	if (sink && p->cfg.sink_returns)
		p->cfg.sink_returns(true);
	pthread_mutex_unlock(&p->mu);
	if (p->cfg.out->live)
		p->cfg.out->live(p->cfg.out_ctx, live);
	err = p->cfg.out->start(p->cfg.out_ctx, rate, output, step);
	if (!err && direct) {
		err = p->cfg.out->direct_start(p->cfg.out_ctx, channels, gain);
		if (!err && p->eq.active)
			err = p->cfg.out->direct_eq ? p->cfg.out->direct_eq(&p->eq) : -ENOTSUP;
		if (err)
			p->cfg.out->stop(p->cfg.out_ctx);
	}
	pthread_mutex_lock(&p->mu);
	if (err)
		return err;
	p->running = true;
	p->run_direct = direct;
	p->run_live = live;
	levels_start(p);
	p->drop = p->resumed = p->refill = p->led = p->full = false;
	p->back = p->rd;
	p->hold = p->cfg.out->take_back && !direct && !live && !sink ? p->cfg.out->back_max / 2 : 0;
	if (p->hold > p->ring_frames / 2)
		p->hold = p->ring_frames / 2;
	p->run_channels = channels;
	p->direct_cookie = 0;
	p->run_rate = rate;
	p->run_output = output;
	p->sink = sink;
	return 0;
}

/* Frames the output may take now: up to the end of the track or a change of rate. */
static size_t playable(const struct player *p, size_t want) {
	uint64_t avail = p->wr - p->rd;

	if (p->eos && p->eos_at - p->rd < avail)
		avail = p->eos_at - p->rd;
	for (unsigned int i = 0; i < p->n_marks; i++)
		if ((p->marks[i].pi.out_rate != p->run_rate || p->marks[i].pi.direct != p->run_direct ||
		            (p->run_direct && p->marks[i].pi.channels != p->run_channels)) &&
		        p->marks[i].at > p->rd) {
			if (p->marks[i].at - p->rd < avail)
				avail = p->marks[i].at - p->rd;
			break;
		}
	return avail < want ? (size_t)avail : want;
}

static void end_of_track(struct player *p) {
	struct audiod_msg m = {0};

	p->state = AUDIOD_STOPPED;
	p->at_end = true;
	p->back = p->rd; /* the rest plays out */
	m.u.end.track = p->pi.id;
	emit(p, AUDIOD_EVT_END, &m, sizeof(m.u.end));
	emit_state(p);
}

static void midi_out_stop(struct player *p) {
	if (!p->midi_on)
		return;
	pthread_mutex_unlock(&p->mu);
	if (p->midi_pcm) {
		p->cfg.out->stop(p->cfg.out_ctx);
		free(p->midi_pcm);
		p->midi_pcm = NULL;
	} else
		p->cfg.out->midi_stop(p->cfg.out_ctx);
	pthread_mutex_lock(&p->mu);
	p->midi_on = false;
	p->sink = 0;
}

/* A beep or tone over the DSP synth: its parts as notes on the synth's tone channel (the PCM
 * output is the synth's). The level's 2.5 dB steps are about 6 of velocity on the level curve. */
static void synth_beep(struct player *p) {
	struct midi_tone parts[MIDI_TONE_PARTS];
	unsigned int n = 0, level;
	uint32_t req = (uint32_t)p->beep_req;

	p->beep_req = -1;
	if (req & BEEP_REQ_TONE) {
		req &= ~BEEP_REQ_TONE;
		parts[0] = (struct midi_tone){(uint16_t)AUDIOD_TONE_FREQ(req), (uint16_t)AUDIOD_TONE_MS(req)};
		n = parts[0].ms ? 1 : 0;
		level = AUDIOD_TONE_LEVEL(req);
	} else {
		const struct audiod_beep_part *b = audiod_beep_parts(req & 0xFFu, &n);

		if (!b)
			return;
		if (n > MIDI_TONE_PARTS)
			n = MIDI_TONE_PARTS;
		for (unsigned int i = 0; i < n; i++)
			parts[i] = (struct midi_tone){b[i].freq, b[i].ms};
		level = req >> 8 & 0xFFu;
	}
	if (!n || level > AUDIOD_BEEP_LEVELS)
		return;
	unsigned int down = level ? (AUDIOD_BEEP_LEVELS - level) * 6 : 0;

	midi_player_tones(p->midi, parts, n, (uint8_t)(down < 120 ? 127 - down : 7));
}

/* The local synth has no PCM output. Render the same slots for the wireless encoder,
 * using the output thread's block so a close during a write can free the song. */
static void midi_wireless_step(struct player *p, unsigned rate) {
	const struct player_out_ops *out = p->cfg.out;
	int err = 0;

	if (!p->midi_on) {
		if (!out->wireless_start || (rate != 44100 && rate != 48000)) {
			output_failed(p, -ENOTSUP);
			return;
		}
		p->midi_pcm = calloc(1, sizeof(*p->midi_pcm));
		if (!p->midi_pcm) {
			output_failed(p, -ENOMEM);
			return;
		}
		if (p->cfg.sink_returns)
			p->cfg.sink_returns(true);
		pthread_mutex_unlock(&p->mu);
		err = out->wireless_start(p->cfg.out_ctx, rate);
		pthread_mutex_lock(&p->mu);
		if (err) {
			free(p->midi_pcm);
			p->midi_pcm = NULL;
		} else {
			p->midi_on = true;
			p->midi_output = p->output;
			p->sink = rate;
			return;
		}
	} else if (!midi_player_pcm(p->midi, p->midi_pcm, rate, p->blk)) {
		midi_out_stop(p);
		end_of_track(p);
	} else {
		size_t words = 2 * (rate / 50);
		uint16_t gain = output_gain(p);

		pthread_mutex_unlock(&p->mu);
		audiod_monitor_put(p->blk, words / 2, rate);
		audiod_gain(p->blk, words, gain);
		for (size_t i = 0; i < words && !err;) {
			size_t n = out->block(p->cfg.out_ctx);
			if (n > words - i)
				n = words - i;
			err = out->write(p->cfg.out_ctx, p->blk + i, n);
			i += n;
		}
		pthread_mutex_lock(&p->mu);
		p->st.blocks++;
		p->st.output_frames += words / 2;
	}
	if (err) {
		midi_out_stop(p);
		if (err == -ENOTCONN)
			sink_failed(p, err);
		else
			output_failed(p, err);
	}
	deliver(p);
}

/* One frame of the MIDI track to the synth, starting it first. Lock held, dropped around the
 * output's calls; the frame buffer is the output thread's own. */
static void midi_step(struct player *p) {
	if (p->running) {
		out_stop(p);
		p->sink = 0;
		return;
	}
	p->midi_restart = false;
	if (p->sink_gone != SINK_KEPT && sink_awaited(p)) {
		timed_wait(&p->out_cv, &p->mu, SINK_POLL_MS);
		return;
	}
	if (p->state != AUDIOD_PLAYING)
		return;
	unsigned rate = p->cfg.out->preferred_rate ? p->cfg.out->preferred_rate() : 0;
	if (p->midi_on && p->sink != rate) {
		bool lost = p->midi_pcm != NULL;

		midi_out_stop(p);
		if (lost)
			sink_failed(p, -ENOTCONN);
		return;
	}
	if (rate) {
		midi_wireless_step(p, rate);
		return;
	}
	if (!midi_player_frame(p->midi, p->frame)) {
		midi_out_stop(p);
		end_of_track(p);
		deliver(p);
		return;
	}
	bool start = !p->midi_on, vol = p->vol_dirty;
	unsigned int output = p->output, step = p->vol.step;
	uint16_t gain = p->vol.gain;
	int err;

	p->vol_dirty = false;
	pthread_mutex_unlock(&p->mu);
	if ((start || vol) && p->cfg.out->midi_gain)
		p->cfg.out->midi_gain(p->cfg.out_ctx, output, step, gain);
	if (start) {
		err = p->cfg.out->midi_start(p->cfg.out_ctx, output, step, p->frame);
	} else {
		if (vol)
			p->cfg.out->volume(p->cfg.out_ctx, step);
		err = p->cfg.out->midi_write(p->cfg.out_ctx, p->frame);
	}
	pthread_mutex_lock(&p->mu);
	if (start && !err) {
		p->midi_on = true;
		p->midi_output = output;
	}
	if (err) {
		midi_out_stop(p);
		emit_error(p, err, AUDIOD_AT_OUTPUT, p->pi.id, AUDIOD_ERROR_OUTPUT);
		if (p->state == AUDIOD_PLAYING)
			p->state = AUDIOD_PAUSED;
		emit_state(p);
	}
	p->st.blocks++;
	deliver(p);
}

/* One granule to the DSP (doc/mp3-dsp.md "Direct output"). Lock held, dropped around the call;
 * the entry stays valid meanwhile: only this thread moves jq_rd, and the decoder writes past
 * jq_wr only. */
static void direct_step(struct player *p) {
	struct jq_entry *e = jq_peek(p);

	pass_marks(p);
	if (!e || playable(p, e->frames) < e->frames) {
		if (p->eos && p->rd >= p->eos_at)
			return;
		if (!p->eos && to_headset(p) && sound_ahead(p) <= SENT_LAST_MS) {
			refill_start(p);
			return;
		}
		timed_wait(&p->out_cv, &p->mu, 2);
		return;
	}
	struct dec_direct_granule g = {.job = e->job ? (uint16_t *)(e + 1) : NULL,
	        .words = e->words, .head = e->head, .frames = e->frames,
	        .codec = e->codec, .again = e->again};
	uint32_t gen = p->gen;
	unsigned int sent = 0;

	pthread_mutex_unlock(&p->mu);
	int err = p->cfg.out->direct_granule(p->cfg.out_ctx, &g, &p->direct_cookie, &sent);
	pthread_mutex_lock(&p->mu);
	if (gen != p->gen)
		return; /* flushed meanwhile: e is gone */
	if (err) {
		/* What went out before the error plays: go on after it. */
		e->head += sent;
		e->frames -= sent;
		p->rd += sent;
		p->st.direct_frames += sent;
		if (err == -ENOTCONN || sink_lost(p))
			sink_failed(p, err);
		else
			direct_failed(p, err, g.codec == DEC_DIRECT_RAW_AAC);
		return;
	}
	jq_pop(p, e);
	p->rd += e->frames;
	p->st.direct_frames += e->frames;
	level(p, p->run_rate);
	dec_fill_check(p, p->run_rate);
	pthread_cond_broadcast(&p->dec_cv);
	deliver(p);
}

/* The capture's part of the output thread, with the lock held (dropped around the calls). */
static void capture_end(struct player *p, int why) {
	struct audiod_capture *c = p->cap_on;

	p->cap_on = NULL;
	if (p->cap_wanted == c) {
		p->cap_wanted = NULL;
		audiod_capture_unref(c);
	}
	p->cap_switching = c;
	pthread_mutex_unlock(&p->mu);
	p->cfg.out->capture_stop(p->cfg.out_ctx);
	audiod_capture_end(c, why);
	pthread_mutex_lock(&p->mu);
	p->cap_switching = NULL;
	audiod_capture_unref(c);
}

static void capture_begin(struct player *p) {
	struct audiod_capture *c = p->cap_wanted;
	const unsigned int output = p->output;

	audiod_capture_ref(c);
	p->beep_req = -1;
	p->cap_switching = c;
	pthread_mutex_unlock(&p->mu);
	int err = p->cfg.out->capture_start(p->cfg.out_ctx, audiod_capture_rate(c), output);
	pthread_mutex_lock(&p->mu);
	p->cap_switching = NULL;
	if (!err) {
		p->cap_on = c;
		p->cap_output = output;
		return;
	}
	printf("audiod: capture start %d\n", err);
	if (p->cap_wanted == c) {
		p->cap_wanted = NULL;
		audiod_capture_unref(c);
	}
	audiod_capture_end(c, err);
	audiod_capture_unref(c);
}

/* A headset plugged in or pulled: its microphone or the phone's goes on with the same capture. The
 * reader sees the change's time as a gap. */
static void capture_move(struct player *p) {
	struct audiod_capture *c = p->cap_on;
	const unsigned int output = p->output;

	p->cap_switching = c;
	pthread_mutex_unlock(&p->mu);
	p->cfg.out->capture_stop(p->cfg.out_ctx);
	int err = p->cfg.out->capture_start(p->cfg.out_ctx, audiod_capture_rate(c), output);
	pthread_mutex_lock(&p->mu);
	p->cap_switching = NULL;
	p->cap_output = output;
	printf("audiod: capture moved %d\n", err);
	if (err)
		capture_end(p, err);
}

/* Capture owns the DSP. Advance decoded PCM from the microphone clock
 * without starting a second hardware route. Called with mu held. */
static void capture_mix(struct player *p, int16_t *pcm, unsigned n) {
	if (p->state != AUDIOD_PLAYING || p->midi || p->at_end || p->drop)
		return;
	pass_marks(p);
	if (p->pi.direct) {
		leave_direct(p, false);
		return;
	}
	unsigned rate = p->pi.out_rate;
	if (!rate)
		return;
	unsigned hz = audiod_capture_rate(p->cap_on);
	unsigned frames = (rate * n + hz / 2) / hz;
	if (!frames)
		return;
	size_t got = playable(p, frames);
	size_t at = (size_t)(p->rd % p->ring_frames);
	for (unsigned i = 0; i < n; i++) {
		unsigned j = i * frames / n;
		if (j >= got)
			break;
		size_t k = 2 * ((at + j) % p->ring_frames);
		pcm[i] = (int16_t)((2 * (int)pcm[i] + p->ring[k] + p->ring[k + 1]) / 4);
	}
	p->rd += got;
	p->back = p->rd;
	dec_fill_check(p, rate);
	pthread_cond_broadcast(&p->dec_cv);
	if (p->eos && p->rd >= p->eos_at)
		end_of_track(p);
	deliver(p);
}

static void capture_block(struct player *p) {
	int16_t pcm[AUDIOD_CAPTURE_BLOCK_MAX];
	uint64_t t_us = 0;
	struct audiod_capture *c = p->cap_on;

	pthread_mutex_unlock(&p->mu);
	int n = p->cfg.out->capture_read(p->cfg.out_ctx, pcm, audiod_capture_block(c), &t_us, 100);
	if (n > 0 && audiod_monitor_mix()) {
		pthread_mutex_lock(&p->mu);
		capture_mix(p, pcm, (unsigned)n);
		pthread_mutex_unlock(&p->mu);
	}
	if (n > 0)
		audiod_capture_put(c, pcm, (size_t)n, t_us);
	pthread_mutex_lock(&p->mu);
	if (n < 0 && n != -ETIMEDOUT && p->cap_on == c) {
		printf("audiod: capture read %d\n", n);
		capture_end(p, n);
	}
}

/* Called with mu held, both at submission and after waiting for output. */
static bool tone_blocked(struct player *p) {
	return p->state == AUDIOD_PLAYING || p->midi_on || p->beep_req >= 0 ||
	       audiod_beep_active(&p->beep);
}

/* The tone's part of a round of the output loop; false: nothing of it to do. A tone plays alone,
 * and in a connected call only a call's own does, into its route. */
static bool tone_step(struct player *p, bool in_call) {
	if (p->tone_pending && (p->tone_req.call || !in_call)) {
		if (tone_stop(p) || (p->tone_req.call && out_stop(p)))
			return true;
		if (p->tone_req.call && p->midi_on) {
			midi_out_stop(p);
			return true;
		}
		const struct player_tone t = p->tone_req;

		p->tone_pending = false;
		if ((!t.words && !t.number) || (!t.call && tone_blocked(p)))
			return true;
		pthread_mutex_unlock(&p->mu);
		int err = p->cfg.out->tone(p->cfg.out_ctx, &t);
		pthread_mutex_lock(&p->mu);
		p->tone_on = err == 0;
		p->tone = t;
		if (err)
			printf("audiod: tone %d\n", err);
		return true;
	}
	if (!p->tone_on || (!in_call && p->beep_req >= 0))
		return false;
	if ((!p->tone.call && tone_blocked(p)) || !p->cfg.out->tone_active(p->cfg.out_ctx))
		return tone_stop(p);
	if (!deliver(p))
		timed_wait(&p->out_cv, &p->mu, 20);
	return true;
}

/* The output loop runs above the decoder, the UI and audiod's service: going round without a wait
 * it would stop the phone. After more rounds than any change of state takes that play nothing, each
 * one waits, whatever the cause. */
#define IDLE_ROUNDS 50u
struct loop_guard {
	uint64_t rd;
	uint32_t blocks;
	unsigned int rounds;
};

static void loop_guard(struct player *p, struct loop_guard *g) {
	if (p->state != AUDIOD_PLAYING || p->rd != g->rd || p->st.blocks != g->blocks) {
		*g = (struct loop_guard){.rd = p->rd, .blocks = p->st.blocks};
		return;
	}
	if (g->rounds < IDLE_ROUNDS)
		g->rounds++;
	else
		timed_wait(&p->out_cv, &p->mu, 2);
}

static bool voice_differs(const struct player *p, const struct player_voice *now) {
	if (!p->voice_wanted)
		return now->level != 0;
	return now->level != p->call_level || now->output != p->voice.output ||
	       now->muted != p->voice.muted;
}

/* What was written goes on being heard: silence now would be a gap where a late block isn't. */
static bool out_can_wait(const struct player *p, unsigned int rate) {
	if (p->hold)
		return p->cfg.out->queued(p->cfg.out_ctx) > (size_t)rate * 2 * QUEUE_LOW_MS / 1000;
	return sound_ahead(p) > (to_headset(p) ? SENT_LAST_MS : SENT_LOW_MS);
}

static void *output_main(void *arg) {
	struct player *p = arg;
	struct loop_guard guard = {0};
	struct player_voice voice = {0}; /* the call's route as it is */
	uint64_t voice_due = 0;          /* a route that failed: when it is tried again, 0 for never */
	bool voice_again = false;

	pthread_mutex_lock(&p->mu);
	while (!p->quit) {
		loop_guard(p, &guard);
		/* The output thread alone owns DSP start/stop, including a call arriving while
		 * a media operation has dropped the lock. Recheck after each transition. */
		if (p->cap_on && (p->cap_wanted != p->cap_on || p->voice_wanted || p->quit ||
		                         audiod_capture_ended(p->cap_on))) {
			capture_end(p, p->voice_wanted ? -EINTR : 0);
			continue;
		}
		if (p->cap_wanted && !p->cap_on && audiod_capture_ended(p->cap_wanted)) {
			audiod_capture_unref(p->cap_wanted);
			p->cap_wanted = NULL;
			continue;
		}
		if (p->cap_wanted && !p->cap_on && !voice.level && !p->voice_wanted) {
			if (out_stop(p) || tone_stop(p))
				continue;
			if (p->midi_on) {
				midi_out_stop(p);
				continue;
			}
			capture_begin(p);
			continue;
		}
		if (p->cap_on) {
			if (p->cap_output != p->output)
				capture_move(p);
			else
				capture_block(p);
			continue;
		}
		if (voice_again || voice_differs(p, &voice)) {
			const bool moves = voice_again || !voice.level || !p->voice_wanted ||
			                   voice.output != p->voice.output || voice.muted != p->voice.muted;

			if (out_stop(p))
				continue;
			if (moves && p->tone_on) {
				if (voice.level && p->voice_wanted && p->tone.endless && !p->tone_pending) {
					p->tone_req = p->tone;
					p->tone_pending = true;
				}
				tone_stop(p);
				continue;
			}
			if (p->midi_on) {
				midi_out_stop(p);
				continue;
			}
			voice = p->voice;
			voice.level = p->voice_wanted ? p->call_level : 0;
			/* Only this thread may touch the generator while mixing.
			 * Zeroing it would leave an active fade with rate zero. */
			if (voice.level)
				audiod_beep_init(&p->beep);
			pthread_mutex_unlock(&p->mu);
			int err = p->cfg.out->voice(p->cfg.out_ctx, &voice);

			if (voice.level && err)
				printf("audiod: call route failed %d, %s\n", err,
				        voice_again ? "the call has no sound" : "one more try");
			else if (voice.level && voice_again)
				printf("audiod: call route opened at the second try\n");
			voice_due = voice.level && err && !voice_again ? mono_ms() + VOICE_AGAIN_MS : 0;
			voice_again = false;
			pthread_mutex_lock(&p->mu);
			continue;
		}
		if (tone_step(p, voice.level != 0))
			continue;
		if (voice.level) {
			const uint64_t now = voice_due ? mono_ms() : 0;

			if (!voice_due)
				pthread_cond_wait(&p->out_cv, &p->mu);
			else if (now < voice_due)
				timed_wait(&p->out_cv, &p->mu, (unsigned int)(voice_due - now));
			else
				voice_again = true;
			continue;
		}
		if (p->midi_on && (!p->midi || p->state != AUDIOD_PLAYING || p->midi_restart ||
		                          p->midi_output != p->output)) {
			midi_out_stop(p);
			p->midi_restart = false;
			continue;
		}
		/* A request made while out_stop() or deliver() had the lock dropped has already
		 * signalled out_cv: look again instead of waiting for the next one. */
		if (p->midi && p->bank_state != BANK_READY) {
			bool dropped = out_stop(p);

			dropped |= deliver(p);
			if (!dropped && !p->quit)
				pthread_cond_wait(&p->out_cv, &p->mu);
			continue;
		}
		if (p->beep_off) {
			p->beep_off = false;
			audiod_beep_init(&p->beep);
		}
		if (p->beep_req >= 0 && !p->tone.call)
			tone_stop(p);
		/* The phone's key click is the stock's: over anything that plays. */
		if (p->beep_req >= 0 && !(p->beep_req & BEEP_REQ_TONE) &&
		    (unsigned int)p->beep_req % 256u == AUDIOD_BEEP_KEY && p->cfg.out->key_click &&
		    !p->no_click) {
			pthread_mutex_unlock(&p->mu);
			int err = p->cfg.out->key_click(p->cfg.out_ctx);

			pthread_mutex_lock(&p->mu);
			if (err == -ENOTSUP) {
				/* This beep and the next ones take the software's path below. */
				p->no_click = true;
				printf("audiod: no key click on this output (%d), key beeps are the software's\n",
				        err);
				continue;
			}
			p->beep_req = -1;
			if (err && err != p->click_err)
				printf("audiod: key click %d\n", err);
			p->click_err = err;
			continue;
		}
		if (p->beep_req >= 0)
			tone_stop(p);
		if (p->midi && p->state == AUDIOD_PLAYING && !p->at_end) {
			if (p->beep_req >= 0)
				synth_beep(p);
			midi_step(p);
			continue;
		}
		/* A beep needs the ARM path: the track switches to it, or else the beep is dropped. */
		if (p->beep_req >= 0 && (p->run_direct || p->pi.direct)) {
			if (p->pi.direct && !leave_direct(p, false))
				p->beep_req = -1;
			else
				out_stop(p);
			continue;
		}
		if (p->beep_req >= 0) {
			unsigned int need = required_rate(p);
			unsigned int rate = p->running ? p->run_rate : need ? need :
			        p->pi.out_rate ? p->pi.out_rate : 48000;

			if (p->beep_req & BEEP_REQ_TONE)
				audiod_tone_start(&p->beep, (uint32_t)p->beep_req & ~BEEP_REQ_TONE, rate);
			else
				audiod_beep_start(&p->beep, (unsigned int)p->beep_req, rate);
			p->beep_req = -1;
			out_take_back(p);
		}
		if (p->drop)
			out_take_back(p);
		pass_marks(p);
		bool play = p->state == AUDIOD_PLAYING && !p->at_end;
		bool beep = audiod_beep_active(&p->beep);

		if (play && p->eos && p->rd >= p->eos_at) {
			end_of_track(p);
			play = false;
		}
		bool awaited = play && p->sink_gone != SINK_KEPT && sink_awaited(p);

		if (awaited || p->state != AUDIOD_PLAYING)
			play = false;
		if (!awaited && p->sink_gone == SINK_AWAITED)
			p->sink_gone = SINK_AWAITED_PAUSED;
		if (!play && !beep) {
			p->sink = 0;
			bool dropped = out_stop(p);

			pthread_cond_broadcast(&p->busy_cv);
			dropped |= deliver(p);
			if (dropped || p->quit || p->beep_req >= 0)
				continue;
			if (awaited)
				timed_wait(&p->out_cv, &p->mu, SINK_POLL_MS);
			else
				pthread_cond_wait(&p->out_cv, &p->mu);
			continue;
		}
		if (play && sink_lost(p)) {
			sink_failed(p, -ENOTCONN);
			deliver(p);
			continue;
		}
		if (play && p->running && (path_changed(p) || sink_came(p))) {
			p->try_direct = true;
			out_stop(p);
			continue;
		}
		unsigned int rate = play ? p->pi.out_rate : p->running ? p->run_rate : p->beep.rate;
		bool direct = play && p->pi.direct;

		if (p->eq_dirty) {
			bool restart = p->running && p->run_direct && direct_eq_supported(p) &&
			        memcmp(p->eq.gains, p->eq_gains, sizeof(p->eq_gains));
			/* AAC appends the second half of a frame using the first half's
			 * cookie. Drain that half before restarting the output. */
			struct jq_entry *next = restart ? jq_peek(p) : NULL;
			if (!restart || (next && !next->again)) {
				out_take_back(p);
				audiod_eq_set(&p->eq, p->eq_gains);
				p->eq_dirty = false;
				if (restart) {
					out_stop(p);
					continue;
				}
			}
		}
		bool live = !play || (p->cur && p->cur->feed);

		if (direct && (audiod_monitor_active() || (p->eq.active && !direct_eq_supported(p))) &&
		        leave_direct(p, false))
			continue;

		/* Leaving direct output seeks the decoder and empties the PCM
		 * ring. Re-prime the wireless clock before requesting a block.
		 * This stops only the producer, keeping the A2DP stream open. */
		if (play && p->running && p->run_direct && !direct && p->cfg.out->preferred_rate &&
		        p->cfg.out->preferred_rate()) {
			out_stop(p);
			continue;
		}
		if (play && (!p->running || p->run_rate != rate || p->run_output != p->output) &&
		        (rate_changed(p) || path_changed(p) || direct_again(p)) && match_rate(p))
			continue;
		if (play && !p->running && !p->eos) {
			unsigned prefill = PREFILL_MS;
			/* The wireless encoder runs below the decoder. Let decoding
			 * reach background priority before starting its output clock. */
			if (p->cur && !p->cur->feed && !p->resumed && p->cfg.out->preferred_rate &&
			    p->cfg.out->preferred_rate() && p->ring_frames >= (uint64_t)rate) {
				prefill += FILL_MS;
				/* Wideband speech shares the DSP with the wireless encoder. */
				if (p->cur->info.format == TAGS_FMT_AMR_WB)
					prefill += FILL_MS;
			}
			if (p->wr - p->rd < (uint64_t)rate * prefill / 1000) {
				timed_wait(&p->out_cv, &p->mu, 20);
				continue;
			}
		}
		if (play && p->skip) {
			size_t have = (size_t)(p->wr - p->rd);

			if (have < p->skip && !p->eos) {
				timed_wait(&p->out_cv, &p->mu, 2);
				continue;
			}
			skip_history(p);
			continue;
		}
		if (p->running && p->run_direct && !direct && p->run_rate == rate &&
		        p->run_output == p->output && p->cfg.out->direct_end) {
			/* Left direct output at the same rate: the stream goes on with PCM blocks once
			 * the DSP's FIFO has played out (dsp_pcm_direct_end()). */
			pthread_mutex_unlock(&p->mu);
			int err = p->cfg.out->direct_end(p->cfg.out_ctx);
			pthread_mutex_lock(&p->mu);
			if (!err)
				p->run_direct = false;
			else if (sink_lost(p))
				continue;
		}
		if (!p->running || p->run_rate != rate || p->run_output != p->output ||
		        p->run_direct != direct || (direct && p->run_channels != p->pi.channels) ||
		        (p->run_live && !live)) {
			int err = out_start(p, rate, direct, live);

			if (err && direct) {
				direct_failed(p, err, false);
				continue;
			}
			if (err) {
				audiod_beep_init(&p->beep);
				output_failed(p, err);
				deliver(p);
				continue;
			}
		}
		if (p->vol_dirty) {
			unsigned int step = p->vol.step;
			uint16_t gain = output_gain(p);

			p->vol_dirty = false;
			out_take_back(p);
			pthread_mutex_unlock(&p->mu);
			p->cfg.out->volume(p->cfg.out_ctx, step);
			if (direct)
				p->cfg.out->direct_gain(p->cfg.out_ctx, gain);
			pthread_mutex_lock(&p->mu);
		}
		report(p, PLAYER_REPORT_MS);
		dec_fill_check(p, rate);
		if (play && (radio_full(p, rate) || (p->refill && refilling(p, rate)))) {
			timed_wait(&p->out_cv, &p->mu, 10);
			continue;
		}
		if (direct) {
			direct_step(p);
			continue;
		}
		size_t n = p->cfg.out->block(p->cfg.out_ctx);

		if (n > p->blk_cap)
			n = p->blk_cap;
		size_t frames = n / 2, got = 0;

		if (play) {
			/* Half a block of waiting still leaves the queued block playing. */
			unsigned int budget = (unsigned int)(frames * 500 / rate), waited = 0;

			while (playable(p, frames) < frames && playable(p, frames) == p->wr - p->rd &&
			        !p->eos && !p->drop && p->state == AUDIOD_PLAYING && !p->quit &&
			        (waited < budget || p->cfg.offline || out_can_wait(p, rate))) {
				timed_wait(&p->out_cv, &p->mu, 2);
				waited += 2;
				dec_fill_check(p, rate);
			}
			if (p->state != AUDIOD_PLAYING || p->quit || p->drop)
				continue;
			got = playable(p, frames);
			if (got < frames && got == p->wr - p->rd && !p->eos && to_headset(p)) {
				refill_start(p);
				continue;
			}
			ring_get(p, p->blk, got);
			for (size_t i = 0; i < got * 2; i += PEAK_STEP) {
				unsigned int a = (unsigned int)abs(p->blk[i]);
				if (a > p->lv.peak)
					p->lv.peak = (uint16_t)a;
			}
			level(p, rate);
			dec_fill_check(p, rate);
			pthread_cond_broadcast(&p->dec_cv);
			bool boundary = (p->eos && p->rd >= p->eos_at);

			for (unsigned int i = 0; i < p->n_marks; i++)
				if (p->marks[i].at == p->rd &&
				        (p->marks[i].pi.out_rate != rate || p->marks[i].pi.direct))
					boundary = true;
			if (got < frames && !boundary) {
				p->st.underruns++;
				p->st.underrun_ms += (uint32_t)((frames - got) * 1000 / rate);
				p->lv.shorts++;
				p->lv.short_ms += (uint32_t)((frames - got) * 1000 / rate);
			}
		}
		memset(p->blk + 2 * got, 0, (frames - got) * 4);
		if (got < frames || audiod_beep_active(&p->beep))
			p->back = p->rd;
		if (p->eq.active)
			memcpy(p->eq_past[p->n_blk++ % EQ_PAST], p->eq.z, sizeof(p->eq.z));
		uint16_t gain = output_gain(p);

		pthread_mutex_unlock(&p->mu);
		uint32_t t0 = audiod_now_us();

		audiod_eq_process(&p->eq, p->blk, got);
		if (audiod_beep_active(&p->beep))
			audiod_beep_mix(&p->beep, p->blk, frames);
		audiod_monitor_put(p->blk, frames, rate);
		audiod_gain(p->blk, frames * 2, gain);
		uint32_t t1 = audiod_now_us();
		int err = p->cfg.out->write(p->cfg.out_ctx, p->blk, frames * 2);

		pthread_mutex_lock(&p->mu);
		p->st.output_us += t1 - t0;
		p->st.blocks++;
		p->st.output_frames += frames;
		if (err == -ENOTCONN && play)
			sink_failed(p, err);
		else if (err)
			output_failed(p, err);
		deliver(p);
	}
	if (p->cap_on)
		capture_end(p, 0);
	out_stop(p);
	midi_out_stop(p);
	tone_stop(p);
	pthread_mutex_unlock(&p->mu);
	if (voice.level) {
		voice.level = 0;
		p->cfg.out->voice(p->cfg.out_ctx, &voice);
	}
	return NULL;
}

/* --- API ------------------------------------------------------------------------------------- */

int player_create(const struct player_config *cfg, struct player **out) {
	struct player *p = calloc(1, sizeof(*p));
	unsigned int ring_ms;
	int err = -ENOMEM;

	*out = NULL;
	if (!p)
		return -ENOMEM;
	p->cfg = *cfg;
	dec_register_arm();
	ring_ms = cfg->ring_ms ? cfg->ring_ms : 2000;
	p->ring_frames = (size_t)48 * ring_ms;
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	/* S66 has a fixed 16 kHz IMA output. Keep at least two full
	 * resampler chunks and the requested playback duration. */
	if (cfg->out->fixed_rate == 16000) {
		p->ring_frames = (size_t)16 * ring_ms;
		if (p->ring_frames < 2 * DEC_CHUNK_OUT)
			p->ring_frames = 2 * DEC_CHUNK_OUT;
	}
#endif
	p->ring = malloc(p->ring_frames * 4);
	p->pcm = malloc(DEC_CHUNK_MAX * 2 * sizeof(int16_t));
	p->rsout = malloc(DEC_CHUNK_OUT * 2 * sizeof(int16_t));
	p->blk_cap = 4096;
	p->blk = malloc(p->blk_cap * sizeof(int16_t));
	if (cfg->out->direct_granule) {
		p->jq_bytes = p->ring_frames * 4;
		p->jq = malloc(p->jq_bytes); /* without it, no direct output */
	}
	if (!p->ring || !p->pcm || !p->rsout || !p->blk)
		goto fail;
	p->beep_req = -1;
	p->level = AUDIOD_VOLUME_DEFAULT;
	p->call_level = 3;
	audiod_volume_map(p->cfg.step_db10[0], p->level, &p->vol);
	audiod_eq_init(&p->eq, 44100);
	audiod_beep_init(&p->beep);
	p->st.ring_min_ms = UINT32_MAX;
	pthread_mutex_init(&p->mu, NULL);
	const uint8_t *tone;
	size_t tone_size;

	while (cfg->out->stock_tone && p->stock_tones < UINT8_MAX &&
	        !cfg->out->stock_tone(p->stock_tones + 1u, &tone, &tone_size))
		p->stock_tones++;
	pthread_cond_init(&p->dec_cv, NULL);
	pthread_cond_init(&p->out_cv, NULL);
	pthread_cond_init(&p->busy_cv, NULL);
	pthread_cond_init(&p->ev_cv, NULL);
	p->cache = acache_create(cfg->cache_block ? cfg->cache_block : 8192,
	        cfg->cache_blocks ? cfg->cache_blocks : 32, cfg->priorities ? AUDIOD_PRIO_READER : 0);
	if (!p->cache)
		goto fail_sync;
	err = -audiod_thread_start(&p->dec_th, "audiod-dec", cfg->priorities ? AUDIOD_PRIO_DECODE : 0,
	        AUDIOD_STACK_DECODE, decode_main, p);
	if (err)
		goto fail_sync;
	p->dec_started = true;
	err = -audiod_thread_start(&p->out_th, "audiod-out", cfg->priorities ? AUDIOD_PRIO_OUTPUT : 0,
	        p->cfg.out->stack ? p->cfg.out->stack : AUDIOD_STACK_OTHER, output_main, p);
	if (err)
		goto fail_sync;
	p->out_started = true;
	*out = p;
	return 0;
fail_sync:
	player_destroy(p);
	return err;
fail:
	free(p->ring);
	free(p->pcm);
	free(p->rsout);
	free(p->blk);
	free(p->jq);
	free(p);
	return err;
}

void player_destroy(struct player *p) {
	if (!p)
		return;
	player_stop(p);
	pthread_mutex_lock(&p->mu);
	p->quit = true;
	pthread_cond_broadcast(&p->dec_cv);
	pthread_cond_broadcast(&p->out_cv);
	pthread_mutex_unlock(&p->mu);
	if (p->dec_started)
		pthread_join(p->dec_th, NULL);
	if (p->out_started)
		pthread_join(p->out_th, NULL);
	if (p->bank_started)
		pthread_join(p->bank_th, NULL);
	if (p->cap_wanted) {
		audiod_capture_end(p->cap_wanted, 0);
		audiod_capture_unref(p->cap_wanted);
	}
	acache_destroy(p->cache);
	pthread_mutex_destroy(&p->mu);
	pthread_cond_destroy(&p->dec_cv);
	pthread_cond_destroy(&p->out_cv);
	pthread_cond_destroy(&p->busy_cv);
	pthread_cond_destroy(&p->ev_cv);
	free(p->ring);
	free(p->pcm);
	free(p->rsout);
	free(p->blk);
	free(p->jq);
	free(p);
}

/* Takes both tracks off the decode side; returns them in old[] to close without the lock. */
static void detach_all(struct player *p, struct track *old[2]) {
	abort_feeds(p);
	wait_not_busy(p);
	old[0] = p->cur;
	old[1] = p->next ? p->next : p->previous;
	p->cur = p->next = p->previous = NULL;
	flush_ring(p);
}

static void close_detached(struct player *p, struct track *old[2]) {
	for (unsigned int i = 0; i < 2; i++)
		if (old[i]) {
			track_close(p, old[i]);
			track_release(p, old[i]);
		}
}

/* --- MIDI ------------------------------------------------------------------------------------ */

static bool midi_path(const char *path) {
	const char *dot = strrchr(path, '.');

	return dot && (strcasecmp(dot, ".mid") == 0 || strcasecmp(dot, ".midi") == 0 ||
	                  strcasecmp(dot, ".kar") == 0);
}

/* A MIDI file for the DSP synth. An output without one has no MIDI. */
static bool synth_path(const struct player *p, const char *path) {
	return p->cfg.out->midi_bank && midi_path(path);
}

/* Drops the MIDI track; the output thread stops the synth. Lock held. */
static void midi_close_locked(struct player *p) {
	free(p->midi);
	free(p->midi_data);
	p->midi = NULL;
	p->midi_data = NULL;
	p->midi_path[0] = '\0';
}

static int midi_load(const char *path, uint8_t **data, size_t *len) {
	FILE *f = fopen(path, "rb");
	long size;
	int err = 0;

	*data = NULL;
	if (!f)
		return -errno;
	if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0)
		err = -EIO;
	else if ((unsigned long)size > MIDI_FILE_MAX)
		err = -EFBIG;
	else if (!(*data = malloc(size ? (size_t)size : 1)))
		err = -ENOMEM;
	else if (fread(*data, 1, (size_t)size, f) != (size_t)size)
		err = -EIO;
	fclose(f);
	if (err) {
		free(*data);
		*data = NULL;
	}
	*len = err ? 0 : (size_t)size;
	return err;
}

/* Asks the output for the bank, off the service thread and below the UI. A MIDI track opened
 * meanwhile waits for it; one that fails with it is reported as not opened. */
static void *bank_main(void *arg) {
	struct player *p = arg;
	struct midi_bank bank;
	int err = p->cfg.out->midi_bank(p->cfg.out_ctx, &bank);

	pthread_mutex_lock(&p->mu);
	if (!err) {
		p->bank = bank;
		p->bank_state = BANK_READY;
		if (p->midi)
			p->midi->synth.bank = bank;
	} else {
		p->bank_state = err;
		if (p->midi) {
			emit_error(p, err, AUDIOD_AT_OPEN, p->pi.id,
			        p->midi_path[0] ? AUDIOD_ERROR_FILE : AUDIOD_ERROR_MIDI);
			midi_close_locked(p);
			p->state = AUDIOD_STOPPED;
			memset(&p->pi, 0, sizeof(p->pi));
			emit_state(p);
		}
	}
	pthread_cond_broadcast(&p->out_cv);
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	return NULL;
}

/* Lock held. */
static int bank_search_start(struct player *p) {
	int err = -audiod_thread_start(&p->bank_th, "audiod-bank",
	        p->cfg.priorities ? AUDIOD_PRIO_BANK : 0, AUDIOD_STACK_OTHER, bank_main, p);

	if (!err) {
		p->bank_state = BANK_SEARCHING;
		p->bank_started = true;
	}
	return err;
}

/* Opens MIDI data (taking it over) as the current track. */
static int open_midi(struct player *p, uint8_t *data, size_t len, const char *path,
        const struct player_midi *opt) {
	struct midi_player *mp = calloc(1, sizeof(*mp));
	struct midi_info info;
	struct track *old[2];
	struct midi_bank bank;
	int err = mp ? 0 : -ENOMEM;

	pthread_mutex_lock(&p->mu);
	if (!p->cfg.out->midi_bank)
		err = -ENOTSUP;
	else if (p->bank_state < 0)
		err = p->bank_state;
	else if (!err && p->bank_state == BANK_UNKNOWN)
		err = bank_search_start(p);
	bank = p->bank;
	pthread_mutex_unlock(&p->mu);
	if (!err)
		err = midi_player_open(mp, data, len, &bank);
	if (!err)
		err = midi_info(data, len, &info);
	pthread_mutex_lock(&p->mu);
	if (!err && p->bank_state < 0)
		err = p->bank_state;
	if (err) {
		free(mp);
		free(data);
		emit_error(p, err, AUDIOD_AT_OPEN, ++p->track_ids,
		        path ? AUDIOD_ERROR_FILE : AUDIOD_ERROR_MIDI);
		emit_state(p);
		deliver(p);
		pthread_mutex_unlock(&p->mu);
		return err;
	}
	detach_all(p, old);
	midi_close_locked(p);
	/* The search may have ended while detach_all() waited: bank_main() had no track to tell. */
	if (p->bank_state < 0) {
		err = p->bank_state;
		free(mp);
		free(data);
		p->state = AUDIOD_STOPPED;
		memset(&p->pi, 0, sizeof(p->pi));
		emit_error(p, err, AUDIOD_AT_OPEN, ++p->track_ids,
		        path ? AUDIOD_ERROR_FILE : AUDIOD_ERROR_MIDI);
		emit_state(p);
		deliver(p);
		pthread_mutex_unlock(&p->mu);
		close_detached(p, old);
		return err;
	}
	if (p->bank_state == BANK_READY)
		mp->synth.bank = p->bank;
	mp->loops = opt->loops ? opt->loops : 1;
	mp->synth.master = (uint8_t)((opt->level > 100 ? 100 : opt->level) * 127 / 100);
	if (opt->start_ms)
		midi_player_seek(mp, opt->start_ms);
	p->midi = mp;
	p->midi_data = data;
	snprintf(p->midi_path, sizeof(p->midi_path), "%s", path ? path : "");
	p->midi_restart = true;
	memset(&p->pi, 0, sizeof(p->pi));
	p->pi.id = ++p->track_ids;
	p->pi.format = TAGS_FMT_MIDI;
	p->pi.channels = 2;
	p->pi.sample_rate = p->pi.out_rate = MIDI_RATE;
	p->pi.duration_ms = info.duration_ms;
	p->state = opt->play ? AUDIOD_PLAYING : AUDIOD_PAUSED;
	emit_track(p, &p->pi, false);
	emit_state(p);
	pthread_cond_broadcast(&p->out_cv);
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	close_detached(p, old);
	return 0;
}

int player_open_midi(struct player *p, const uint8_t *data, size_t len,
        const struct player_midi *opt) {
	if (!data || !len)
		return -EINVAL;
	uint8_t *copy = malloc(len);

	if (!copy)
		return -ENOMEM;
	memcpy(copy, data, len);
	return open_midi(p, copy, len, NULL, opt);
}

int player_midi_level(struct player *p, unsigned int level) {
	int err = 0;

	pthread_mutex_lock(&p->mu);
	if (p->midi)
		midi_synth_set_master(&p->midi->synth, (uint8_t)((level > 100 ? 100 : level) * 127 / 100));
	else
		err = -ENOENT;
	pthread_mutex_unlock(&p->mu);
	return err;
}

static int open_current(struct player *p, const char *path, struct audiod_feed *feed,
        uint32_t start_ms, bool play) {
	struct track *old[2], *t;
	uint32_t pos = 0;
	int err;

	if (!feed && synth_path(p, path)) {
		const struct player_midi opt = {.start_ms = start_ms, .play = play, .loops = 1,
		        .level = 100};
		uint8_t *data = NULL;
		size_t len = 0;

		if ((err = midi_load(path, &data, &len)) < 0) {
			pthread_mutex_lock(&p->mu);
			emit_error(p, err, AUDIOD_AT_READ, ++p->track_ids, AUDIOD_ERROR_FILE);
			emit_state(p);
			deliver(p);
			pthread_mutex_unlock(&p->mu);
			return err;
		}
		return open_midi(p, data, len, path, &opt);
	}
	pthread_mutex_lock(&p->mu);
	detach_all(p, old);
	midi_close_locked(p);
	p->no_direct = false;
	p->dec_busy = true;
	p->state = AUDIOD_STOPPED;
	memset(&p->pi, 0, sizeof(p->pi));
	pthread_mutex_unlock(&p->mu);
	close_detached(p, old);

	pthread_mutex_lock(&p->mu);
	t = free_track(p);
	t->id = ++p->track_ids;
	pthread_mutex_unlock(&p->mu);
	acache_set_active(p->cache, 0);
	err = track_open(p, t, 0, path, feed, start_ms, &pos);

	pthread_mutex_lock(&p->mu);
	p->dec_busy = false;
	pthread_cond_broadcast(&p->busy_cv);
	if (err) {
		t->used = false;
		emit_error(p, err, err == -ENOENT || err == -EIO ? AUDIOD_AT_READ : AUDIOD_AT_OPEN,
		        t->id, feed ? AUDIOD_ERROR_FEED : AUDIOD_ERROR_FILE);
		emit_state(p);
		deliver(p);
		pthread_mutex_unlock(&p->mu);
		return err;
	}
	struct mark m = {0};

	p->cur = t;
	play_info_of(t, &m.pi);
	m.ms = pos;
	m.start = seek_frame(start_ms, pos, m.pi.out_rate);
	flush_ring(p);
	lag_fill = true;
	add_mark(p, &m);
	pass_marks(p);
	p->state = play ? AUDIOD_PLAYING : AUDIOD_PAUSED;
	emit_track(p, &p->pi, false);
	emit_state(p);
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

/* The caller holds the lock and has waited for the decoder. Before the
 * audible boundary, keep the current song's exact samples and seek state. */
static struct track *detach_next(struct player *p) {
	struct track *old = p->next;

	if (p->previous && p->previous->id == p->pi.id) {
		for (unsigned int i = 0; i < p->n_marks; i++) {
			const struct mark *m = &p->marks[i];
			if (!m->announce || m->ended != p->pi.id)
				continue;
			if (m->at < p->rd)
				return NULL; /* already submitted to the output */
			old = p->cur;
			p->cur = p->previous;
			p->previous = NULL;
			acache_set_active(p->cache, p->cur->slot);
			p->wr = m->at;
			p->jq_wr = p->jq_put = m->jq;
			p->n_marks = i;
			p->eos_at = p->wr;
			p->dec_done = p->eos = true;
			pthread_cond_broadcast(&p->out_cv);
			return old;
		}
		return NULL;
	}
	p->next = NULL;
	return old;
}

int player_cancel_next(struct player *p, uint32_t track) {
	struct track *old = NULL;

	pthread_mutex_lock(&p->mu);
	if (track && track == p->pi.id && (p->next || p->previous)) {
		wait_not_busy(p);
		if (track == p->pi.id)
			old = detach_next(p);
	}
	if (old) {
		emit_state(p);
		deliver(p);
	}
	pthread_mutex_unlock(&p->mu);
	if (old) {
		track_close(p, old);
		track_release(p, old);
	}
	return 0;
}

/* A queued preload may arrive after a stop, a handoff to video or the end
 * of the song. Only unconditional opens may then start a new track. */
static bool stale_preload(struct player *p, uint32_t after) {
	return after && (after != p->pi.id || p->at_end || !p->cur || p->cur->feed);
}

static int open_next(struct player *p, const char *path, uint32_t after) {
	struct track *old, *t;
	uint32_t pos;
	unsigned int slot;
	int err;

	pthread_mutex_lock(&p->mu);
	if (stale_preload(p, after)) {
		pthread_mutex_unlock(&p->mu);
		return -ECANCELED;
	}
	if (!p->midi && (!p->cur || p->at_end || p->cur->feed)) {
		pthread_mutex_unlock(&p->mu);
		return open_current(p, path, NULL, 0, true);
	}
	/* No gapless start into or out of the synth: the client opens it at the end (mediad does). */
	if (p->midi || synth_path(p, path)) {
		pthread_mutex_unlock(&p->mu);
		return -ENOTSUP;
	}
	wait_not_busy(p);
	if (stale_preload(p, after)) {
		pthread_mutex_unlock(&p->mu);
		return -ECANCELED;
	}
	if (p->previous && p->previous->id != p->pi.id) {
		old = p->previous;
		p->previous = NULL;
	} else {
		old = detach_next(p);
		if (p->previous) {
			pthread_mutex_unlock(&p->mu);
			return -EBUSY;
		}
	}
	p->dec_busy = true;
	pthread_mutex_unlock(&p->mu);
	if (old) {
		track_close(p, old);
		track_release(p, old);
	}
	pthread_mutex_lock(&p->mu);
	t = free_track(p);
	t->id = ++p->track_ids;
	slot = p->cur->slot ^ 1;
	pthread_mutex_unlock(&p->mu);
	err = track_open(p, t, slot, path, NULL, 0, &pos);

	pthread_mutex_lock(&p->mu);
	p->dec_busy = false;
	pthread_cond_broadcast(&p->busy_cv);
	pthread_cond_signal(&p->dec_cv);
	if (err) {
		t->used = false;
		emit_error(p, err, AUDIOD_AT_OPEN, t->id, AUDIOD_ERROR_PRELOAD);
		deliver(p);
		pthread_mutex_unlock(&p->mu);
		return err;
	}
	if (stale_preload(p, after)) {
		pthread_mutex_unlock(&p->mu);
		track_close(p, t);
		track_release(p, t);
		return -ECANCELED;
	}
	p->next = t;
	if (p->dec_done && p->cur) {
		/* The current track was already decoded to its end: follow it with this one. */
		p->eos = false;
		advance(p);
	}
	emit_state(p);
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

int player_open(
        struct player *p, unsigned int slot, const char *path, uint32_t arg, bool play) {
	if (!path || !*path || slot > 1)
		return -EINVAL;
	return slot == 0 ? open_current(p, path, NULL, arg, play) : open_next(p, path, arg);
}

int player_open_feed(struct player *p, struct audiod_feed *feed, uint32_t start_ms, bool play) {
	if (!feed)
		return -EINVAL;
	return open_current(p, "feed", feed, start_ms, play);
}

static int seek_locked(struct player *p, uint32_t ms);

int player_play(struct player *p) {
	int err = 0;

	pthread_mutex_lock(&p->mu);
	if (!p->cur && !p->pi.id) {
		pthread_mutex_unlock(&p->mu);
		return -ENOENT;
	}
	if (p->at_end)
		err = seek_locked(p, 0);
	if (!err && p->state != AUDIOD_PLAYING) {
		p->state = AUDIOD_PLAYING;
		emit_state(p);
	}
	pthread_cond_broadcast(&p->out_cv);
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	return err;
}

int player_pause(struct player *p) {
	pthread_mutex_lock(&p->mu);
	if (p->state == AUDIOD_PLAYING) {
		p->state = AUDIOD_PAUSED;
		emit_state(p);
		pthread_cond_broadcast(&p->out_cv);
	}
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

int player_capture(struct player *p, struct audiod_capture *c) {
	int err = 0;

	if (!p->cfg.out->capture_start)
		return -ENOTSUP;
	pthread_mutex_lock(&p->mu);
	if (p->cap_wanted || p->cap_on) {
		err = -EBUSY;
	} else {
		audiod_capture_ref(c);
		p->cap_wanted = c;
		pthread_cond_signal(&p->out_cv);
	}
	pthread_mutex_unlock(&p->mu);
	return err;
}

#define CAPTURE_OFF_MS 500 /* a block's read, up to 100 ms, and the DSP's stop */

void player_capture_stop(struct player *p, struct audiod_capture *c) {
	pthread_mutex_lock(&p->mu);
	if (p->cap_wanted == c) {
		if (p->cap_on != c)
			audiod_capture_end(c, 0);
		audiod_capture_unref(c);
		p->cap_wanted = NULL;
		pthread_cond_signal(&p->out_cv);
	}
	/* What follows the stop, a call's ring first of all, needs the audio path. */
	for (int waited = 0; (p->cap_on == c || p->cap_switching == c) && waited < CAPTURE_OFF_MS;
	        waited += 10)
		timed_wait(&p->busy_cv, &p->mu, 10);
	pthread_mutex_unlock(&p->mu);
}

#define CAPTURE_SAVE_MS 1500

void player_capture_off(struct player *p) {
	pthread_mutex_lock(&p->mu);
	struct audiod_capture *c = p->cap_wanted ? p->cap_wanted : p->cap_on;
	if (c)
		audiod_capture_ref(c);
	pthread_mutex_unlock(&p->mu);
	if (!c)
		return;
	audiod_capture_end(c, -ESHUTDOWN);
	player_capture_stop(p, c);
	const uint64_t start = mono_ms();
	while (!audiod_capture_alone(c) && mono_ms() - start < CAPTURE_SAVE_MS)
		nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
	printf("audiod: recording ended at the switch-off, %s after %u ms\n",
	        audiod_capture_alone(c) ? "closed" : "still open", (unsigned int)(mono_ms() - start));
	fflush(stdout);
	audiod_capture_unref(c);
}

bool player_capturing(struct player *p) {
	pthread_mutex_lock(&p->mu);
	bool on = p->cap_wanted || p->cap_on || p->cap_switching;
	pthread_mutex_unlock(&p->mu);
	return on;
}

void player_voice(struct player *p, bool active, unsigned int output, bool muted) {
	pthread_mutex_lock(&p->mu);
	p->voice.output = output;
	p->voice.muted = muted;
	if (active) {
		p->beep_req = -1;
		p->tone_pending = p->tone_pending && p->tone_req.call;
		if (p->cap_wanted && p->cap_wanted != p->cap_on) {
			audiod_capture_end(p->cap_wanted, -EINTR);
			audiod_capture_unref(p->cap_wanted);
			p->cap_wanted = NULL;
		}
	}
	p->voice_wanted = active && p->cfg.out->voice;
	pthread_cond_signal(&p->out_cv);
	pthread_mutex_unlock(&p->mu);
}

static unsigned int call_levels(const struct player *p) {
	return p->cfg.out->call_levels ? p->cfg.out->call_levels : AUDIOD_CALL_VOLUME_MAX;
}

int player_set_call_volume(struct player *p, unsigned int level) {
	if (level < 1 || level > call_levels(p))
		return -ERANGE;
	pthread_mutex_lock(&p->mu);
	p->call_level = level;
	pthread_cond_broadcast(&p->out_cv);
	emit_state(p);
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

int player_stop(struct player *p) {
	struct track *old[2];

	pthread_mutex_lock(&p->mu);
	detach_all(p, old);
	midi_close_locked(p);
	bool changed = p->state != AUDIOD_STOPPED || p->pi.id;

	p->state = AUDIOD_STOPPED;
	memset(&p->pi, 0, sizeof(p->pi));
	p->pos_ms = 0;
	p->pos_start = 0;
	p->pos_frame = p->rd;
	if (changed)
		emit_state(p);
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	close_detached(p, old);
	return 0;
}

/* Lock held, may drop it. */
static int seek_locked(struct player *p, uint32_t ms) {
	struct track *t;
	long r;

	if (p->midi) {
		midi_player_seek(p->midi, ms);
		p->midi_restart = true;
		p->at_end = false;
		if (p->state == AUDIOD_STOPPED)
			p->state = AUDIOD_PAUSED;
		pthread_cond_broadcast(&p->out_cv);
		emit_state(p);
		return 0;
	}
	if (p->cur && p->cur->feed)
		return -ENOTSUP; /* its writer seeks by opening another feed */
	wait_not_busy(p);
	t = p->cur;
	if (!t)
		return -ENOENT;
	bool rewound = t->id != p->pi.id;
	if (rewound) {
		if (!p->previous || p->previous->id != p->pi.id)
			return -EBUSY;
		if (!p->previous->info.seekable)
			return -ENOTSUP;
		if (!rewind_next(p))
			return -EBUSY; /* the next track starts now */
		t = p->cur;
	}
	if (!t->info.seekable)
		return -ENOTSUP;
	/* The track must not end while its decoder seeks. */
	bool eos = p->eos;
	p->eos = false;
	p->dec_busy = true;
	pthread_mutex_unlock(&p->mu);
	r = dec_seek(t->dec, ms);
	audiod_resampler_reset(&t->rs);
	pthread_mutex_lock(&p->mu);
	p->dec_busy = false;
	pthread_cond_broadcast(&p->busy_cv);
	if (r < 0) {
		p->eos = eos;
		if (rewound)
			advance(p);
		pthread_cond_signal(&p->dec_cv);
		return dec_errno(r);
	}
	struct mark m = {0};

	m.pi = p->pi;
	m.ms = (uint32_t)r;
	m.start = seek_frame(ms, m.ms, p->pi.out_rate);
	flush_ring(p);
	add_mark(p, &m);
	pass_marks(p);
	audiod_eq_reset(&p->eq);
	if (p->state == AUDIOD_STOPPED)
		p->state = AUDIOD_PAUSED;
	emit_state(p);
	return 0;
}

int player_seek(struct player *p, uint32_t ms) {
	pthread_mutex_lock(&p->mu);
	int err = seek_locked(p, ms);

	deliver(p);
	pthread_mutex_unlock(&p->mu);
	return err;
}

int player_set_volume(struct player *p, unsigned int level) {
	if (level > AUDIOD_VOLUME_MAX)
		return -ERANGE;
	pthread_mutex_lock(&p->mu);
	p->level = level;
	audiod_volume_map(p->cfg.step_db10[p->output], level, &p->vol);
	p->vol_dirty = true;
	pthread_cond_broadcast(&p->out_cv);
	emit_state(p);
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

int player_set_eq(struct player *p, unsigned int preset, const int8_t gains[AUDIOD_EQ_BANDS]) {
	if (preset >= AUDIOD_EQ_PRESETS)
		return -EINVAL;
	pthread_mutex_lock(&p->mu);
	p->eq_preset = preset;
	memcpy(p->eq_gains, preset == AUDIOD_EQ_CUSTOM && gains ? gains : audiod_eq_presets[preset],
	        AUDIOD_EQ_BANDS);
	p->eq_dirty = true;
	emit_state(p);
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

int player_set_output(struct player *p, unsigned int output) {
	if (output > AUDIOD_OUT_HEADSET)
		return -EINVAL;
	pthread_mutex_lock(&p->mu);
	if (p->output != output) {
		p->output = output;
		audiod_volume_map(p->cfg.step_db10[output], p->level, &p->vol);
		pthread_cond_broadcast(&p->out_cv);
		emit_state(p);
	}
	deliver(p);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

int player_beep(struct player *p, unsigned int id) {
	if ((id & 0xFF) >= AUDIOD_BEEPS || id >> 8 > AUDIOD_BEEP_LEVELS)
		return -EINVAL;
	pthread_mutex_lock(&p->mu);
	p->beep_req = (int)id;
	pthread_cond_broadcast(&p->out_cv);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

int player_ring_tone(struct player *p, unsigned int tone) {
	if (tone >= AUDIOD_RINGS)
		return -EINVAL;
	pthread_mutex_lock(&p->mu);
	p->beep_req = AUDIOD_BEEP_RING((int)tone);
	pthread_cond_broadcast(&p->out_cv);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

void player_beep_stop(struct player *p) {
	pthread_mutex_lock(&p->mu);
	p->beep_req = -1;
	p->beep_off = true;
	pthread_cond_broadcast(&p->out_cv);
	pthread_mutex_unlock(&p->mu);
}

int player_tone(struct player *p, uint32_t tone) {
	if (AUDIOD_TONE_FREQ(tone) == 0 || AUDIOD_TONE_MS(tone) == 0 ||
	    AUDIOD_TONE_LEVEL(tone) > AUDIOD_BEEP_LEVELS || tone & BEEP_REQ_TONE)
		return -EINVAL;
	pthread_mutex_lock(&p->mu);
	p->beep_req = (int)(tone | BEEP_REQ_TONE);
	pthread_cond_broadcast(&p->out_cv);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

static int tone_request(struct player *p, const struct player_tone *t) {
	if (!p->cfg.out->tone)
		return -ENOSYS;
	pthread_mutex_lock(&p->mu);
	if (!t->call && (t->words || t->number) && tone_blocked(p)) {
		pthread_mutex_unlock(&p->mu);
		return -EBUSY;
	}
	p->tone_req = *t;
	p->tone_pending = true;
	pthread_cond_broadcast(&p->out_cv);
	pthread_mutex_unlock(&p->mu);
	return 0;
}

int player_srt(struct player *p, uint32_t value) {
	if (value & ~(0xFFFFu | 0x3u << 16))
		return -EINVAL;
	pthread_mutex_lock(&p->mu);
	const struct player_tone t = {.number = (uint16_t)value,
	        .target = value >> 16 ? (uint8_t)(value >> 16) : SRT_TARGET_RINGER,
	        .output = (uint8_t)p->output,
	        .step = (uint8_t)p->vol.step};
	pthread_mutex_unlock(&p->mu);
	return tone_request(p, &t);
}

int player_call_tone(struct player *p, const struct player_tone *tone) {
	static const struct player_tone none = {.call = true};

	return tone_request(p, tone ? tone : &none);
}

static void status_locked(struct player *p, struct audiod_status *st) {
	memset(st, 0, sizeof(*st));
	st->state = p->state;
	st->output = (uint8_t)p->output;
	st->volume = (uint8_t)p->level;
	st->call_volume = (uint8_t)p->call_level;
	st->call_levels = (uint8_t)call_levels(p);
	st->eq = (uint8_t)p->eq_preset;
	st->format = p->pi.format;
	st->channels = p->pi.channels;
	/* A next track the decoder has already moved to is still next until the output gets there. */
	st->has_next = p->next != NULL;
	for (unsigned int i = 0; i < p->n_marks; i++)
		if (p->marks[i].announce)
			st->has_next = true;
	st->position_ms = p->at_end ? p->pi.duration_ms : position_ms(p);
	st->duration_ms = p->pi.duration_ms;
	st->track = p->pi.id;
	st->sample_rate = p->pi.sample_rate;
	st->out_rate = p->pi.out_rate;
	st->underruns = p->st.underruns;
	st->stock_tones = p->stock_tones;
	if (p->run_direct)
		st->flags |= AUDIOD_FLAG_DIRECT;
}

void player_status(struct player *p, struct audiod_status *st) {
	pthread_mutex_lock(&p->mu);
	status_locked(p, st);
	pthread_mutex_unlock(&p->mu);
}

void player_path(struct player *p, char *buf, size_t cap) {
	pthread_mutex_lock(&p->mu);
	const struct track *t = NULL;

	for (unsigned int i = 0; i < 2; i++)
		if (p->tracks[i].used && p->tracks[i].id == p->pi.id && p->pi.id)
			t = &p->tracks[i];
	snprintf(buf, cap, "%s", t ? t->path : p->midi ? p->midi_path : "");
	pthread_mutex_unlock(&p->mu);
}

void player_get_stats(struct player *p, struct player_stats *st) {
	pthread_mutex_lock(&p->mu);
	*st = p->st;
	pthread_mutex_unlock(&p->mu);
	acache_get_stats(p->cache, &st->cache);
	if (st->ring_min_ms == UINT32_MAX)
		st->ring_min_ms = 0;
}

void player_reset_stats(struct player *p) {
	pthread_mutex_lock(&p->mu);
	memset(&p->st, 0, sizeof(p->st));
	p->st.ring_min_ms = UINT32_MAX;
	pthread_mutex_unlock(&p->mu);
}

void player_set_read_hook(struct player *p, acache_hook hook, void *arg) {
	acache_set_hook(p->cache, hook, arg);
}

int player_wait_idle(struct player *p, int timeout_ms) {
	int waited = 0, err = 0;

	pthread_mutex_lock(&p->mu);
	while ((p->state == AUDIOD_PLAYING || p->running || p->midi_on || p->beep_req >= 0 ||
	        audiod_beep_active(&p->beep))) {
		if (timeout_ms >= 0 && waited >= timeout_ms) {
			err = -ETIMEDOUT;
			break;
		}
		timed_wait(&p->busy_cv, &p->mu, 10);
		waited += 10;
	}
	pthread_mutex_unlock(&p->mu);
	return err;
}
