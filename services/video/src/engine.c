/* SPDX-License-Identifier: MIT */
/*
 * The video engine (video/video.h, doc/video.md). One thread demuxes with libavformat, keeps
 * audiod's feed filled ahead, decodes the video and shows each frame when the clock reaches
 * it: audiod's position while the sound plays, the system clock otherwise. A frame decoded
 * too late is dropped; a decoder that falls behind skips non-reference frames, then its loop
 * filter, then everything up to the next key frame.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/pixdesc.h>
#include <libavutil/video_hint.h>

#include "audiod/audiod.h"
#include "audiod/feed.h"
#include "audiod/flac_dsp.h"
#include "bus/bus.h"
#include "tags/tags.h"
#include "video/video.h"

#include "memest.h"
#include "pcm.h"
#include "profile.h"

#ifndef FW89_VIDEO_CPU
#define FW89_VIDEO_CPU 0
#endif
#if FW89_VIDEO_CPU
#include <malloc.h>
#include <stdio.h>

#include <platform/cpu.h>
#include <platform/fastmem.h>
#include <platform/gfxstats.h>
#include <platform/logs.h>
#define VUY_PROTO() gfx_proto_on(GFX_P_YUV)
#else
#define GFX_NOW()                  0u
#define GFX_ADD(stage, t0, pixels) ((void)(t0))
#define VUY_PROTO()                false
#include <stdatomic.h>
/* The host's stand-in for platform/fastmem.h, so that the tests decode in lent memory too. */
static _Alignas(32) uint8_t host_fast[16384];
static atomic_flag host_fast_taken = ATOMIC_FLAG_INIT;

static void *fastmem_claim(size_t *size) {
	*size = sizeof(host_fast);
	if (atomic_flag_test_and_set(&host_fast_taken))
		return NULL;
	return memset(host_fast, 0, sizeof(host_fast));
}

static void fastmem_release(void *mem) {
	if (mem)
		atomic_flag_clear(&host_fast_taken);
}
#endif
#include "scale.h"

#include "ff.h"
#include "playtime.h"

#define IO_BUF        32768
#define IO_WINDOWS    4 /* the file read in windows of IO_BUF, the least recently used replaced */
#define Q_MAX_PKTS    1024
#define PEEK_PKTS     64 /* packets read at the open to find an H.264 SPS in the stream */
#define REFILL_PKTS   64 /* also counts discarded packets, which never fill a queue */
#define FEED_CAP      (128 * 1024)
#define FEED_TARGET   (32 * 1024) /* bytes kept queued in the feed (decoders read 8 KB ahead) */
#define STATUS_MS     200
#define PCM_AHEAD_MS  150 /* locally decoded audio kept ahead on fast video */
#define MSVIDEO1_AHEAD_MS 100 /* avoid large batches of interleaved packets at 25 fps */
#define PCM_UPSAMPLE_MS 300 /* retain the DSP filter's 200 ms reserve between packets */
#define DROP_MS       120 /* a frame this late is not shown ... */
#define SHOW_EVERY_MS 500 /* ... unless none was shown for this long */
#define SHOW_LATE_MS  250 /* and it is no later than this, */
#define SHOW_STALL_MS 100 /* or, if keys-only can't help, after this long however late */
#define CATCH_UP_MS   300 /* this late: on to a key frame due in the read-ahead */
#define CATCH_UP_AHEAD_MS 150
#define KEYS_ONLY_MS  1000 /* this late: key frames only, if they come often enough */
#define KEY_GAP_MS    2000
#define GIVE_UP_MS    2000 /* this late: a chain with no key in sight isn't worth decoding */
#define KEY_LOOKAHEAD  16 /* packets to search for a key frame when falling behind */
#define KEY_LEAD_MS   500 /* usual limit on how early to start decoding a key */
#define RESTART_MS    850 /* after abandoning an expensive H.264 prediction chain */
#define RESTART_PKTS   28 /* enough for the longer lead at 30 fps */
#define NONREF_MS      20 /* enable FFmpeg's non-reference discard */
#define ON_TIME_N     12 /* frames on time before the decoder skips less */
#define LONG_GAP_MS   1000 /* a picture due later than this: the position follows the clock */
#define RESERVE       (1536 * 1024) /* memory left free after the estimate */
#define MAX_PIXELS    (2048 * 2048)
#define CALL_MS       2000
#define PRIO_DEFAULT  90
#define STACK         (64 * 1024)
#define PREROLL_MS    5000 /* the longest search for the first picture after a start or seek */
#define NEW_FORMAT_N  3 /* sound packets in a row before a new format is believed */
/* A step in an MPEG stream's decoding times that is a join, not a gap: a stream's times never go
   back, and they are at most 0.7 s apart (ISO 13818-1, 2.7.4). */
#define JOIN_BACK_MS  1000
#define JOIN_AHEAD_MS 3000
#define CAL_N         8 /* frames that set the offset of streams without presentation times */

enum akind {
	A_NONE,
	A_AAC,
	A_FLAC,
	A_MP3,
	A_AMR,
	A_AMR_WB,
	A_PCM /* decoded here (pcm.c) and fed as WAV */
};

struct pktq {
	AVPacket **p;
	unsigned int head, n;
	size_t bytes;
};

struct buf {
	void *px; /* RGB565, or words 0x00YYUUVV when vuy */
	size_t cap;
	int w, h;
	bool vuy, full_range;
};

struct measurement {
	struct video_stats before, total;
	int64_t start, ms;
	uint32_t seq, final_seq, copied, vuy, rgb, segments;
	uint32_t late, very_late, audio_underruns;
	int64_t max_late, key_gap, decode_ms;
	bool running;
};

struct video {
	pthread_t th;
	pthread_mutex_t mu;
	pthread_cond_t cv;
	bool thread_ok;
	/* The open runs on the engine's thread: libavformat's probe opens decoders, which can
	   build tables on the stack, and must not run on the caller's. */
	char *path;
	bool opened;
	int open_err;

	/* With mu: commands, view, the shown frame, state, info and stats. */
	bool quit, want_play, seek_req;
	bool rung;        /* a ringtone paused the sound, and audiod goes on with it after that */
	bool rung_paused; /* but the user paused meanwhile */
	uint32_t seek_ms;
	int view_box_w, view_box_h, view_turns, view_w, view_h;
	unsigned int view_gen;
	struct buf ready;
	uint32_t seq;
	bool awaiting_ui; /* wake the producer when the UI borrows the pending picture */
	bool vuy_blocked; /* this open only fits RGB565 */
	bool want_vuy;    /* the consumer sends frames to the DIF as VUY (video_set_vuy) */
	struct {
		const uint16_t *mask;
		int x, y, w, h;
		uint32_t *kept; /* the pixels under it, put back after the transfer */
		size_t cap;
	} over; /* the UI thread's (video_over) */
	const void *lent; /* the ready frame's pixels while video_frame_direct sends them */
	enum video_state state;
	uint32_t pos_ms;
	struct video_info info;
	struct video_stats stats;
	struct measurement measure;
#if VIDEO_TIMING
	struct play_time pt;
#endif

	/* The engine thread's (and the opener's, before the thread starts). */
	struct video_config cfg;
	int fd;
	int64_t size;
	/* Where libavformat reads, and the windows of the file kept: a file whose sound is far
	   from its picture (an MP4 written without interleaving) is read in two places at once,
	   and each switch would otherwise read a whole buffer again. */
	int64_t io_pos;
	struct iowin {
		int64_t at;
		int len;
		uint32_t used;
		uint8_t *data;
	} win[IO_WINDOWS];
	uint32_t io_clock;
	uint32_t io_errors; /* failed reads, the first and every 64th logged */
	AVFormatContext *ic;
	AVIOContext *pb;
	int vs, as;
	/* The "ffmpeg-extra" package: asked for, why it isn't open, and that as video_sound_error(). */
	bool extra_tried;
	int extra_err, sound_err;
	AVCodecContext *vc, *ac;
	AVPacket *pkt;
	AVFrame *frame, *last;
	struct pktq vq, aq;
	size_t vq_max, aq_max; /* the read-ahead (memest.c): video while looking for sound */
	bool eof, read_failed, drained, video_done, playing;
	bool preroll;     /* after a seek: the first frame is shown at once, playing or not */
	int64_t start_us; /* the container's start time */
	struct buf back;
	unsigned int back_gen;
	unsigned int last_gen; /* the view the last frame was shown in */
	struct vscale_map map;
	struct vscale_blocks *changes; /* two alternating MS Video 1 change maps */
	uint8_t *neutral; /* gray's chroma line */
	int neutral_n;
	unsigned int history; /* consecutive native pictures, reset on discontinuities */
	int64_t floor_ms; /* after a start or seek: the first video packet's time; -1 unknown */
	bool sound_first; /* the sound started without one: its read-ahead filled up before it */
	int64_t last_show_t;
	uint32_t errors, pk_sent;
	bool info_decoded; /* the info has what the first decoded frame tells */
	/* 0 on time, 1 no non-reference frames, 2 and no loop filter, 3 key frames only */
	int lag, on_time;
	bool overloaded; /* sustained overload enables clock-based recovery until a seek */
	bool cpu_held;
	void *fast; /* the CPU's fast memory, which holds the decoder's own data */
	int64_t late_ms;           /* the last decoded frame's lateness */
	int64_t decode_t, decode_ms; /* start and smoothed cost per decoded picture */
	int64_t show_x4;             /* smoothed cost of show(), in quarters of a ms */
	int64_t drain_deadline; /* latest time to release a delayed H.264 key, or zero */
	bool key_pending; /* waiting for the first output after a jump */
	int64_t key_ms, key_gap; /* the last key frame read, the gap before it (-1 unknown) */
	/* Streams without presentation times (AVI): the decoder's guess trails by its reorder
	   delay. The first frames after a start or seek take the packets' times in order, which
	   gives the offset for the rest. */
	int64_t cal_ms[CAL_N];
	int cal_in, cal_out;
	bool cal_done;
	/* The first packet had no presentation time. AVI gives MPEG-4 B-frames their DTS as
	   one (cal_mixed), so time every picture by the offset, or they would interleave with
	   the others a reorder delay apart. Their first pair is the one that holds: later
	   ones grow with skipped B-frames or shrink after the gap of packed B-frames. */
	bool cal_all, cal_seen, cal_mixed;
	int64_t cal_off;
	/* MPEG transport and program streams joined from several recordings: their times start
	   again or jump. The later part goes on where the earlier one ended (join_times). */
	struct {
		bool on;
		int64_t shift, from; /* added to the file's times, from this media time on */
		struct join_stream {
			bool seen;
			int64_t shift, end; /* the shift until its own step; the last packet's end */
		} s[2]; /* picture, sound */
	} join;

	struct {
		enum akind kind;
		struct vpcm *dec; /* A_PCM */
		uint64_t pcm_frames; /* frames generated since the last start or seek */
		bool have_start;  /* start_ms is the first sound's time */
		int64_t start_ms;
		uint8_t adts[7];
		uint8_t startup_packets; /* complete FLAC, AMR or AAC packets, capped at three */
		struct audiod_feed *feed;
		bool started, failed, done;
		bool lost; /* failed because audiod is someone else's: Play tries again */
		bool changing; /* the feed plays out, then a new one takes the packets' new format */
		uint32_t format, new_format; /* sound_format() of the feed, and of packets that differ */
		uint8_t new_n;
		uint32_t track;
		uint32_t underruns; /* audiod's cumulative count at the previous status poll */
		int64_t offset_ms; /* media ms = audiod's position + this (a start before 0) */
		uint32_t rate;
		uint8_t ch;
		uint8_t *pend; /* PCM emitted by the current packet */
		size_t pend_len, pend_cap, pend_at;
	} a;

	/* The clock, media ms: the sound's (smoothed) or the system's. */
	bool aclk_valid, sclk_valid;
	int64_t aclk_ms, aclk_t, sclk_ms, sclk_t, last_status_t;
};

static int64_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Playback time is monotonic, independent of media PTS and the audio clock.
 * Snapshot the existing counters at segment boundaries. No timing, division
 * or serial output on the frame path. All accesses are under mu. */
static void measure_start(struct video *v) {
	if (v->quit || v->measure.running || v->cfg.every_frame || v->video_done)
		return;
	v->measure.before = v->stats;
	v->measure.start = now_ms();
	v->measure.seq = v->seq; /* exclude the paused preview or seek preroll */
	v->measure.running = true;
#if VIDEO_TIMING
	if (v->vc->codec_id == AV_CODEC_ID_H263 || v->vc->codec_id == AV_CODEC_ID_H263P) {
		if (!v->measure.segments)
			memset(&v->pt, 0, sizeof(v->pt));
		v->pt.active = true;
		v->pt.have_ui = false;
		v->pt.lag_start = play_now();
	}
#endif
	v->measure.segments++;
}

static void measure_stop(struct video *v) {
	struct measurement *m = &v->measure;
	if (!m->running)
		return;
#if VIDEO_TIMING
	if (v->pt.active) {
		play_lag(&v->pt, v->lag);
		v->pt.active = false;
	}
#endif
	m->running = false;
	m->final_seq = v->seq; /* the UI may still take this picture during an audio tail */
	m->ms += now_ms() - m->start;
	m->total.decoded += v->stats.decoded - m->before.decoded;
	m->total.shown += v->stats.shown - m->before.shown;
	m->total.dropped += v->stats.dropped - m->before.dropped;
	m->total.skipped += v->stats.skipped - m->before.skipped;
}

/* Count each published picture once. A redraw may copy a picture already
 * sent directly. A synchronous direct call counts only after it succeeds. */
static void measure_frame(struct video *v, uint32_t seq, bool direct, bool vuy) {
	struct measurement *m = &v->measure;
	if (!m->segments || (!m->running && seq != m->final_seq) || m->seq == seq)
		return;
	m->seq = seq;
#if VIDEO_TIMING
	if (v->pt.active) {
		uint32_t now = play_now();
		if (v->pt.have_ui)
			play_add(&v->pt, PT_UI_GAP, now - v->pt.last_ui);
		v->pt.have_ui = true;
		v->pt.last_ui = now;
	}
#endif
	if (!direct)
		m->copied++;
	else if (vuy)
		m->vuy++;
	else
		m->rgb++;
}

/* Sample the existing clock decision, before any wait or conversion.
 * Keep the last known key spacing across short segments without a key. */
static void measure_timing(struct video *v, int64_t late) {
	struct measurement *m = &v->measure;
	if (!m->running)
		return;
	if (late > DROP_MS)
		m->late++;
	if (late > SHOW_LATE_MS)
		m->very_late++;
	if (late > m->max_late)
		m->max_late = late;
	if (v->key_gap > 0)
		m->key_gap = v->key_gap;
	m->decode_ms = v->decode_ms;
}

static unsigned rate100(uint32_t frames, int64_t ms) {
	return ms > 0 ? (unsigned)(((int64_t)frames * 100000 + ms / 2) / ms) : 0;
}

#ifdef FW89_DIAGNOSTICS
static pthread_mutex_t bench_lock = PTHREAD_MUTEX_INITIALIZER;
static struct video_bench bench;

void video_bench_read(struct video_bench *out) {
	pthread_mutex_lock(&bench_lock);
	*out = bench;
	pthread_mutex_unlock(&bench_lock);
}
#endif

/* The UI polls state after taking the latest picture. Report then, or at
 * close/replay if there was no poll. Do not print a path or media metadata. */
static void measure_finish(struct video *v) {
	struct measurement *m = &v->measure;
	if (!m->segments)
		return;
	measure_stop(v);
	unsigned direct = m->vuy + m->rgb, ui = direct + m->copied;
	unsigned shown_fps = rate100(m->total.shown, m->ms), ui_fps = rate100(ui, m->ms);
	unsigned direct_fps = rate100(direct, m->ms), fps = v->info.fps_x100;
	const char *end = v->state == VIDEO_ENDED ? "end" : v->state == VIDEO_FAILED ? "error" : "stop";
#ifdef FW89_DIAGNOSTICS
	pthread_mutex_lock(&bench_lock);
	bench = (struct video_bench){.seq = bench.seq + 1, .ms = m->ms,
			.decoded = m->total.decoded, .shown = m->total.shown, .ui = ui,
			.dropped = m->total.dropped, .skipped = m->total.skipped,
			.late = m->late, .max_late_ms = m->max_late,
			.ended = v->state == VIDEO_ENDED, .sound = v->info.sound};
	pthread_mutex_unlock(&bench_lock);
#endif
#if VIDEO_TIMING
	if (v->vc->codec_id == AV_CODEC_ID_H263 || v->vc->codec_id == AV_CODEC_ID_H263P)
		play_report(&v->pt);
#endif
	printf("video timing: screen=%dx%d audio=%s hz=%u channels=%u key_ms=%lld "
	       "decode_ms=%lld late=%u very_late=%u max_late_ms=%lld audio_underruns=%u\n",
	        v->cfg.screen_w, v->cfg.screen_h, v->info.audio[0] ? v->info.audio : "none",
	        (unsigned)v->info.audio_rate, (unsigned)v->info.audio_channels,
	        (long long)m->key_gap, (long long)m->decode_ms, (unsigned)m->late,
	        (unsigned)m->very_late, (long long)m->max_late, (unsigned)m->audio_underruns);
	printf("video summary: %s %s %dx%d@%u.%02u ms=%lld segments=%u decoded=%u shown=%u "
	       "dropped=%u skipped=%u ui=%u copied=%u direct=%u vuy=%u rgb=%u "
	       "shown_fps=%u.%02u ui_fps=%u.%02u direct_fps=%u.%02u\n",
	        end, v->info.video, v->info.w, v->info.h, fps / 100, fps % 100, (long long)m->ms,
	        (unsigned)m->segments, (unsigned)m->total.decoded, (unsigned)m->total.shown,
	        (unsigned)m->total.dropped, (unsigned)m->total.skipped,
	        ui, (unsigned)m->copied, direct, (unsigned)m->vuy, (unsigned)m->rgb,
	        shown_fps / 100, shown_fps % 100,
	        ui_fps / 100, ui_fps % 100, direct_fps / 100, direct_fps % 100);
	*m = (struct measurement){0};
}

static const char *video_codec_name(enum AVCodecID id) {
	switch (id) {
		case AV_CODEC_ID_H264:
			return "H.264";
		case AV_CODEC_ID_HEVC:
			return "H.265";
		case AV_CODEC_ID_MPEG1VIDEO:
			return "MPEG-1";
		case AV_CODEC_ID_MPEG2VIDEO:
			return "MPEG-2";
		case AV_CODEC_ID_THEORA:
			return "Theora";
		case AV_CODEC_ID_MPEG4:
			return "MPEG-4";
		case AV_CODEC_ID_H263:
		case AV_CODEC_ID_H263P:
			return "H.263";
		case AV_CODEC_ID_FLV1:
			return "Sorenson";
		case AV_CODEC_ID_MSMPEG4V1:
		case AV_CODEC_ID_MSMPEG4V2:
			return "MS MPEG-4";
		case AV_CODEC_ID_MSMPEG4V3:
			return "DivX 3";
		case AV_CODEC_ID_MJPEG:
			return "MJPEG";
		case AV_CODEC_ID_MSVIDEO1:
			return "MS Video 1";
		case AV_CODEC_ID_VP8:
			return "VP8";
		case AV_CODEC_ID_VP6:
		case AV_CODEC_ID_VP6F:
		case AV_CODEC_ID_VP6A:
			return "VP6";
		default:
			return "?";
	}
}

static const char *audio_codec_name(enum AVCodecID id) {
	switch (id) {
		case AV_CODEC_ID_AAC:
			return "AAC";
		case AV_CODEC_ID_MP3:
			return "MP3";
		case AV_CODEC_ID_MP2:
			return "MP2";
		case AV_CODEC_ID_AMR_NB:
			return "AMR-NB";
		case AV_CODEC_ID_AMR_WB:
			return "AMR-WB";
		case AV_CODEC_ID_VORBIS:
			return "Vorbis";
		case AV_CODEC_ID_OPUS:
			return "Opus";
		case AV_CODEC_ID_AC3:
			return "AC-3";
		case AV_CODEC_ID_EAC3:
			return "E-AC-3";
		case AV_CODEC_ID_FLAC:
			return "FLAC";
		case AV_CODEC_ID_DTS:
			return "DTS";
		case AV_CODEC_ID_TRUEHD:
			return "TrueHD";
		case AV_CODEC_ID_ALAC:
			return "ALAC";
		case AV_CODEC_ID_WMAV2:
			return "WMA";
		case AV_CODEC_ID_PCM_DVD:
		case AV_CODEC_ID_PCM_BLURAY:
		case AV_CODEC_ID_PCM_S16LE:
		case AV_CODEC_ID_PCM_S16BE:
		case AV_CODEC_ID_PCM_U8:
		case AV_CODEC_ID_PCM_S8:
		case AV_CODEC_ID_PCM_S24LE:
		case AV_CODEC_ID_PCM_S24BE:
		case AV_CODEC_ID_PCM_S32LE:
		case AV_CODEC_ID_PCM_S32BE:
		case AV_CODEC_ID_PCM_F32LE:
		case AV_CODEC_ID_PCM_F32BE:
		case AV_CODEC_ID_PCM_S16LE_PLANAR:
		case AV_CODEC_ID_PCM_ALAW:
		case AV_CODEC_ID_PCM_MULAW:
			return "PCM";
		case AV_CODEC_ID_ADPCM_IMA_WAV:
		case AV_CODEC_ID_ADPCM_MS:
		case AV_CODEC_ID_ADPCM_IMA_QT:
		case AV_CODEC_ID_ADPCM_SWF:
			return "ADPCM";
		default:
			return "other";
	}
}

static void container_name(struct video *v, const char *path, char *out, size_t cap) {
	const char *f = v->ic->iformat->name, *name = "MP4";
	const char *dot = strrchr(path, '.');

	if (strncmp(f, "avi", 3) == 0)
		name = "AVI";
	else if (strncmp(f, "flv", 3) == 0)
		name = "FLV";
	else if (strncmp(f, "matroska", 8) == 0)
		name = dot && strcasecmp(dot, ".webm") == 0 ? "WebM" : "MKV";
	else if (strcmp(f, "mpegts") == 0)
		name = "TS";
	else if (strcmp(f, "mpeg") == 0)
		name = dot && strcasecmp(dot, ".vob") == 0 ? "VOB" : "MPEG";
	else if (strcmp(f, "ogg") == 0)
		name = "Ogg";
	else {
		const AVDictionaryEntry *e = av_dict_get(v->ic->metadata, "major_brand", NULL, 0);
		if (e && strncmp(e->value, "3g", 2) == 0)
			name = "3GP";
		else if (e && strncmp(e->value, "qt", 2) == 0)
			name = "MOV";
	}
	strncpy(out, name, cap - 1);
	out[cap - 1] = 0;
}

/* The picture's profile, level and format, each where known: from the container, then from
   the decoder once it has read its headers, which is surer. */
static void info_picture(struct video_info *in, enum AVCodecID id, int profile, int level,
        int format) {
	char s[sizeof(in->profile)];

	vprof_video(id, profile, s, sizeof(s));
	if (s[0])
		memcpy(in->profile, s, sizeof(in->profile));
	vprof_level(id, profile, level, s, sizeof(in->level));
	if (s[0])
		memcpy(in->level, s, sizeof(in->level));
	const char *f = format >= 0 ? av_get_pix_fmt_name((enum AVPixelFormat)format) : NULL;
	if (f)
		snprintf(in->pix_fmt, sizeof(in->pix_fmt), "%s", f);
}

/* --- Packet queues -------------------------------------------------------------------------- */

static bool q_init(struct pktq *q) {
	q->p = calloc(Q_MAX_PKTS, sizeof(*q->p));
	return q->p != NULL;
}

static bool q_push(struct pktq *q, AVPacket *src) {
	if (q->n == Q_MAX_PKTS)
		return false;
	AVPacket *p = av_packet_alloc();
	if (!p)
		return false;
	av_packet_move_ref(p, src);
	q->p[(q->head + q->n++) % Q_MAX_PKTS] = p;
	q->bytes += (size_t)p->size + VMEM_PKT_COST;
	return true;
}

static AVPacket *q_pop(struct pktq *q) {
	if (!q->n)
		return NULL;
	AVPacket *p = q->p[q->head];
	q->head = (q->head + 1) % Q_MAX_PKTS;
	q->n--;
	q->bytes -= (size_t)p->size + VMEM_PKT_COST;
	return p;
}

static void q_clear(struct pktq *q) {
	AVPacket *p;

	while ((p = q_pop(q)))
		av_packet_free(&p);
	q->head = 0;
}

/* --- Time ----------------------------------------------------------------------------------- */

static int64_t ts_ms(struct video *v, int si, int64_t ts) {
	if (ts == AV_NOPTS_VALUE)
		return -1;
	AVRational tb = v->ic->streams[si]->time_base;
	int64_t ms = av_rescale_q(ts, tb, (AVRational){1, 1000});
	return ms - v->start_us / 1000;
}

static int64_t clock_now(struct video *v) {
	int64_t t = now_ms();

	if (v->a.started && !v->a.failed && !v->a.done && v->aclk_valid)
		return v->aclk_ms + (v->playing ? t - v->aclk_t : 0);
	if (v->sclk_valid)
		return v->sclk_ms + (v->playing ? t - v->sclk_t : 0);
	return -1;
}

static void clock_set_system(struct video *v, int64_t ms) {
	v->sclk_ms = ms;
	v->sclk_t = now_ms();
	v->sclk_valid = true;
}

/* The system's clock goes on from where the sound's is. */
static void clock_to_system(struct video *v) {
	int64_t ms = clock_now(v);

	if (ms >= 0)
		clock_set_system(v, ms);
}

/* --- Sound ---------------------------------------------------------------------------------- */

static int audiod_call(struct video *v, uint16_t type, const struct audiod_msg *m, size_t len,
        struct audiod_status *st) {
	if (!v->cfg.bus)
		return -ENOSYS;
	PLAY_BEGIN(v, start);
	int ret = audiod_client_call(v->cfg.bus, type, m, len, st, CALL_MS);
	PLAY_END(v, PT_AUDIO, start);
	return ret;
}

static const uint32_t adts_rates[] = {
        96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};

/* The AudioSpecificConfig's object type, rate index and channels: false when ADTS can't carry
   it (audiod's AAC decoder reads ADTS, mono or stereo). */
static bool asc_fields(const uint8_t *asc, int len, unsigned *aot, unsigned *sfi, unsigned *ch) {
	if (len < 2)
		return false;
	*aot = asc[0] >> 3;
	*sfi = (asc[0] & 7) << 1 | asc[1] >> 7;
	*ch = (asc[1] >> 3) & 15;
	if (*aot == 5 || *aot == 29) /* explicit SBR: the core's object type follows; the decoder
	                                finds SBR in the stream itself */
		*aot = 2;
	return *sfi < sizeof(adts_rates) / sizeof(adts_rates[0]) && *aot >= 1 && *aot <= 4 &&
	       *ch >= 1 && *ch <= 2;
}

/* The ADTS header's fixed part from the AudioSpecificConfig. */
static bool adts_from_asc(struct video *v, const uint8_t *asc, int len) {
	unsigned aot, sfi, ch;

	if (!asc_fields(asc, len, &aot, &sfi, &ch))
		return false;
	v->a.adts[0] = 0xFF;
	v->a.adts[1] = 0xF1;
	v->a.adts[2] = (uint8_t)((aot - 1) << 6 | sfi << 2 | ch >> 2);
	v->a.adts[3] = (uint8_t)((ch & 3) << 6);
	v->a.adts[4] = 0;
	v->a.adts[5] = 0x1F;
	v->a.adts[6] = 0xFC;
	v->a.rate = adts_rates[sfi];
	v->a.ch = (uint8_t)ch;
	return true;
}

/* Native FLAC frames with raw STREAMINFO. The DSP currently costs more ARM
   time than FFmpeg during video playback. Allow explicit comparisons only
   within the registered backend's limits. */
static bool flac_feed(const AVCodecParameters *par) {
	const uint8_t *si = par->extradata;
	if (!dec_force_dsp_codecs() || !si || par->extradata_size != 34)
		return false;
	const struct dec_backend *backend = dec_backend_for(TAGS_FMT_FLAC);
	if (!backend || backend != dec_backend_named("flac-dsp"))
		return false;
	unsigned min = (unsigned)si[0] << 8 | si[1], max = (unsigned)si[2] << 8 | si[3];
	unsigned frame = (unsigned)si[7] << 16 | (unsigned)si[8] << 8 | si[9];
	int rate = si[10] << 12 | si[11] << 4 | si[12] >> 4;
	int channels = ((si[12] >> 1) & 7) + 1;
	unsigned bps = (((si[12] & 1) << 4) | si[13] >> 4) + 1;
	return min >= 16 && max >= min && max <= DEC_FLAC_DSP_MAX_BLOCK &&
	       frame <= DEC_FLAC_DSP_MAX_FRAME && rate > 0 && rate == par->sample_rate &&
	       channels <= 2 && channels == par->ch_layout.nb_channels &&
	       bps >= 4 && bps <= DEC_FLAC_DSP_MAX_BPS;
}

/* Formats audiod decodes directly from the feed. */
static enum akind feed_kind(const AVCodecParameters *par) {
	unsigned aot, sfi, ch;

	switch (par->codec_id) {
		case AV_CODEC_ID_AAC:
			if (par->extradata_size >= 2)
				return asc_fields(par->extradata, par->extradata_size, &aot, &sfi, &ch)
				               ? A_AAC
				               : A_NONE;
			/* Without a config the packets carry ADTS themselves. */
			return par->ch_layout.nb_channels <= 2 ? A_AAC : A_NONE;
		case AV_CODEC_ID_MP3:
			return A_MP3;
		case AV_CODEC_ID_FLAC:
			return flac_feed(par) ? A_FLAC : A_NONE;
		case AV_CODEC_ID_AMR_NB:
			return A_AMR;
		case AV_CODEC_ID_AMR_WB:
			return A_AMR_WB;
		default:
			return A_NONE;
	}
}

/* The codecs of the "ffmpeg-extra" package (third_party/ffmpeg/package/extra.c). */
static bool extra_codec(enum AVCodecID id) {
	return id == AV_CODEC_ID_HEVC || id == AV_CODEC_ID_THEORA || id == AV_CODEC_ID_VP3 ||
	       id == AV_CODEC_ID_VP6 || id == AV_CODEC_ID_VP6F || id == AV_CODEC_ID_VP6A ||
	       id == AV_CODEC_ID_AC3;
}

/* EXTRA: with that package, whether it is open or not; so in the next two functions too. */
static bool sound_playable(const AVCodecParameters *par, bool extra) {
	return feed_kind(par) != A_NONE || vpcm_supported(par->codec_id) ||
	       (extra && extra_codec(par->codec_id));
}

/* The sound track: one that plays rather than one that doesn't, stereo or mono rather than
   more channels (mixed down otherwise), the container's default, the first. -1 for none. */
static int rank_audio(struct video *v, bool extra, bool vorbis) {
	int best = -1, best_score = -1;

	for (unsigned int i = 0; i < v->ic->nb_streams; i++) {
		const AVStream *st = v->ic->streams[i];
		const AVCodecParameters *par = st->codecpar;
		if (par->codec_type != AVMEDIA_TYPE_AUDIO)
			continue;
		bool playable = par->codec_id == AV_CODEC_ID_VORBIS ? vorbis : sound_playable(par, extra);
		int score = (playable ? 8 : 0) + (par->ch_layout.nb_channels <= 2 ? 4 : 0) +
		            (st->disposition & AV_DISPOSITION_DEFAULT ? 2 : 0) +
		            (par->sample_rate > 0 ? 1 : 0);
		if (score > best_score) {
			best = (int)i;
			best_score = score;
		}
	}
	return best;
}

/* Load Vorbis only if it wins. A missing or old codecs package may leave another
   playable track, including one from ffmpeg-extra. */
static int pick_audio(struct video *v, bool extra) {
	int best = rank_audio(v, extra, true);
	if (best >= 0 && v->ic->streams[best]->codecpar->codec_id == AV_CODEC_ID_VORBIS &&
	        !vpcm_supported(AV_CODEC_ID_VORBIS))
		return rank_audio(v, extra, false);
	return best;
}

/* The picture: a stream FFmpeg decodes, not a cover (an attached picture), the container's
   default, the first. Negative: -ENOTSUP when there is video but none is decoded, -EINVAL when
   there is none. */
/* More than 8 bits a sample: the H.264 and HEVC decoders are built for 8 (third_party/ffmpeg
   patches 0001 and 0005). HEVC's hvcC says so (bitDepthLumaMinus8) before any decoding. */
static bool deep(const AVCodecParameters *par) {
	const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(par->format);

	if (d && d->comp[0].depth > 8)
		return true;
	return par->codec_id == AV_CODEC_ID_HEVC && par->extradata_size >= 23 &&
	       par->extradata[0] == 1 && (par->extradata[17] & 7) != 0;
}

static int pick_video(struct video *v, bool extra) {
	int best = -EINVAL, best_score = -1;

	for (unsigned int i = 0; i < v->ic->nb_streams; i++) {
		const AVStream *st = v->ic->streams[i];
		const AVCodecParameters *par = st->codecpar;
		if (par->codec_type != AVMEDIA_TYPE_VIDEO ||
		        (st->disposition & AV_DISPOSITION_ATTACHED_PIC))
			continue;
		if (!(avcodec_find_decoder(par->codec_id) || (extra && extra_codec(par->codec_id))) ||
		        deep(par) ||
		        (par->codec_id == AV_CODEC_ID_MSVIDEO1 && par->bits_per_coded_sample == 8)) {
			if (best_score < 0)
				best = -ENOTSUP;
			continue;
		}
		int score = (st->disposition & AV_DISPOSITION_DEFAULT ? 2 : 0) +
		            (par->width > 0 && par->height > 0 ? 1 : 0);
		if (score > best_score) {
			best = (int)i;
			best_score = score;
		}
	}
	return best;
}

/* Sets up the sound: which feed format, or none. */
static void audio_setup(struct video *v) {
	if (v->as < 0 || !v->cfg.bus)
		return;
	AVCodecParameters *par = v->ic->streams[v->as]->codecpar;

	v->a.rate = (uint32_t)par->sample_rate;
	v->a.ch = (uint8_t)par->ch_layout.nb_channels;
	v->a.kind = feed_kind(par);
	switch (v->a.kind) {
		case A_AAC:
			if (par->extradata_size >= 2)
				adts_from_asc(v, par->extradata, par->extradata_size);
			break;
		case A_AMR:
			v->a.rate = 8000;
			v->a.ch = 1;
			break;
		case A_AMR_WB:
			v->a.rate = 16000;
			v->a.ch = 1;
			break;
		case A_NONE:
			v->a.dec = vpcm_open(par);
			if (v->a.dec) {
				v->a.kind = A_PCM;
				v->a.rate = vpcm_rate(v->a.dec);
				v->a.ch = (uint8_t)vpcm_channels(v->a.dec);
			}
			break;
		default:
			break;
	}
}

static bool pend_reserve(struct video *v, size_t more) {
	if (v->a.pend_len + more <= v->a.pend_cap)
		return true;
	size_t cap = v->a.pend_len + more + 4096;
	uint8_t *p = realloc(v->a.pend, cap);
	if (!p)
		return false;
	v->a.pend = p;
	v->a.pend_cap = cap;
	return true;
}

/* Headers for feeds that need them. */
static size_t audio_preamble(struct video *v, uint8_t h[44]) {
	if (v->a.kind == A_AMR) {
		memcpy(h, "#!AMR\n", 6);
		return 6;
	}
	if (v->a.kind == A_AMR_WB) {
		memcpy(h, "#!AMR-WB\n", 9);
		return 9;
	}
	if (v->a.kind == A_FLAC) {
		/* Only STREAMINFO, with unknown sample count and MD5 after a seek or trim. */
		memcpy(h, "fLaC\x80\x00\x00\x22", 8);
		memcpy(h + 8, v->ic->streams[v->as]->codecpar->extradata, 34);
		h[8 + 13] &= 0xf0;
		memset(h + 8 + 14, 0, 20);
		return 42;
	}
	if (v->a.kind != A_PCM)
		return 0;
	audiod_feed_pcm_header(h, v->a.rate, v->a.ch);
	return 44;
}

static uint8_t feed_format(enum akind k) {
	switch (k) {
		case A_AAC:
			return TAGS_FMT_AAC;
		case A_MP3:
			return TAGS_FMT_MP3;
		case A_FLAC:
			return TAGS_FMT_FLAC;
		case A_AMR:
			return TAGS_FMT_AMR;
		case A_AMR_WB:
			return TAGS_FMT_AMR_WB;
		default:
			return TAGS_FMT_WAV;
	}
}

/* The sound ends here. The picture goes on by the system's clock from AT, media ms; -1 when no
   clock ran yet. */
static void audio_fail(struct video *v, int64_t at) {
	if (at >= 0)
		clock_set_system(v, at);
	v->a.failed = true;
	pthread_mutex_lock(&v->mu);
	v->info.sound = false;
	pthread_mutex_unlock(&v->mu);
}

/* The feed, once the first sound is ready: its format and start, the preamble written. */
static bool feed_open(struct video *v) {
	struct audiod_feed_info fi = {
	        .format = feed_format(v->a.kind), .channels = v->a.ch, .sample_rate = v->a.rate};
	uint8_t h[44];
	size_t hl = audio_preamble(v, h);

	v->a.feed = audiod_feed_create(FEED_CAP, &fi);
	if (!v->a.feed || (hl && audiod_feed_put(v->a.feed, h, hl, NULL, 0) < 0)) {
		audio_fail(v, clock_now(v));
		return false;
	}
	v->aclk_ms = v->a.start_ms;
	v->aclk_valid = false;
	return true;
}

/* A packet or block of another FORMAT than the feed's: true once so many came in a row that the
   stream has changed. Fewer are damage. */
static bool new_format(struct video *v, uint32_t format) {
	v->a.new_n = format == v->a.new_format ? v->a.new_n + 1 : 1;
	v->a.new_format = format;
	return v->a.new_n >= NEW_FORMAT_N;
}

/* Write each decoded block while its samples are still available. Stage
   only what did not fit, keeping later blocks from that packet in order. */
static void pcm_block(void *ctx, const int16_t *pcm, int frames, uint32_t rate, int64_t pts) {
	struct video *v = ctx;
	int channels = vpcm_channels(v->a.dec);

	if (v->a.failed || v->a.changing)
		return;
	if (!v->a.have_start) {
		v->a.ch = (uint8_t)channels;
		int64_t ms = ts_ms(v, v->as, pts);
		v->a.start_ms = ms >= 0 ? ms : v->floor_ms;
		v->a.rate = rate;
		v->a.have_start = true;
	}
	/* The WAV header already describes the feed. Never read a mono block as stereo. */
	if (rate != v->a.rate || channels != v->a.ch) {
		v->a.changing = new_format(v, rate << 8 | (uint32_t)channels);
		return;
	}
	v->a.new_n = 0;
	if (!v->a.feed && !feed_open(v))
		return;
	size_t bytes = (size_t)frames * channels * 2;
	v->a.pcm_frames += frames;
	if (!v->a.pend_len && audiod_feed_put(v->a.feed, NULL, 0, pcm, bytes) != -EAGAIN)
		return;
	if (!pend_reserve(v, bytes))
		return;
	memcpy(v->a.pend + v->a.pend_len, pcm, bytes);
	v->a.pend_len += bytes;
}

/* What audiod's decoders hold a feed to: they skip frames of another format than the first.
   0 when the packet's header doesn't say. */
static uint32_t sound_format(const struct video *v, const AVPacket *p, uint32_t *rate) {
	struct tags_adts_frame a;
	struct tags_mpeg_frame m;

	if (v->a.kind == A_AAC && p->size >= 7 && tags_adts_frame(p->data, &a)) {
		*rate = a.sample_rate;
		return a.sample_rate << 8 | a.object_type;
	}
	if (v->a.kind == A_MP3 && p->size >= 4 && tags_mpeg_frame(p->data, &m) && m.layer == 3) {
		*rate = m.sample_rate;
		return m.sample_rate << 8 | m.version;
	}
	return 0;
}

/* Accept a packet in place. If the feed is full leave it intact for a retry.
   Only PCM needs staging since its decoder can emit several blocks per packet. */
static bool audio_accept(struct video *v, const AVPacket *p) {
	if (v->a.changing)
		return false;
	if (!v->a.have_start) {
		int64_t ms = ts_ms(v, v->as, p->pts);
		if (ms >= 0 && ms < v->floor_ms)
			return true;
		if (v->a.kind != A_PCM) {
			v->a.start_ms = ms >= 0 ? ms : v->floor_ms;
			/* The encoder's delay the container says to skip: audiod's decoders play it, so
			   the sound starts that much earlier than its first packet's time. */
			size_t sl = 0;
			const uint8_t *skip = av_packet_get_side_data(p, AV_PKT_DATA_SKIP_SAMPLES, &sl);
			if (skip && sl >= 4 && v->a.rate) {
				uint32_t n = (uint32_t)skip[0] | (uint32_t)skip[1] << 8 |
				             (uint32_t)skip[2] << 16 | (uint32_t)skip[3] << 24;
				v->a.start_ms -= (int64_t)n * 1000 / v->a.rate;
			}
			v->a.have_start = true;
		}
	}
	if (v->a.kind == A_PCM) {
		vpcm_decode(v->a.dec, p, pcm_block, v);
		return !v->a.changing;
	}

	uint8_t h[7];
	size_t hl = 0;
	if (p->size <= 0 || (unsigned)p->size > FEED_CAP - AUDIOD_FEED_BACK)
		return true;
	if (v->a.kind == A_FLAC && (unsigned)p->size > DEC_FLAC_DSP_MAX_FRAME)
		return true;
	if (v->a.kind == A_AAC &&
	        !(p->size >= 2 && p->data[0] == 0xFF && (p->data[1] & 0xF6) == 0xF0)) {
		unsigned len = (unsigned)p->size + 7;
		if (v->a.adts[0] != 0xFF || len > 8191)
			return true;
		hl = sizeof(h);
		memcpy(h, v->a.adts, hl);
		h[3] |= (uint8_t)(len >> 11);
		h[4] = (uint8_t)(len >> 3);
		h[5] = (uint8_t)((len & 7) << 5 | 0x1F);
	}

	uint32_t rate = v->a.rate, format = hl ? 0 : sound_format(v, p, &rate);
	if (!v->a.feed) {
		v->a.rate = rate;
		if (!feed_open(v))
			return false;
	} else if (format && v->a.format && format != v->a.format) {
		v->a.changing = new_format(v, format);
		return !v->a.changing;
	}
	if (format) {
		v->a.format = format;
		v->a.new_n = 0;
	}
	int r = audiod_feed_put(v->a.feed, h, hl, p->data, (size_t)p->size);
	/* Only count AAC packets that we framed ourselves. A packet from
	   an existing ADTS stream need not contain a complete access unit. */
	if (!r && v->a.startup_packets < 3 &&
	        (v->a.kind == A_FLAC || v->a.kind == A_AMR || v->a.kind == A_AMR_WB ||
	                (v->a.kind == A_AAC && hl)))
		v->a.startup_packets++;
	return r != -EAGAIN;
}

/* Moves queued sound packets into the feed while it has room. */
static void audio_flush(struct video *v) {
	if (v->a.failed)
		q_clear(&v->aq); /* a full queue would keep the picture's packets from being read */
	if (v->a.kind == A_NONE || v->a.failed || v->floor_ms < 0)
		return;
	for (;;) {
		if (v->a.pend_len) {
			/* A single large FLAC block can exceed the whole ring. */
			size_t n = v->a.pend_len - v->a.pend_at;
			if (n > FEED_TARGET)
				n = FEED_TARGET;
			int r = audiod_feed_put(v->a.feed, NULL, 0, v->a.pend + v->a.pend_at, n);
			if (r == -EAGAIN)
				return;
			v->a.pend_at += n;
			if (!r && v->a.pend_at < v->a.pend_len)
				continue;
			v->a.pend_len = v->a.pend_at = 0;
			if (r < 0)
				return;
		}
		if (v->a.changing) {
			audiod_feed_end(v->a.feed);
			return;
		}
		if (!v->aq.n)
			return;
		if (audio_accept(v, v->aq.p[v->aq.head])) {
			AVPacket *p = q_pop(&v->aq);
			av_packet_free(&p);
		} else if (!v->a.changing)
			return;
	}
}

static bool video_queue_full(const struct video *v) {
	return v->vq.bytes >= v->vq_max || v->vq.n >= Q_MAX_PKTS - 1;
}

static bool audio_queue_full(const struct video *v) {
	return v->aq.bytes >= v->aq_max || v->aq.n >= Q_MAX_PKTS - 1;
}

/* No picture within the sound's read-ahead: the sound starts alone, at its first packet or
   where the user sought to, and the first picture waits for its time on the sound's clock. */
static void start_sound_first(struct video *v) {
	int64_t ms = ts_ms(v, v->as, v->aq.p[v->aq.head]->pts);

	pthread_mutex_lock(&v->mu);
	v->floor_ms = ms > v->pos_ms ? ms : v->pos_ms;
	pthread_mutex_unlock(&v->mu);
	v->sound_first = true;
	clock_set_system(v, v->floor_ms);
}

/* Opens the feed's track in audiod once it holds enough to decode from. */
static void audio_start(struct video *v) {
	if (!v->a.feed || v->a.started || v->a.failed)
		return;
	if (!v->eof && !v->a.changing && audiod_feed_queued(v->a.feed) < FEED_TARGET / 2) {
		/* The video queue can fill before we collect 16 KiB of sound.
		   Starting late would let the picture run ahead, then
		   freeze. AAC probes up to three complete access units. */
		/* Three AMR frames carry at least 60 ms, even at the lowest bit rate. */
		if (v->a.startup_packets < 3 || (v->a.kind == A_AAC && !video_queue_full(v)))
			return;
	}
	if (v->eof && !v->aq.n && !v->a.pend_len)
		audiod_feed_end(v->a.feed);
	struct audiod_msg m;
	struct audiod_status st;

	memset(&m, 0, sizeof(m));
	m.u.feed.feed = (uint64_t)(uintptr_t)v->a.feed;
	v->a.offset_ms = v->aclk_ms < 0 ? v->aclk_ms : 0;
	m.u.feed.start_ms = (uint32_t)(v->aclk_ms - v->a.offset_ms);
	m.u.feed.play = v->playing;
	memset(&st, 0, sizeof(st));
	int err = audiod_call(v, AUDIOD_REQ_FEED, &m, sizeof(m.u.feed), &st);
	if (err) {
		v->a.lost = err == -EBUSY; /* a call or a recording */
		audio_fail(v, clock_now(v));
		return;
	}
	v->a.started = true;
	v->a.track = st.track;
	v->a.underruns = st.underruns;
	v->aclk_t = now_ms();
	v->last_status_t = 0;
}

/* Lets go of the feed: the next sound packet opens a new one. */
static void audio_release(struct video *v) {
	if (v->a.feed)
		audiod_feed_abort(v->a.feed);
	audiod_feed_unref(v->a.feed);
	v->a.feed = NULL;
	v->a.started = v->a.done = v->a.have_start = v->a.changing = false;
	v->a.format = 0;
	v->a.new_n = 0;
	v->a.startup_packets = 0;
	v->a.pcm_frames = 0;
	v->a.pend_len = v->a.pend_at = 0;
	v->aclk_valid = false;
	if (v->a.dec)
		vpcm_flush(v->a.dec);
}

/* Whether audiod's track is the feed's: 0 when a call or another app has taken it, negative when
   audiod doesn't say. */
static int audio_ours(struct video *v) {
	struct audiod_status st;
	int err = audiod_call(v, AUDIOD_REQ_STATUS, NULL, 0, &st);

	return err ? -1 : st.track == v->a.track;
}

/* Whether nobody else's track plays: the sound may start again. */
static bool audio_free(struct video *v) {
	struct audiod_status st;

	return audiod_call(v, AUDIOD_REQ_STATUS, NULL, 0, &st) == 0 && st.state != AUDIOD_PLAYING;
}

/* Stops audiod's track if it is still the feed's, and lets go of the feed. */
static void audio_stop(struct video *v) {
	if (v->a.feed)
		audiod_feed_abort(v->a.feed);
	if (v->a.started) {
		int ours = audio_ours(v);
		if (ours > 0)
			audiod_call(v, AUDIOD_REQ_STOP, NULL, 0, NULL);
		else if (!ours)
			v->a.failed = v->a.lost = true;
	}
	audio_release(v);
}

/* audiod's position, every STATUS_MS: the clock follows it smoothly. */
static void audio_poll(struct video *v) {
	if (!v->a.started || v->a.failed || v->a.done)
		return;
	int64_t t = now_ms();
	if (v->last_status_t && t - v->last_status_t < STATUS_MS)
		return;
	v->last_status_t = t;
	struct audiod_status st;
	int64_t asked_at = clock_now(v);
	if (audiod_call(v, AUDIOD_REQ_STATUS, NULL, 0, &st) != 0)
		return;
	if (st.track != v->a.track) {
		/* Someone else's track took audiod: go on without sound, from where the picture was
		 * when we asked. audiod opening that track can keep the answer for a while, and the
		 * picture would skip that long. */
		v->a.lost = true;
		audio_fail(v, asked_at);
		return;
	}
	if (st.underruns != v->a.underruns) {
		pthread_mutex_lock(&v->mu);
		if (v->measure.running)
			v->measure.audio_underruns += st.underruns - v->a.underruns;
		pthread_mutex_unlock(&v->mu);
		v->a.underruns = st.underruns;
	}
	if (st.state == AUDIOD_PAUSED && v->playing) {
		/* A headset unplug or a ringtone can pause audiod independently. Let the command
		 * loop pause the picture too, releasing the clock and CPU hold. */
		pthread_mutex_lock(&v->mu);
		if (v->want_play)
			v->rung = st.flags & AUDIOD_FLAG_RINGING;
		v->want_play = false;
		pthread_mutex_unlock(&v->mu);
		return;
	}
	if (st.state != AUDIOD_PLAYING) {
		if (!v->playing)
			return;
		clock_to_system(v);
		if (v->a.changing) {
			audio_release(v);
			audio_flush(v);
		} else if (v->eof && !v->aq.n && !v->a.pend_len) {
			v->a.done = true;
		} else {
			/* audiod found nothing more to decode. A full feed must not hold the picture. */
			audio_fail(v, clock_now(v));
		}
		return;
	}
	int64_t pos = (int64_t)st.position_ms + v->a.offset_ms;
	if (!v->aclk_valid) {
		v->aclk_ms = pos;
		v->aclk_t = t;
		v->aclk_valid = true;
		return;
	}
	int64_t pred = v->aclk_ms + (t - v->aclk_t), err = pos - pred;
	v->aclk_ms = err > 300 || err < -300 ? pos : pred + err / 4;
#if VIDEO_TIMING
	if (v->pt.active) {
		int64_t shift = v->aclk_ms - pred;
		if (shift > v->pt.forward_ms)
			v->pt.forward_ms = shift;
		if (-shift > v->pt.back_ms)
			v->pt.back_ms = -shift;
	}
#endif
	v->aclk_t = t;
}

/* --- Demuxing ------------------------------------------------------------------------------- */

/* Arm clock recovery only on sustained overload for these decoders.
   Reordered streams are sensitive to premature non-reference discard. */
static bool adaptive_pacing(const struct video *v) {
	switch (v->vc->codec_id) {
		case AV_CODEC_ID_MPEG4:
		case AV_CODEC_ID_MSMPEG4V3:
		case AV_CODEC_ID_MSMPEG4V2:
		case AV_CODEC_ID_H263:
		case AV_CODEC_ID_FLV1:
		case AV_CODEC_ID_THEORA:
		case AV_CODEC_ID_MSVIDEO1:
			return !v->vc->has_b_frames;
		default:
			return false;
	}
}

static bool pace_by_clock(const struct video *v) {
	if (v->cfg.every_frame)
		return false;
	return v->vc->codec_id == AV_CODEC_ID_H264 || v->vc->codec_id == AV_CODEC_ID_VP8 ||
	       v->vc->codec_id == AV_CODEC_ID_MJPEG || v->vc->codec_id == AV_CODEC_ID_HEVC ||
	       v->overloaded;
}

/* Every picture of these is needed for the next, so leaving the chain means a still picture until
 * a key: stay in it while late, until a key is due. */
static bool keep_chain(const struct video *v) {
	return adaptive_pacing(v) && v->vc->codec_id != AV_CODEC_ID_MSVIDEO1 && !v->cfg.every_frame;
}

/* Dropping a decoded picture gains only what showing it costs: little next to decoding it, or
 * nothing needed where both fit into the time of a picture. */
static bool cheap_to_show(const struct video *v) {
	return v->show_x4 * 3 <= v->decode_ms * 4 ||
	       (v->show_x4 + 4 * v->decode_ms) * v->info.fps_x100 <= 400000;
}

static bool slow_h264_reorder(const struct video *v) {
	return v->vc->codec_id == AV_CODEC_ID_H264 && v->vc->has_b_frames >= 2 &&
	       v->decode_ms * (1 + v->vc->has_b_frames) >= KEY_LEAD_MS;
}

/* After abandoning the previous GOP, use otherwise idle time to decode
   the next key and its references while waiting to restart. */
static bool early_restart(const struct video *v) {
	return v->lag == 3 && slow_h264_reorder(v);
}

/* A key with no delayed output can be held while decoding its first
   reference. Restrict this to codecs with verified restart points. */
static bool direct_restart(const struct video *v) {
	return !v->vc->has_b_frames &&
	       (v->vc->codec_id == AV_CODEC_ID_H264 || v->vc->codec_id == AV_CODEC_ID_H263);
}

/* Video and local sound decoding share one thread. If video alone uses
   65% of the frame period or more, keep the ordinary deeper audio reserve
   and clock recovery. fps_x100 is in hundredths of a frame per second. */
static bool active_pcm(const struct video *v) {
	return v->a.kind == A_PCM && v->a.started && v->a.rate && !v->a.failed &&
	       !v->a.done && v->playing && !v->preroll && !v->cfg.every_frame &&
	       !v->video_done && !v->overloaded && adaptive_pacing(v) && v->info.fps_x100;
}

/* At 25 fps a 26 ms decode can switch the PCM target from 150 to
   300 ms. Keep the deeper reserve across frames to avoid refill bursts. */
static bool high_rate_h263(const struct video *v) {
	return v->vc && v->vc->codec_id == AV_CODEC_ID_H263 &&
	       v->info.fps_x100 >= 2500 && v->a.rate == 32000;
}

static bool pace_pcm(const struct video *v) {
	return active_pcm(v) && !high_rate_h263(v) && v->decode_ms * v->info.fps_x100 < 65000;
}

static bool want_more(struct video *v) {
	if (v->eof)
		return false;
	if (video_queue_full(v) || audio_queue_full(v))
		return false;
	if (v->vq.n < 2)
		return true;
	/* With no sound to feed, two packets can hide a key frame already due.
	   Look farther ahead only while skipping the loop filter. */
	unsigned lookahead = early_restart(v) || (keep_chain(v) && v->late_ms > KEY_LEAD_MS)
	                             ? RESTART_PKTS : KEY_LOOKAHEAD;
	if (v->lag >= 2 && v->vq.n < lookahead && pace_by_clock(v))
		return true;
	if (v->a.kind == A_NONE || v->a.failed)
		return false;
	/* Near 43 ms at 15 fps a single slow H.263 frame can switch from
	   a short lead to filling the decoder ring and reaching the 32 KiB feed target.
	   Keep a larger but bounded reserve until clock recovery takes over. */
	bool fast = pace_pcm(v);
	if (fast || (v->vc->codec_id == AV_CODEC_ID_H263 && active_pcm(v))) {
		/* An empty feed can mean audiod already moved the sound into
		   its ring. Count all generated PCM and allow its 200 ms prefill.
		   At low rates leave time to upsample between picture decodes.
		   See doc/video-audio-dsp.md for the 24 kHz comparison. */
		int ahead = !fast || v->a.rate <= 22050 ? PCM_UPSAMPLE_MS : PCM_AHEAD_MS;
		if (v->vc->codec_id == AV_CODEC_ID_MSVIDEO1 && v->info.fps_x100 >= 2500 &&
		        v->a.rate == 32000)
			ahead = MSVIDEO1_AHEAD_MS;
		int64_t target = clock_now(v) - v->a.start_ms + ahead;
		if (target < 200)
			target = 200;
		if (v->a.pcm_frames * 1000 >= (uint64_t)target * v->a.rate)
			return false;
	}
	return v->aq.n == 0 && !v->a.pend_len &&
	       (!v->a.feed || audiod_feed_queued(v->a.feed) < FEED_TARGET);
}

/* AVI and Matroska can mark predictive H.263 pictures as random-access
   points. A jump there leaves the decoder predicting against black. */
static bool h263_intra(const AVPacket *pkt) {
	const uint8_t *b = pkt->data;
	if (!b || pkt->size < 5 || b[0] || b[1] || (b[2] & 0xfc) != 0x80 || (b[3] & 3) != 2)
		return false;
	unsigned format = (b[4] >> 2) & 7;
	if (format < 6)
		return format && !(b[4] & 2);
	if (pkt->size < 8)
		return false;
	/* PLUSPTYPE. UFEP=1 adds 18 bits of OPPTYPE before MPPTYPE. */
	unsigned ufep = ((b[4] & 3) << 1) | (b[5] >> 7);
	if (ufep > 1)
		return false;
	unsigned type = (ufep ? b[7] >> 2 : b[5] >> 4) & 7;
	return type == 0 || type == 7;
}

/* A packet's length. The demuxer often doesn't know the sound's: the open skips the full probe. */
static int64_t packet_ms(const struct video *v, const AVPacket *p) {
	struct tags_adts_frame a;
	struct tags_mpeg_frame m;

	if (p->duration > 0)
		return av_rescale_q(p->duration, v->ic->streams[p->stream_index]->time_base,
		        (AVRational){1, 1000});
	if (p->stream_index == v->vs)
		return v->info.fps_x100 ? 100000 / v->info.fps_x100 : 0;
	if (v->a.kind == A_AAC && p->size >= 7 && tags_adts_frame(p->data, &a))
		return 1024000 * a.raw_blocks / a.sample_rate;
	if (v->a.kind == A_MP3 && p->size >= 4 && tags_mpeg_frame(p->data, &m))
		return 1000 * m.samples / m.sample_rate;
	return v->a.kind == A_PCM && v->a.rate ? 1536000 / v->a.rate : 0; /* AC-3 */
}

/* Moves a packet's times by the joins before it. Each stream takes the shift at its own step, as
   the last packets of the earlier part may still follow. The sound sets it: a feed plays without a
   gap whatever the times say. */
static void join_times(struct video *v, AVPacket *pkt) {
	int64_t ts = pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
	int si = pkt->stream_index;

	if (!v->join.on || (si != v->vs && si != v->as))
		return;
	bool sound = si == v->as;
	struct join_stream *s = &v->join.s[sound], *other = &v->join.s[!sound];
	if (ts == AV_NOPTS_VALUE) { /* only the first of several in a PES packet has one */
		s->end += packet_ms(v, pkt);
		return;
	}
	AVRational tb = v->ic->streams[si]->time_base, msec = {1, 1000};
	int64_t ms = ts_ms(v, si, ts), at = ms + s->shift;

	/* A long gap in one stream alone (still pictures) isn't a join. */
	if (s->seen && (at < s->end - JOIN_BACK_MS ||
	                       (at > s->end + JOIN_AHEAD_MS &&
	                               !(other->seen && at <= other->end + JOIN_AHEAD_MS)))) {
		bool second = s->shift != v->join.shift; /* the other stream is past the join */
		int64_t shift = second && !sound ? v->join.shift : s->end - ms;
		if (second && sound) {
			other->end += shift - other->shift;
			other->shift = shift;
		}
		if (!second)
			v->join.from = s->end;
		s->shift = v->join.shift = shift;
		at = ms + shift;
	}
	s->seen = true;
	s->end = at + packet_ms(v, pkt);
	int64_t add = av_rescale_q(s->shift, msec, tb);
	if (pkt->pts != AV_NOPTS_VALUE)
		pkt->pts += add;
	if (pkt->dts != AV_NOPTS_VALUE)
		pkt->dts += add;
}

/* A packet read into its queue. */
static void dispatch(struct video *v, AVPacket *pkt) {
	join_times(v, pkt);
	if (pkt->stream_index == v->vs) {
		if ((pkt->flags & AV_PKT_FLAG_KEY) &&
		        (v->vc->codec_id == AV_CODEC_ID_H263 || v->vc->codec_id == AV_CODEC_ID_H263P) &&
		        !h263_intra(pkt))
			pkt->flags &= ~AV_PKT_FLAG_KEY;
		if (pkt->flags & AV_PKT_FLAG_KEY) {
			int64_t ms = ts_ms(v, v->vs, pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts);
			if (ms >= 0 && v->key_ms >= 0 && ms > v->key_ms)
				v->key_gap = ms - v->key_ms;
			if (ms >= 0)
				v->key_ms = ms;
		}
		if (v->floor_ms < 0) {
			int64_t ms = ts_ms(v, v->vs, pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts);
			v->floor_ms = ms > 0 ? ms : 0;
		}
		if (!q_push(&v->vq, pkt))
			av_packet_unref(pkt);
	} else if (pkt->stream_index == v->as && v->a.kind != A_NONE && !v->a.failed) {
		/* Most sound packets can go straight into the feed before av_read_frame reuses pkt. */
		bool ready = v->floor_ms >= 0 && !v->aq.n && !v->a.pend_len;
		if ((ready && audio_accept(v, pkt)) || !q_push(&v->aq, pkt))
			av_packet_unref(pkt);
	} else
		av_packet_unref(pkt);
}

static void demux(struct video *v) {
	PLAY_BEGIN(v, refill);
	for (unsigned int n = 0; n < REFILL_PKTS && want_more(v); n++) {
#if VIDEO_TIMING
		uint32_t reads = (uint32_t)v->pt.span[PT_READ].sum;
		PLAY_BEGIN(v, start);
#endif
		int r = av_read_frame(v->ic, v->pkt);
#if VIDEO_TIMING
		if (v->pt.active) {
			uint32_t nested = (uint32_t)v->pt.span[PT_READ].sum - reads;
			play_add(&v->pt, PT_DEMUX, play_now() - start - nested);
		}
#endif
		if (r < 0) {
			v->read_failed = r != AVERROR_EOF || (v->ic->pb && v->ic->pb->error < 0 &&
			        v->ic->pb->error != AVERROR_EOF);
			v->eof = true;
			if (v->a.feed && !v->aq.n && !v->a.pend_len)
				audiod_feed_end(v->a.feed);
			break;
		}
		dispatch(v, v->pkt);
		audio_flush(v);
	}
	if (v->floor_ms < 0 && !v->eof && !v->a.failed && v->aq.n && audio_queue_full(v))
		start_sound_first(v);
	audio_flush(v);
	if (v->eof && v->a.feed && !v->aq.n && !v->a.pend_len)
		audiod_feed_end(v->a.feed);
	PLAY_END(v, PT_REFILL, refill);
}

/* --- Frames --------------------------------------------------------------------------------- */

/* A decoded format show() can convert: MS Video 1's RGB, gray and planar YUV of 8 bits. Motion
   JPEG, H.264 and HEVC can hold planar RGB too. */
static bool showable(int format) {
	const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(format);

	return format == AV_PIX_FMT_RGB555 || format == AV_PIX_FMT_GRAY8 ||
	       (d && (d->flags & AV_PIX_FMT_FLAG_PLANAR) && !(d->flags & AV_PIX_FMT_FLAG_RGB) &&
	               d->nb_components >= 3 && d->comp[0].depth == 8);
}

/* Gray as 4:2:0 whose chroma lines are all one neutral line. */
static bool gray_src(struct video *v, const AVFrame *f, struct vscale_src *s) {
	int n = f->width / 2 + 1;

	if (v->neutral_n < n) {
		free(v->neutral);
		v->neutral = malloc((size_t)n);
		v->neutral_n = v->neutral ? n : 0;
		if (!v->neutral)
			return false;
		memset(v->neutral, 128, (size_t)n);
	}
	*s = (struct vscale_src){.y = f->data[0], .u = v->neutral, .v = v->neutral,
	        .y_stride = f->linesize[0], .w = f->width, .h = f->height, .cx = 1, .cy = 1,
	        .full_range = f->color_range == AVCOL_RANGE_JPEG ||
	                v->vc->codec_id == AV_CODEC_ID_MJPEG};
	return true;
}

static bool frame_src(struct video *v, const AVFrame *f, struct vscale_src *s) {
	const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(f->format);

	if (f->format == AV_PIX_FMT_GRAY8)
		return gray_src(v, f, s);
	if (!showable(f->format) || f->linesize[1] != f->linesize[2])
		return false;
	s->y = f->data[0];
	s->u = f->data[1];
	s->v = f->data[2];
	s->y_stride = f->linesize[0];
	s->c_stride = f->linesize[1];
	s->w = f->width;
	s->h = f->height;
	s->cx = d->log2_chroma_w;
	s->cy = d->log2_chroma_h;
	s->full_range = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P ||
	                f->format == AV_PIX_FMT_YUVJ422P || f->format == AV_PIX_FMT_YUVJ444P;
	return true;
}

/* Only the MS Video 1 decoder supplies these rectangles. An older FFmpeg
   package, a dense frame or missing storage leaves the full scaler in use. */
static bool changed_blocks(struct vscale_blocks *map, const AVFrame *f, bool turned) {
	const AVVideoHint *hint = NULL;
	for (int i = 0; i < f->nb_side_data; i++) {
		const AVFrameSideData *sd = f->side_data[i];
		if (sd->type == AV_FRAME_DATA_VIDEO_HINT) {
			hint = (const AVVideoHint *)sd->data;
			break;
		}
	}
	if (!hint || hint->type != AV_VIDEO_HINT_TYPE_CHANGED)
		return false;
	/* Straight rows are cheap to stream. Above 20% coverage, two
	   pictures of scattered updates usually cost more than a full pass. */
	unsigned pixels = 0;
	memset(map, 0, sizeof(*map));
	for (size_t i = 0; i < hint->nb_rects; i++) {
		const AVVideoRect *r = av_video_hint_get_rect(hint, i);
		if (((r->x | r->y | r->width) & 3) || r->height != 4 ||
		        r->y >= (unsigned)f->height || r->x >= (unsigned)f->width ||
		        r->width > (unsigned)f->width - r->x)
			return false;
		pixels += r->width * 4;
		if (!turned && pixels > (unsigned)(f->width * f->height) / 5)
			return false;
		unsigned x = r->x / 4, n = r->width / 4;
		while (n) {
			unsigned k = 32 - x % 32;
			if (k > n)
				k = n;
			map->row[r->y / 4][x / 32] |= (UINT32_MAX >> (32 - k)) << (x % 32);
			x += k;
			n -= k;
		}
	}
	return true;
}

static void show_rgb(struct video *v, const AVFrame *f, const struct vscale_src *s,
        unsigned history) {
	const struct vscale_map *m = &v->map;
	if (v->changes && s->w <= 320 && s->h <= 320 && !((s->w | s->h) & 3) &&
	        !((uintptr_t)s->y & 3) && !(s->y_stride & 1) &&
	        m->dw == (m->turns ? s->h : s->w) && m->dh == (m->turns ? s->w : s->h)) {
		unsigned current = history & 1;
		struct vscale_blocks *now = &v->changes[current];
		if (history && changed_blocks(now, f, m->turns)) {
			v->history = history + 1;
			if (history >= 2) {
				vscale_blocks(s, v->back.px, m->dw, m->turns, now, &v->changes[1 - current]);
				return;
			}
		} else {
			v->history = 1;
		}
	}
	vscale_rgb555(m, s, v->back.px, m->dw);
}

static void wait_locked(struct video *v, int64_t ms) {
	struct timespec ts;

	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_nsec += (long)(ms % 1000) * 1000000;
	ts.tv_sec += ms / 1000 + ts.tv_nsec / 1000000000;
	ts.tv_nsec %= 1000000000;
	if (!v->quit && !v->seek_req && v->want_play == v->playing)
		pthread_cond_timedwait(&v->cv, &v->mu, &ts);
}

/* Converts f into the back buffer at the view's size and makes it the shown frame. */
static void show(struct video *v, const AVFrame *f, uint32_t ms) {
	struct vscale_src s;

	unsigned history = v->history;
	v->history = 0;
	bool rgb = f->format == AV_PIX_FMT_RGB555;
	if (rgb)
		s = (struct vscale_src){.y = f->data[0], .w = f->width, .h = f->height,
		        .y_stride = f->linesize[0] / 2, .full_range = true};
	else if (!frame_src(v, f, &s))
		return;
	pthread_mutex_lock(&v->mu);
	unsigned int gen = v->view_gen;
	int w = v->view_w, h = v->view_h, turns = v->view_turns;
	bool vuy = v->want_vuy && !v->vuy_blocked && !s.full_range;
	/* The back buffer is the frame shown before: video_frame_direct may still be sending it. */
	if (v->lent && v->lent == v->back.px) {
		PLAY_BEGIN(v, blocked);
		do {
			pthread_cond_wait(&v->cv, &v->mu);
		} while (v->lent && v->lent == v->back.px);
		PLAY_END(v, PT_BUFFER, blocked);
	}
	pthread_mutex_unlock(&v->mu);
	if (w <= 0 || h <= 0)
		return;
	v->last_gen = gen;
	size_t bytes = (size_t)w * h * (vuy ? 4 : 2);
	if (v->back.cap < bytes) {
		free(v->back.px);
		v->back.px = vuy ? aligned_alloc(32, (bytes + 31) & ~(size_t)31) : malloc(bytes);
		if (!v->back.px && vuy) {
			v->vuy_blocked = true;
			vuy = false;
			bytes /= 2;
			v->back.px = malloc(bytes);
		}
		v->back.cap = v->back.px ? bytes : 0;
		if (!v->back.px)
			return;
	}
	v->back.w = w;
	v->back.h = h;
	v->back.vuy = vuy;
	v->back.full_range = s.full_range;
	if (gen != v->back_gen || !vscale_matches(&v->map, &s) || v->map.dw != w || v->map.dh != h) {
		if (!vscale_map(&v->map, &s, w, h, turns))
			return;
		v->back_gen = gen;
		history = 0;
	}
	PLAY_BEGIN(v, conv);
	uint32_t t0 = GFX_NOW();
	if (rgb)
		show_rgb(v, f, &s, history);
	else if (vuy)
		vscale_run_vuy(&v->map, &s, v->back.px, w);
	else
		vscale_run(&v->map, &s, v->back.px, w);
	PLAY_END(v, vuy ? PT_VUY : PT_RGB, conv);
	GFX_ADD(GFX_VIDEO_CONV, t0, (uint32_t)(w * h));
	if (v->cfg.on_frame && !vuy)
		v->cfg.on_frame(v->cfg.on_frame_ctx, v->back.px, w, h, ms);
	pthread_mutex_lock(&v->mu);
	/* Two late pictures can finish within one UI poll. Allow up to
	   30 ms at 25 fps or 20 ms at higher rates, where large letterboxed
	   views poll every 10 ms. The UI wakes us as soon as it borrows.
	   measure.seq excludes preroll and tracks successful UI transfers.
	   A borrowed buffer is already on its way to the display. */
	if (vuy && v->ready.vuy && v->measure.running && v->measure.seq != v->seq &&
	        v->lent != v->ready.px && gen == v->view_gen && !v->overloaded &&
	        v->late_ms < DROP_MS && v->info.fps_x100 >= 2500 && v->info.fps_x100 <= 3000 &&
	        (v->vc->codec_id == AV_CODEC_ID_H263 || v->vc->codec_id == AV_CODEC_ID_H263P)) {
		PLAY_BEGIN(v, blocked);
		v->awaiting_ui = true;
		wait_locked(v, v->info.fps_x100 > 2500 ? 20 : 30);
		v->awaiting_ui = false;
		PLAY_END(v, PT_BUFFER, blocked);
	}
	if (gen == v->view_gen) {
		struct buf t = v->ready;
		v->ready = v->back;
		v->back = t;
		v->seq++;
	} else {
		v->history = 0;
	}
	pthread_mutex_unlock(&v->mu);
}

static void set_lag(struct video *v, int lag) {
	if (lag == v->lag)
		return;
#if VIDEO_TIMING
	if (v->pt.active)
		play_lag(&v->pt, v->lag);
#endif
	v->lag = lag;
	v->on_time = 0;
	v->vc->skip_frame = lag >= 3   ? AVDISCARD_NONKEY
	                    : lag >= 1 ? AVDISCARD_NONREF
	                               : AVDISCARD_DEFAULT;
	v->vc->skip_loop_filter = lag >= 2 ? AVDISCARD_ALL : AVDISCARD_DEFAULT;
}

/* Without clock-based restart, avoid keys-only with long GOPs. */
static bool keys_often(const struct video *v) {
	return v->key_gap > 0 && v->key_gap <= KEY_GAP_MS;
}

/* How far behind the decoder runs, from the last frame's lateness: it skips more at once, and
   less again only after a run of frames on time. */
static void adjust_lag(struct video *v, int64_t late) {
	int want;

	/* Switch only if consecutive pictures arrive late and decoding alone
	   exceeds the frame interval. fps_x100 is in hundredths of a frame/s. */
	if (adaptive_pacing(v) && late > DROP_MS && v->late_ms > DROP_MS &&
	        (v->vc->codec_id != AV_CODEC_ID_MSVIDEO1 || keys_often(v)) &&
	        v->decode_ms * v->info.fps_x100 > 100000)
		v->overloaded = true;
	if (pace_by_clock(v)) {
		/* AVI without PTS pairs the first decoded pictures with consecutive DTS.
		   Freeze that offset before FFmpeg can skip any pictures in the sequence. */
		if (late > NONREF_MS && v->cal_out)
			v->cal_done = true;
		/* Even a B-frame can be a reference. Abandon the chain only for a growing
		   backlog that dropping non-references and skipping deblocking couldn't fix. */
		int64_t limit = !keep_chain(v) ? CATCH_UP_MS : keys_often(v) ? KEYS_ONLY_MS : GIVE_UP_MS;
		bool behind = v->late_ms > limit && late > v->late_ms;
		want = behind ? 3 : late > DROP_MS ? 2 : late > NONREF_MS ? 1 : 0;
	} else {
		want = late > KEYS_ONLY_MS && keys_often(v) ? 3 : late > 150 ? 2 : late > 40 ? 1 : 0;
	}
	v->late_ms = late;
	if (want > v->lag) {
		set_lag(v, want);
	} else if (v->lag == 3 && v->vc->codec_id == AV_CODEC_ID_MSVIDEO1 && late <= DROP_MS) {
		/* The first timely key after a stall restores the whole picture.
		   Resume in-place updates immediately, even at a sparse key rate. */
		set_lag(v, 2);
	} else if (late < 10 && v->lag > 0) {
		/* With two B-frames between references, twelve on-time references
		   would discard up to 24 more pictures after the stall has passed. */
		enum AVCodecID codec = v->vc->codec_id;
		bool reordered = v->vc->has_b_frames && (codec == AV_CODEC_ID_MPEG4 ||
		                 codec == AV_CODEC_ID_MPEG2VIDEO || codec == AV_CODEC_ID_MPEG1VIDEO);
		/* A slow feed can push a normally fast decoder into keys-only
		   mode without arming clock recovery. The first timely key is
		   already a clean reference. Twelve keys can take many seconds. */
		bool restart = v->lag == 3 && !pace_by_clock(v) && adaptive_pacing(v);
		if (restart || reordered || ++v->on_time >= ON_TIME_N)
			set_lag(v, v->lag - 1);
	} else {
		v->on_time = 0;
	}
}

static bool commands_pending(struct video *v) {
	pthread_mutex_lock(&v->mu);
	bool r = v->quit || v->seek_req || v->want_play != v->playing;
	pthread_mutex_unlock(&v->mu);
	return r;
}

static void wait_ms(struct video *v, int64_t ms) {
	PLAY_BEGIN(v, start);
	pthread_mutex_lock(&v->mu);
	wait_locked(v, ms);
	PLAY_END(v, PT_WAIT, start);
	pthread_mutex_unlock(&v->mu);
}

/* Jump to the newest key frame due by the time it is decoded. False means wait for more
   clock time before dropping more packets, so even a long run without a key stays paced. */
static bool catch_up(struct video *v) {
	bool paced = pace_by_clock(v);
	if (!v->vq.n || v->key_pending || (paced && !v->lag))
		return true;
	/* Sound and display work can keep a fast decoder past the drop threshold.
	   Look one decode ahead with a short PCM reserve. With a deeper
	   reserve or compressed feed, H.263 can still discard stale packets
	   up to a verified key that is already due. */
	bool early = !paced && v->late_ms < CATCH_UP_MS;
	bool due = early && v->lag >= 2 && v->vc->codec_id == AV_CODEC_ID_H263 &&
	           !v->vc->has_b_frames && !v->cfg.every_frame &&
	           (v->a.kind == A_PCM ? active_pcm(v) && !pace_pcm(v)
	                               : v->a.started && !v->a.failed && !v->a.done);
	if (early && (v->late_ms < DROP_MS || !adaptive_pacing(v) ||
	        (!due && !pace_pcm(v)) || !keys_often(v)))
		return true;
	int64_t now = clock_now(v);
	int64_t lead = due ? 0 : (early ? v->decode_ms : CATCH_UP_AHEAD_MS);
	if (paced) {
		/* Account for the reorder buffer and, if already dropping frames, skip the
		   current packet if decoding it would put the next key past its deadline. */
		/* Each Motion JPEG packet is a picture. Allow just one decode,
		   so we do not wait an extra frame for every jump. */
		bool extra = v->lag == 2 && v->vc->codec_id != AV_CODEC_ID_MJPEG;
		lead = v->decode_ms * (1 + v->vc->has_b_frames + extra);
		/* Without reordering the estimate mostly measures predicted pictures.
		   After abandoning the chain, budget two picture times for the
		   more expensive key and one for its first reference. */
		if (v->lag == 3 && direct_restart(v))
			lead = 3 * v->decode_ms;
		if (early_restart(v) && v->key_gap >= 2 * KEY_LEAD_MS)
			lead = RESTART_MS;
		else if (lead > KEY_LEAD_MS)
			lead = KEY_LEAD_MS;
	}
	unsigned int k = 0;

	for (unsigned int i = 1; i < v->vq.n; i++) {
		const AVPacket *p = v->vq.p[(v->vq.head + i) % Q_MAX_PKTS];
		if (!(p->flags & AV_PKT_FLAG_KEY))
			continue;
		int64_t ms = ts_ms(v, v->vs, p->pts != AV_NOPTS_VALUE ? p->pts : p->dts);
		if (ms < 0 || ms > now + lead)
			break;
		k = i;
	}
	if (!k) {
		if (!paced || v->lag != 3)
			return true;
		const AVPacket *head = v->vq.p[v->vq.head];
		int64_t ms = ts_ms(v, v->vs, head->pts != AV_NOPTS_VALUE ? head->pts : head->dts);
		bool key = head->flags & AV_PKT_FLAG_KEY;
		if (ms > now + (key ? lead : 0)) {
			wait_ms(v, 20);
			return false;
		}
		if (!key)
			return true;
	}
	for (unsigned int i = 0; i < k; i++) {
		AVPacket *p = q_pop(&v->vq);
		av_packet_free(&p);
	}
	pthread_mutex_lock(&v->mu);
	v->stats.skipped += k;
	pthread_mutex_unlock(&v->mu);
	if (paced && v->vc->codec_id != AV_CODEC_ID_MJPEG) {
		/* Discard the old GOP's reordered output. Resume references at this key,
		   without waiting for twelve on-time key frames to leave keys-only mode. */
		v->history = 0;
		avcodec_flush_buffers(v->vc);
		v->key_pending = true;
		set_lag(v, 2);
	}
	v->late_ms = 0;
	return true;
}

static void cal_reset(struct video *v) {
	v->cal_in = v->cal_out = 0;
	v->cal_done = v->cal_all = v->cal_seen = v->cal_mixed = false;
	v->cal_off = 0;
}

static void cal_packet(struct video *v, const AVPacket *p) {
	if (!v->cal_seen) {
		v->cal_seen = true;
		v->cal_all = p->pts == AV_NOPTS_VALUE;
	}
	if (v->cal_all && p->pts != AV_NOPTS_VALUE && !v->cal_mixed) {
		v->cal_mixed = true;
		v->cal_done = v->cal_out > 0;
	}
	if (v->cal_done || v->cal_in >= CAL_N || (p->pts != AV_NOPTS_VALUE && !v->cal_all) ||
	        p->dts == AV_NOPTS_VALUE)
		return;
	int64_t ms = ts_ms(v, v->vs, p->dts);
	int i = v->cal_in++;
	while (i > 0 && v->cal_ms[i - 1] > ms) {
		v->cal_ms[i] = v->cal_ms[i - 1];
		i--;
	}
	v->cal_ms[i] = ms;
}

/* The frame's time in ms, or -1. */
static int64_t frame_ms(struct video *v, const AVFrame *f) {
	int64_t ms = ts_ms(v, v->vs, f->best_effort_timestamp);

	if ((f->pts != AV_NOPTS_VALUE && !v->cal_all) || ms < 0)
		return ms;
	if (v->cal_done)
		return ms - v->cal_off;
	if (v->cal_out < v->cal_in) {
		int64_t want = v->cal_ms[v->cal_out++];
		v->cal_off = ms - want;
		if (v->cal_out == CAL_N || v->lag >= 2 || v->cal_mixed)
			v->cal_done = true;
		return want;
	}
	v->cal_done = true;
	return ms - v->cal_off;
}

static int send_packet(struct video *v, AVPacket *p) {
	PLAY_BEGIN(v, start);
	int ret = avcodec_send_packet(v->vc, p);
	PLAY_END(v, !p ? PT_DRAIN : (p->flags & AV_PKT_FLAG_KEY) ? PT_KEY : PT_INTER, start);
	return ret;
}

/* Use the wait before a restarted key to decode one more reference.
 * FFmpeg keeps the next output until receive(). Release the previous
 * display picture first so the current picture takes its place in the
 * memory budget. A quickly discarded packet may leave time for another. */
static bool predecode(struct video *v) {
	if (!v->vq.n)
		return false;
	AVPacket *p = v->vq.p[v->vq.head];
	if ((p->flags & AV_PKT_FLAG_KEY) || p->pts == AV_NOPTS_VALUE)
		return false;
	av_frame_unref(v->last);
	int64_t begin = now_ms();
	int r = send_packet(v, p);
	if (r == AVERROR_EOF || r == AVERROR(EAGAIN))
		return false;
	p = q_pop(&v->vq);
	av_packet_free(&p);
	v->pk_sent++;
	if (r < 0)
		v->errors++;
	return r >= 0 && now_ms() - begin <= v->decode_ms / 2;
}

/* The position follows the clock while no picture moves it. */
static void follow_clock(struct video *v) {
	pthread_mutex_lock(&v->mu);
	int64_t c = clock_now(v);
	if (!v->seek_req && c > v->pos_ms)
		v->pos_ms = (uint32_t)c;
	pthread_mutex_unlock(&v->mu);
}

/* A decoded frame: shown at its time, or dropped when late. */
static void present(struct video *v, AVFrame *f) {
	int64_t ms = frame_ms(v, f);
	bool restart = v->key_pending;

	v->key_pending = false;
	pthread_mutex_lock(&v->mu);
	v->stats.decoded++;
	if (ms < 0)
		ms = v->pos_ms;
	pthread_mutex_unlock(&v->mu);
	if (v->cfg.decode_delay_ms) {
		struct timespec d = {
		        v->cfg.decode_delay_ms / 1000, (long)(v->cfg.decode_delay_ms % 1000) * 1000000L};
		nanosleep(&d, NULL);
	}
	int64_t t = now_ms();
	if (v->decode_t) {
		int64_t elapsed = t - v->decode_t;
		if (elapsed > KEY_LEAD_MS)
			elapsed = KEY_LEAD_MS;
		v->decode_ms = v->decode_ms ? (3 * v->decode_ms + elapsed) / 4 : elapsed;
		v->decode_t = 0;
	}
	if (clock_now(v) < 0 || v->preroll || v->cfg.every_frame)
		clock_set_system(v, ms);
	int64_t late = clock_now(v) - ms;
	adjust_lag(v, late);
	int64_t gap = t - v->last_show_t;
	bool drop = pace_by_clock(v) ? late > SHOW_LATE_MS || gap < SHOW_STALL_MS
	                         : (gap < SHOW_EVERY_MS || late > SHOW_LATE_MS) &&
	                                   (gap < SHOW_STALL_MS || keys_often(v));
	/* A chain is kept however late it is: its pictures still are the newest there are. */
	if (keep_chain(v))
		drop = gap < SHOW_STALL_MS && !cheap_to_show(v);
	if (late > DROP_MS && v->last_show_t && drop) {
		pthread_mutex_lock(&v->mu);
		measure_timing(v, late);
		v->stats.dropped++;
		v->history = 0;
		v->stats.av_ms = (int32_t)late;
		pthread_mutex_unlock(&v->mu);
		return;
	}
	for (;;) {
		/* step() refills again after publication. Avoid a blocking
		   read in front of a picture that is already due. */
		if (high_rate_h263(v) && active_pcm(v) && ms <= clock_now(v))
			break;
		demux(v);
		audio_start(v);
		audio_poll(v);
		int64_t ahead = ms - clock_now(v);
		if (ahead <= 0 || commands_pending(v))
			break;
		if (restart && v->lag == 2 && ahead >= v->decode_ms &&
		        (slow_h264_reorder(v) || direct_restart(v))) {
			restart = predecode(v);
			continue;
		}
		wait_ms(v, ahead < 20 ? ahead : 20);
		if (ahead > LONG_GAP_MS)
			follow_clock(v);
	}
	t = now_ms();
	show(v, f, (uint32_t)ms);
	v->last_show_t = now_ms();
	int64_t took = v->last_show_t - t; /* one stall mustn't pass for the usual cost */
	v->show_x4 = (3 * v->show_x4 + 4 * (took < SHOW_STALL_MS ? took : SHOW_STALL_MS)) / 4;
	av_frame_unref(v->last);
	av_frame_ref(v->last, f);
	pthread_mutex_lock(&v->mu);
	measure_timing(v, late);
	v->stats.shown++;
	v->stats.av_ms = (int32_t)(clock_now(v) - ms);
	/* A mode change may reopen the file again before this frame finishes.
	   Keep the newer seek target published by video_seek(). */
	if (!v->seek_req && (!pace_by_clock(v) || ms > v->pos_ms || v->preroll))
		v->pos_ms = (uint32_t)ms;
	pthread_mutex_unlock(&v->mu);
}

static void set_state(struct video *v, enum video_state s);

static void receive(struct video *v) {
	int r;

	for (;;) {
		PLAY_BEGIN(v, start);
		r = avcodec_receive_frame(v->vc, v->frame);
		PLAY_END(v, PT_RECEIVE, start);
		if (r != 0)
			break;
		v->errors = 0;
		if (!v->info_decoded) {
			v->info_decoded = true;
			pthread_mutex_lock(&v->mu);
			info_picture(&v->info, v->vc->codec_id, v->vc->profile, v->vc->level,
			        v->frame->format);
			pthread_mutex_unlock(&v->mu);
		}
		if (!showable(v->frame->format)) {
			av_frame_unref(v->frame);
			set_state(v, VIDEO_FAILED);
			break;
		}
		present(v, v->frame);
		av_frame_unref(v->frame);
		if (commands_pending(v))
			break;
	}
	if (r == AVERROR_EOF)
		v->drained = true;
}

/* While a video plays the idle thread waits at the running clock: a frame's decode starts
   without a switch up first. Never above the user's cap (D70). The system log holds its
   appends to /data meanwhile: programming the NOR stalls the bus and the decoder. */
static void cpu_hold(struct video *v, bool on) {
#if FW89_VIDEO_CPU
	if (on != v->cpu_held) {
		cpu_request(CPU_CLIENT_VIDEO, on ? CPU_LEVEL_208M : CPU_LEVEL_6M5);
		platform_log_quiet(on);
	}
#endif
	v->cpu_held = on;
}

static void set_state(struct video *v, enum video_state s) {
	pthread_mutex_lock(&v->mu);
	if (s == VIDEO_PLAYING)
		measure_start(v);
	else
		measure_stop(v);
	v->state = s;
	if (s == VIDEO_ENDED || s == VIDEO_FAILED)
		v->want_play = false;
	pthread_mutex_unlock(&v->mu);
	if (s == VIDEO_ENDED || s == VIDEO_FAILED) {
		v->playing = false;
		cpu_hold(v, false);
	}
	if (s == VIDEO_FAILED && !v->a.failed && v->a.started && audio_ours(v) > 0)
		audiod_call(v, AUDIOD_REQ_PAUSE, NULL, 0, NULL);
}

/* One step of playback: read ahead, decode a packet, show what it gives. */
static void step(struct video *v) {
	demux(v);
	if (commands_pending(v))
		return;
	audio_poll(v);
	if (v->video_done) {
		pthread_mutex_lock(&v->mu);
		measure_stop(v); /* audio may continue beyond the last video packet */
		pthread_mutex_unlock(&v->mu);
		audio_start(v);
		if (v->a.started && !v->a.failed && !v->a.done) {
			wait_ms(v, 50);
			follow_clock(v);
			return;
		}
		set_state(v, v->read_failed ? VIDEO_FAILED : VIDEO_ENDED);
		return;
	}
	/* Progress must keep moving even when no safe picture can be shown. */
	if (pace_by_clock(v) && v->lag) {
		int64_t c = clock_now(v);
		pthread_mutex_lock(&v->mu);
		if (v->info.duration_ms && c > v->info.duration_ms)
			c = v->info.duration_ms;
		if (!v->seek_req && c > v->pos_ms)
			v->pos_ms = (uint32_t)c;
		pthread_mutex_unlock(&v->mu);
	}
	/* An on-time opening IDR can hide a stall while filling the reorder
	 * buffer. Start ordinary recovery only if the first decode exceeded
	 * the frame budget and the clock has already run well ahead. */
	if (v->stats.decoded == 1 && !v->cfg.every_frame && !v->lag && !v->key_pending &&
	        slow_h264_reorder(v) && v->decode_ms * v->info.fps_x100 > 100000 &&
	        v->last->pts == 0 && clock_now(v) > CATCH_UP_MS)
		set_lag(v, 2);
	if (!catch_up(v))
		return;
	AVPacket *p = q_pop(&v->vq);
	if (!p) {
		if (!v->eof) {
			audio_start(v);
			follow_clock(v);
			/* Let other threads run between batches when only discarded packets arrived. */
			wait_ms(v, audio_queue_full(v) ? 20 : 1);
			return;
		}
		if (pace_by_clock(v) && v->lag == 3) {
			/* No key remains. Draining the abandoned GOP would replay stale pictures. */
			v->video_done = true;
			return;
		}
		send_packet(v, NULL);
		receive(v);
		if (v->drained || ++v->errors > 50)
			v->video_done = true;
		return;
	}
	/* Key frames only: whole packets go unread until the next one (intra-only codecs too). */
	if (v->lag >= 3 && !(p->flags & AV_PKT_FLAG_KEY)) {
		pthread_mutex_lock(&v->mu);
		v->stats.skipped++;
		pthread_mutex_unlock(&v->mu);
		av_packet_free(&p);
		return;
	}
	cal_packet(v, p);
	/* Microsoft Video 1 updates its one picture in place. Our reference would make
	   ff_reget_buffer copy the whole picture first; present() takes it again. */
	if (v->vc->codec_id == AV_CODEC_ID_MSVIDEO1)
		av_frame_unref(v->last);
	if (pace_by_clock(v) || adaptive_pacing(v))
		v->decode_t = now_ms();
	/* After catch_up no older picture remains. Release a delayed key if
	   filling the reorder buffer would exceed the available lead or cost
	   an entire short GOP. A sparse key interval still needs references. */
	int64_t budget = v->key_gap < KEY_LEAD_MS ? v->key_gap : KEY_LEAD_MS;
	bool drain_key = v->key_pending && (p->flags & AV_PKT_FLAG_KEY) &&
	                 v->vc->has_b_frames && keys_often(v) &&
	                 (v->vc->codec_id == AV_CODEC_ID_HEVC || v->vc->codec_id == AV_CODEC_ID_H264) &&
	                 v->decode_ms * (1 + v->vc->has_b_frames) >= budget;
	/* Reserve enough time for the key and a following reference. FFmpeg
	   outputs the short sequence in presentation order when drained. */
	int64_t deadline = v->drain_deadline;
	bool finish = deadline > 0;
	v->drain_deadline = 0;
	if (drain_key && v->vc->codec_id == AV_CODEC_ID_H264 && v->vc->has_b_frames >= 2) {
		int64_t key = ts_ms(v, v->vs, p->pts);
		if (key >= 0 && key < INT64_MAX - DROP_MS &&
		        key + DROP_MS / 2 - clock_now(v) >= 2 * v->decode_ms)
			deadline = key + DROP_MS / 2;
	}
	bool recovering = v->lag == 2;
	int64_t before = v->late_ms;
	int r = send_packet(v, p);
	av_packet_free(&p);
	v->pk_sent++;
	if (r < 0 && r != AVERROR(EAGAIN)) {
		v->history = 0;
		if (++v->errors > 50)
			set_state(v, VIDEO_FAILED);
		return;
	}
	receive(v);
	/* Even after skipping non-references, decoding can take at least four
	 * frame periods per reference. If lateness is growing on a long GOP,
	 * show what is already in the reorder buffer while still timely. */
	bool stalled = recovering && v->lag == 2 && !v->key_pending && v->key_gap > KEY_GAP_MS &&
	               slow_h264_reorder(v) && v->decode_ms * v->info.fps_x100 >= 400000 &&
	               v->late_ms >= DROP_MS && v->late_ms > before;
	/* Recheck after each packet. If too much of a picture's estimated cost
	   remains deferred until output, drain now instead of queuing more. */
	if (deadline && v->key_pending && deadline - clock_now(v) >= v->decode_ms &&
	        (!finish || now_ms() - v->decode_t + DROP_MS >= v->decode_ms) &&
	        v->vq.n && !(v->vq.p[v->vq.head]->flags & AV_PKT_FLAG_KEY)) {
		v->drain_deadline = deadline;
	} else if ((finish || stalled || (drain_key && v->key_pending)) &&
	           send_packet(v, NULL) >= 0) {
		receive(v);
		v->history = 0;
		avcodec_flush_buffers(v->vc);
		v->drained = false;
		v->key_pending = false;
		/* References are gone. Wait for a key even if present reduced lag. */
		set_lag(v, 3);
	}
	audio_start(v);
}

/* --- Commands ------------------------------------------------------------------------------- */

static void do_seek(struct video *v, uint32_t ms);

/* While paused: after the ringtone the picture goes on with the sound, or stays with it. */
static void rung_poll(struct video *v) {
	pthread_mutex_lock(&v->mu);
	bool rung = v->rung, paused = v->rung_paused;
	v->rung_paused = false;
	pthread_mutex_unlock(&v->mu);
	if (paused && audio_ours(v) > 0)
		audiod_call(v, AUDIOD_REQ_PAUSE, NULL, 0, NULL);
	struct audiod_status st;
	if (!rung || audiod_call(v, AUDIOD_REQ_STATUS, NULL, 0, &st) != 0)
		return;
	bool ours = v->a.started && st.track == v->a.track;
	if (ours && st.state == AUDIOD_PAUSED && st.flags & AUDIOD_FLAG_RINGING)
		return;
	pthread_mutex_lock(&v->mu);
	if (v->rung && ours && st.state == AUDIOD_PLAYING)
		v->want_play = true;
	v->rung = false;
	pthread_mutex_unlock(&v->mu);
}

static void do_play(struct video *v, bool play) {
	if (v->a.started && !v->a.failed && !v->a.done && !audio_ours(v)) {
		v->a.lost = true;
		audio_fail(v, clock_now(v));
	}
	/* The feed's sound went with its track: a new feed, from the key frame before. */
	if (play && v->a.failed && v->a.lost && audio_free(v))
		do_seek(v, v->pos_ms);
	int64_t c = clock_now(v);

	v->playing = play;
	cpu_hold(v, play);
	if (c >= 0) {
		clock_set_system(v, c);
		if (v->aclk_valid) {
			v->aclk_ms = c;
			v->aclk_t = now_ms();
		}
	}
	pthread_mutex_lock(&v->mu);
	bool rung = v->rung; /* a pause now would be the user's to audiod */
	pthread_mutex_unlock(&v->mu);
	if (v->a.started && !v->a.failed && !v->a.done && (play || !rung))
		audiod_call(v, play ? AUDIOD_REQ_PLAY : AUDIOD_REQ_PAUSE, NULL, 0, NULL);
	if (play && v->state != VIDEO_PLAYING)
		set_state(v, VIDEO_PLAYING);
	else if (!play && v->state == VIDEO_PLAYING)
		set_state(v, VIDEO_PAUSED);
}

/* Decodes up to the first picture and shows it, also while paused. */
static void preroll(struct video *v) {
	int64_t until = now_ms() + PREROLL_MS;

	v->preroll = true;
	while (!v->video_done && v->state != VIDEO_FAILED && now_ms() < until) {
		uint32_t before = v->stats.shown;
		step(v);
		if (v->stats.shown != before || commands_pending(v) || v->sound_first)
			break;
	}
	v->preroll = false;
}

static void do_seek(struct video *v, uint32_t ms) {
	pthread_mutex_lock(&v->mu);
	if (v->state == VIDEO_ENDED || v->state == VIDEO_FAILED)
		measure_finish(v);
	else
		measure_stop(v);
	pthread_mutex_unlock(&v->mu);
	audio_stop(v);
	q_clear(&v->vq);
	q_clear(&v->aq);
	if (ms < v->join.from)
		v->join.shift = v->join.from = 0;
	v->join.s[0] = v->join.s[1] = (struct join_stream){.shift = v->join.shift};
	int64_t ts = (ms - v->join.shift) * 1000 + v->start_us;
	if (avformat_seek_file(v->ic, -1, INT64_MIN, ts, ts, 0) < 0)
		avformat_seek_file(v->ic, -1, INT64_MIN, ts, INT64_MAX, 0);
	v->history = 0;
	avcodec_flush_buffers(v->vc);
	v->read_failed = v->eof = v->drained = v->video_done = false;
	/* Silent until now: try again, but leave another app's track alone. */
	if (v->a.kind != A_NONE && v->a.failed)
		v->a.failed = v->a.lost = !audio_free(v);
	v->floor_ms = -1;
	v->sound_first = false;
	cal_reset(v);
	v->sclk_valid = v->aclk_valid = false;
	v->last_show_t = 0;
	v->errors = 0;
	v->key_ms = v->key_gap = -1;
	v->decode_t = v->decode_ms = 0;
	v->overloaded = false;
	v->drain_deadline = 0;
	v->key_pending = false;
	v->late_ms = 0;
	set_lag(v, 0);
	pthread_mutex_lock(&v->mu);
	if (v->a.kind != A_NONE)
		v->info.sound = !v->a.failed;
	if (!v->seek_req)
		v->pos_ms = ms;
	if (v->state == VIDEO_ENDED || v->state == VIDEO_FAILED)
		v->state = v->playing ? VIDEO_PLAYING : VIDEO_PAUSED;
	pthread_mutex_unlock(&v->mu);
	preroll(v);
	pthread_mutex_lock(&v->mu);
	if (v->playing && v->want_play && !v->seek_req)
		measure_start(v);
	pthread_mutex_unlock(&v->mu);
}

static int open_file(struct video *v);

static void *engine_main(void *arg) {
	struct video *v = arg;
	int err = open_file(v);

	pthread_mutex_lock(&v->mu);
	v->opened = true;
	v->open_err = err;
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
	if (err)
		return NULL;
	/* The first picture once there is a view to show it in. */
	pthread_mutex_lock(&v->mu);
	while (!v->quit && !v->view_w && !v->want_play && !v->seek_req)
		pthread_cond_wait(&v->cv, &v->mu);
	bool first = !v->quit && !v->seek_req;
	pthread_mutex_unlock(&v->mu);
	if (first)
		preroll(v);
	for (;;) {
		pthread_mutex_lock(&v->mu);
		if (v->quit) {
			/* Finish on the worker so a close cannot race a timed decoder call. */
			measure_finish(v);
			pthread_mutex_unlock(&v->mu);
			break;
		}
		bool seek = v->seek_req, play = v->want_play;
		uint32_t seek_ms = v->seek_ms;
		unsigned int gen = v->view_gen;
		v->seek_req = false;
		pthread_mutex_unlock(&v->mu);

		if (seek)
			do_seek(v, seek_ms);
		if (play != v->playing) {
			if (play && v->state == VIDEO_ENDED)
				do_seek(v, 0);
			do_play(v, play);
		}
		/* A new view while paused: the picture again at its size. */
		if (gen != v->last_gen && !v->playing && v->last->data[0])
			show(v, v->last, v->pos_ms);
		if (!v->playing) {
			rung_poll(v);
			wait_ms(v, 200);
			continue;
		}
		step(v);
	}
	return NULL;
}

/* --- Opening -------------------------------------------------------------------------------- */

/* A failed read of the file (the card gone, an I/O error): one line, then every 64th. */
static struct iowin *io_failed(struct video *v, int64_t at, const char *what) {
	int err = -errno;

	if (v->io_errors++ % 64 == 0)
		printf("video: %s %s at %lld failed %d (%lu so far)\n", what, v->path ? v->path : "?",
		        (long long)at, err, (unsigned long)v->io_errors);
	return NULL;
}

static struct iowin *io_window(struct video *v) {
	struct iowin *w = NULL;

	for (int i = 0; i < IO_WINDOWS; i++)
		if (v->win[i].len > 0 && v->io_pos >= v->win[i].at &&
		        v->io_pos < v->win[i].at + v->win[i].len) {
			w = &v->win[i];
			break;
		}
	if (!w) {
		w = &v->win[0];
		for (int i = 1; i < IO_WINDOWS; i++)
			if (v->win[i].used < w->used)
				w = &v->win[i];
		w->at = v->io_pos & ~(int64_t)4095; /* whole clusters */
		w->len = 0;
		if (lseek(v->fd, (off_t)w->at, SEEK_SET) < 0)
			return io_failed(v, w->at, "seek");
		/* Short reads bound SD latency within a 40 ms frame interval.
		   Keep full windows for probing, seeking and other streams. */
		int limit = high_rate_h263(v) && active_pcm(v) ? 8192 : IO_BUF;
		while (w->len < limit) {
			PLAY_BEGIN(v, start);
			ssize_t r = read(v->fd, w->data + w->len, (size_t)(limit - w->len));
			PLAY_END(v, PT_READ, start);
#if VIDEO_TIMING
			if (v->pt.active && r > 0)
				v->pt.bytes += (size_t)r;
#endif
			if (r < 0 && errno == EINTR)
				continue;
			if (r < 0)
				return io_failed(v, w->at + w->len, "read");
			if (r == 0)
				break;
			w->len += (int)r;
		}
		if (v->io_pos >= w->at + w->len)
			return w; /* the end */
	}
	w->used = ++v->io_clock;
	return w;
}

static int io_read(void *o, uint8_t *buf, int n) {
	struct video *v = o;
	/* Looking up the byte after the last partial window seeks backwards
	   to the cluster boundary. FAT can walk the entire file again. */
	if (v->size > 0 && v->io_pos >= v->size)
		return AVERROR_EOF;
	struct iowin *w = io_window(v);

	if (!w)
		return AVERROR(EIO);
	int64_t left = w->at + w->len - v->io_pos;
	if (left <= 0)
		return AVERROR_EOF;
	int k = n < left ? n : (int)left;
	memcpy(buf, w->data + (v->io_pos - w->at), (size_t)k);
	v->io_pos += k;
	return k;
}

static int64_t io_seek(void *o, int64_t off, int whence) {
	struct video *v = o;

	if (whence & AVSEEK_SIZE)
		return v->size;
	switch (whence & ~AVSEEK_FORCE) {
		case SEEK_SET:
			break;
		case SEEK_CUR:
			off += v->io_pos;
			break;
		case SEEK_END:
			off += v->size;
			break;
		default:
			return AVERROR(EINVAL);
	}
	if (off < 0)
		return AVERROR(EINVAL);
	v->io_pos = off;
	return off;
}

/* What the open holds of VMEM_REST when it checks the estimate: the engine's stack (the open
   runs on its thread), the file windows, libavformat's read buffer, the queues. */
#define HELD_AT_CHECK (STACK + IO_WINDOWS * IO_BUF + IO_BUF + 2 * Q_MAX_PKTS * sizeof(AVPacket *))
_Static_assert(HELD_AT_CHECK <= VMEM_REST, "the estimate's rest covers what the open holds");

#if FW89_VIDEO_CPU
static size_t heap_free(void) {
	return (size_t)mallinfo().fordblks;
}
static size_t heap_size(void) {
	return (size_t)mallinfo().arena;
}
#else
static size_t heap_free(void) {
	return SIZE_MAX;
}
static size_t heap_size(void) {
	return SIZE_MAX;
}
#endif

/* Whether the estimate fits with RESERVE left over: everything not yet allocated held at once,
   the pictures in the pieces FFmpeg allocates them in (a block per plane and per table), the
   rest in 64 KiB pieces. One block would fail where the heap could hold the pieces (NuttX's
   largest chunk is 4 MiB, which also bounds a plane). RESERVE, for the rest of the phone, need
   only be free, in pieces of any size (as for pictures, D76). */
static bool room_for(const struct vmem *m, size_t held) {
	const size_t PIECE = 64 * 1024;
	size_t in_pieces = 0, n = 0;

	for (unsigned int i = 0; i < m->npieces; i++) {
		in_pieces += m->piece[i].size * m->piece[i].n;
		n += m->piece[i].n;
	}
	size_t need = m->total > held ? m->total - held : 0;
	size_t rest = need > in_pieces ? need - in_pieces : 0;
	size_t tail = (rest + PIECE - 1) / PIECE;
	void **p = calloc(n + tail, sizeof(*p));
	bool ok = p != NULL;
	size_t k = 0;

	for (unsigned int i = 0; ok && i < m->npieces; i++)
		for (unsigned int j = 0; ok && j < m->piece[i].n; j++)
			ok = (p[k++] = malloc(m->piece[i].size)) != NULL;
	for (size_t i = 0; ok && i < tail; i++)
		ok = (p[k++] = malloc(PIECE)) != NULL;
	ok = ok && heap_free() >= RESERVE;
	for (size_t i = 0; p && i < k; i++)
		free(p[i]);
	free(p);
	return ok;
}

/* H.263 and its relatives keep all they touch for every block in some 6 KB. In the CPU's fast
 * memory it takes no room in the 8 KB data cache, which the pictures then have for themselves. */
static void lend_fast(struct video *v) {
	size_t size;
	if (!avcodec_lend_private || !(v->fast = fastmem_claim(&size)))
		return;
	size_t used = avcodec_lend_private(v->vc, v->fast, size);
	if (!used) {
		fastmem_release(v->fast);
		v->fast = NULL;
	}
#if FW89_VIDEO_CPU
	else
		printf("video: decoder data %zu bytes in fast memory\n", used);
#endif
}

/* H.264's sequence parameter sets: in the extradata, or else in the first packets (Annex B
   in AVI), which are kept in peek[] for the queues. 1 found, 0 none, -1 malformed. */
static int find_sps(struct video *v, struct vmem_sps *sps, AVPacket **peek, int *npeek) {
	const AVCodecParameters *vp = v->ic->streams[v->vs]->codecpar;
	int r = vmem_sps_find(vp->extradata, (size_t)vp->extradata_size, sps);

	*npeek = 0;
	if (r)
		return r;
	while (*npeek < PEEK_PKTS) {
		AVPacket *p = av_packet_alloc();
		if (!p)
			return 0;
		if (av_read_frame(v->ic, p) < 0) {
			av_packet_free(&p);
			v->eof = true;
			return 0;
		}
		peek[(*npeek)++] = p;
		if (p->stream_index == v->vs)
			return vmem_sps_find(p->data, (size_t)p->size, sps);
	}
	return 0;
}

/* general_level_idc from an hvcC (ISO/IEC 14496-15 8.3.3.1.2), 0 without one. */
static int hevc_level(const AVCodecParameters *vp) {
	if (vp->codec_id != AV_CODEC_ID_HEVC || vp->extradata_size < 13 || vp->extradata[0] != 1)
		return 0;
	return vp->extradata[12];
}

static void info_from_streams(struct video *v, const char *path) {
	struct video_info *in = &v->info;
	AVStream *st = v->ic->streams[v->vs];
	AVCodecParameters *vp = st->codecpar;

	container_name(v, path, in->container, sizeof(in->container));
	strncpy(in->video, video_codec_name(vp->codec_id), sizeof(in->video) - 1);
	info_picture(in, vp->codec_id, vp->profile, vp->level, vp->format);
	in->w = vp->width;
	in->h = vp->height;
	AVRational sar = av_guess_sample_aspect_ratio(v->ic, st, NULL);
	if (sar.num > 0 && sar.den > 0 && sar.num != sar.den) {
		in->sar_num = sar.num;
		in->sar_den = sar.den;
	}
	AVRational fr = st->avg_frame_rate.num ? st->avg_frame_rate : st->r_frame_rate;
	/* Ogg's Theora: its time base is the frame period. */
	if (!fr.num && vp->codec_id == AV_CODEC_ID_THEORA)
		fr = av_inv_q(st->time_base);
	if (fr.num > 0 && fr.den > 0)
		in->fps_x100 = (uint32_t)((int64_t)fr.num * 100 / fr.den);
	if (v->ic->duration > 0)
		in->duration_ms = (uint32_t)(v->ic->duration / 1000);
	for (unsigned int i = 0; !in->duration_ms && i < v->ic->nb_streams; i++) {
		const AVStream *s = v->ic->streams[i];
		if (s->duration > 0 && ((int)i == v->vs || (int)i == v->as)) {
			int64_t d = av_rescale_q(s->duration, s->time_base, (AVRational){1, 1000});
			if (d > in->duration_ms)
				in->duration_ms = (uint32_t)d;
		}
	}
	in->video_bps = (uint32_t)vp->bit_rate;
	if (v->as >= 0) {
		AVCodecParameters *ap = v->ic->streams[v->as]->codecpar;
		strncpy(in->audio, audio_codec_name(ap->codec_id), sizeof(in->audio) - 1);
		in->audio_bps = (uint32_t)ap->bit_rate;
		in->audio_rate = (uint32_t)ap->sample_rate;
		in->audio_channels = (uint8_t)ap->ch_layout.nb_channels;
		int prof = ap->profile;
		if (prof == AV_PROFILE_UNKNOWN && ap->codec_id == AV_CODEC_ID_AAC)
			prof = vprof_aac_config(ap->extradata, ap->extradata_size);
		vprof_audio(ap->codec_id, prof, in->audio_profile, sizeof(in->audio_profile));
	}
	if (!in->video_bps && in->duration_ms && v->size > 0) {
		uint64_t all = (uint64_t)v->size * 8000 / in->duration_ms;
		in->video_bps = all > in->audio_bps ? (uint32_t)(all - in->audio_bps) : 0;
	}
}

static void close_input(struct video *v) {
	if (v->ic)
		avformat_close_input(&v->ic);
	if (v->pb) {
		av_freep(&v->pb->buffer);
		avio_context_free(&v->pb);
	}
}

/* Opens the file and, when only its packets say what it holds (FLV, TS), probes them (*PROBED). */
static int open_input(struct video *v, const char *path, bool *probed) {
	v->io_pos = 0;
	v->ic = avformat_alloc_context();
	uint8_t *iobuf = av_malloc(IO_BUF);
	if (!v->ic || !iobuf) {
		av_free(iobuf);
		return -ENOMEM;
	}
	v->pb = avio_alloc_context(iobuf, IO_BUF, 0, v, io_read, NULL, io_seek);
	if (!v->pb) {
		av_free(iobuf);
		return -ENOMEM;
	}
	v->ic->pb = v->pb;
	v->ic->flags |= AVFMT_FLAG_CUSTOM_IO;
	/* The packets a probe reads stay buffered until they are played: for a 320x240 FLV, half a
	   megabyte at the 20 frames FFmpeg counts for a frame rate the engine doesn't use. */
	v->ic->probesize = 512 * 1024;
	v->ic->max_analyze_duration = AV_TIME_BASE / 2;
	v->ic->fps_probe_size = 0;
	int r = avformat_open_input(&v->ic, path, NULL, NULL);
	if (r < 0)
		return r == AVERROR(ENOMEM) ? -ENOMEM : -EINVAL;
	*probed = (v->ic->ctx_flags & AVFMTCTX_NOHEADER) || !v->ic->nb_streams;
	return *probed && avformat_find_stream_info(v->ic, NULL) < 0 ? -EINVAL : 0;
}

/* Opens the "ffmpeg-extra" package if the picture or the sound to play is in one of its codecs;
   v->extra_err says why it didn't open. True when it has just opened. */
static bool open_extra(struct video *v) {
	if (v->extra_tried)
		return false;
	int vs = pick_video(v, true), as = pick_audio(v, true);
	if (vs < 0 || (avcodec_find_decoder(v->ic->streams[vs]->codecpar->codec_id) &&
	                      (as < 0 || !extra_codec(v->ic->streams[as]->codecpar->codec_id) ||
	                              sound_playable(v->ic->streams[as]->codecpar, false))))
		return false;
	v->extra_tried = true;
	v->extra_err = ff_hold_extra();
	return !v->extra_err;
}

/* The largest picture the decoder may take. A container can say less than its stream has: up to
   four times as much plays if there is room for it. */
static int64_t pixel_limit(const struct vmem_stream *es) {
	int64_t most = (int64_t)((es->w + 63) & ~63) * ((es->h + 63) & ~63);

	if (es->sps) {
		int64_t coded = (int64_t)es->sps->mb_w * es->sps->mb_h * 256;
		return coded > most ? coded : most;
	}
	for (int more = 4; more > 1; more /= 2) {
		struct vmem_stream larger = *es;
		struct vmem m;
		larger.h *= more;
		vmem_estimate(&larger, FEED_CAP, &m);
		if (room_for(&m, HELD_AT_CHECK)) {
			most *= more;
			break;
		}
	}
	/* FFmpeg holds the buffer for a picture's edges, 280 lines, to the limit as well. */
	int64_t least = (int64_t)(es->w + 256) * 280;
	return most > least ? most : least;
}

static int open_streams(struct video *v, const char *path) {
	const AVCodec *vcodec = NULL;
	bool probed;
	int r = open_input(v, path, &probed);

	/* The probe needs the decoders and parsers itself. */
	if (!r && open_extra(v) && probed) {
		close_input(v);
		r = open_input(v, path, &probed);
	}
	if (r)
		return r;
	v->vs = pick_video(v, false);
	if (v->vs < 0)
		return v->extra_err && pick_video(v, true) >= 0 ? v->extra_err : v->vs;
	AVCodecParameters *vp = v->ic->streams[v->vs]->codecpar;
	bool incomplete = vp->width <= 0 || vp->height <= 0;
	/* MOV leaves H.263 dimensions to the decoder. S75 camera clips put a second of
	   AMR packets before the first picture. Keep the byte limit on buffered packets. */
	if (incomplete && vp->codec_id == AV_CODEC_ID_H263)
		v->ic->max_analyze_duration = 2 * AV_TIME_BASE;
	for (unsigned int i = 0; i < v->ic->nb_streams; i++) {
		const AVCodecParameters *p = v->ic->streams[i]->codecpar;
		if (p->codec_type == AVMEDIA_TYPE_AUDIO &&
		        (p->sample_rate <= 0 || p->ch_layout.nb_channels <= 0))
			incomplete = true;
	}
	/* FLV and some AVIs say what they hold only in their packets. */
	if (incomplete && !probed && avformat_find_stream_info(v->ic, NULL) < 0)
		return -EINVAL;
	if (vp->width <= 0 || vp->height <= 0)
		return -EINVAL;
	vcodec = avcodec_find_decoder(vp->codec_id);
	if (!vcodec)
		return -ENOTSUP;
	open_extra(v); /* for a sound that only the second probe named */
	v->as = pick_audio(v, false);
	if (v->as >= 0 && (v->extra_err == -ELIBACC || v->extra_err == -ELIBBAD) &&
	        extra_codec(v->ic->streams[v->as]->codecpar->codec_id))
		v->sound_err = v->extra_err;
	v->join.on = !strcmp(v->ic->iformat->name, "mpegts") || !strcmp(v->ic->iformat->name, "mpeg");
	v->start_us = v->ic->start_time != AV_NOPTS_VALUE ? v->ic->start_time : 0;
	for (unsigned int i = 0; i < v->ic->nb_streams; i++)
		if ((int)i != v->vs && (int)i != v->as)
			v->ic->streams[i]->discard = AVDISCARD_ALL;

	/* Keep the normal screen-sized decode unless smooth playback permits
	   another reduction. Stop at a 160-pixel long side to leave QCIF alone. */
	int big = v->cfg.screen_w > v->cfg.screen_h ? v->cfg.screen_w : v->cfg.screen_h;
	int lowres = 0, long_side = vp->width > vp->height ? vp->width : vp->height;
	int smooth = 0;
	for (int shift = 1; big > 0 && shift <= vcodec->max_lowres && shift <= 2; shift++) {
		int side = long_side >> shift;
		if (side >= big)
			lowres = shift;
		if (side >= big || side >= 160)
			smooth = shift;
	}
	if ((int64_t)vp->width * vp->height > MAX_PIXELS)
		return -EFBIG;

	struct vmem_sps sps;
	AVPacket *peek[PEEK_PKTS];
	int npeek = 0, found = 0;
	if (vp->codec_id == AV_CODEC_ID_H264) {
		found = find_sps(v, &sps, peek, &npeek);
		if (found > 0 && (int64_t)sps.mb_w * sps.mb_h * 256 > MAX_PIXELS)
			found = -EFBIG;
	}
	info_from_streams(v, path);
	v->info.can_smooth = smooth != lowres;
	if (v->cfg.smooth)
		lowres = smooth;
	v->info.lowres = lowres;
	audio_setup(v);
	v->a.failed = v->a.kind == A_NONE;
	/* Without audiod (the host's UI tests) the picture plays alone, but the sound is still
	   one the engine would play. */
	v->info.sound = v->cfg.bus ? !v->a.failed
	                           : v->as >= 0 && sound_playable(v->ic->streams[v->as]->codecpar, false);

	const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(vp->format);
	struct vmem_stream es = {.id = vp->codec_id,
	        .w = vp->width,
	        .h = vp->height,
	        .lowres = lowres,
	        .chroma_w = d ? d->log2_chroma_w : -1,
	        .chroma_h = d ? d->log2_chroma_h : -1,
	        .sps = found > 0 ? &sps : NULL,
	        .hevc_level = hevc_level(vp),
	        .hevc_dpb = vp->codec_id == AV_CODEC_ID_HEVC
	                            ? (int)vmem_hevc_dpb(vp->extradata, (size_t)vp->extradata_size)
	                            : 0,
	        .video_delay = vp->video_delay,
	        .video_bps = v->info.video_bps,
	        .audio_bps = v->info.audio_bps,
	        .fps_x100 = v->info.fps_x100,
	        .sound = v->info.sound,
	        .screen_w = v->cfg.screen_w,
	        .screen_h = v->cfg.screen_h,
	        .vuy = (VUY_PROTO() || v->cfg.direct) && vp->codec_id != AV_CODEC_ID_MSVIDEO1};
	struct vmem m;
	vmem_estimate(&es, FEED_CAP, &m);
	bool fits = found != -EFBIG && room_for(&m, HELD_AT_CHECK);
	if (!fits && es.vuy && found != -EFBIG) {
		/* Never reject a playable clip just to use the DIF colour matrix. */
		es.vuy = false;
		v->vuy_blocked = true;
		vmem_estimate(&es, FEED_CAP, &m);
		fits = room_for(&m, HELD_AT_CHECK);
	}
	v->vq_max = m.vq_max;
	v->aq_max = m.aq_max;
	v->info.est_pictures = m.pictures;
	v->info.est_decoder = (uint32_t)m.decoder;
	v->info.est_buffers = (uint32_t)m.buffers;
	r = 0;
	if (!fits) {
		r = found != -EFBIG && vmem_ever_fits(m.total - HELD_AT_CHECK + RESERVE, heap_size())
		            ? -ENOMEM
		            : -EFBIG;
#if FW89_VIDEO_CPU
		struct mallinfo mi = mallinfo();
		printf("video: %s: %u pictures, decoder %zu, buffers %zu and %u more; heap free "
		       "%lu, largest %lu\n",
		        r == -ENOMEM ? "no room now" : "too large", m.pictures, m.decoder, m.buffers,
		        (unsigned int)RESERVE, (unsigned long)mi.fordblks, (unsigned long)mi.mxordblk);
#endif
	}
	else if (!(v->vc = avcodec_alloc_context3(vcodec)) ||
	         avcodec_parameters_to_context(v->vc, vp) < 0)
		r = -ENOMEM;
	else {
		v->vc->pkt_timebase = v->ic->streams[v->vs]->time_base;
		v->vc->lowres = lowres;
		v->vc->thread_count = 1;
		v->vc->max_pixels = pixel_limit(&es);
		if (vp->codec_id == AV_CODEC_ID_MSVIDEO1 && vp->width <= 320 && vp->height <= 320)
			v->changes = malloc(2 * sizeof(*v->changes));
		v->vc->flags2 |= AV_CODEC_FLAG2_FAST;
		lend_fast(v);
		r = avcodec_open2(v->vc, vcodec, NULL);
		if (r < 0)
			r = r == AVERROR(ENOMEM) ? -ENOMEM : -ENOTSUP;
		else
			info_picture(&v->info, vp->codec_id, v->vc->profile, v->vc->level,
			        v->vc->pix_fmt);
		if (!r && v->vc->pix_fmt != AV_PIX_FMT_NONE && !showable(v->vc->pix_fmt))
			r = -ENOTSUP;
	}
	for (int i = 0; i < npeek; i++) {
		if (!r)
			dispatch(v, peek[i]);
		av_packet_free(&peek[i]);
	}
	return r;
}

static void release(struct video *v) {
	cpu_hold(v, false);
	audio_stop(v);
	q_clear(&v->vq);
	q_clear(&v->aq);
	free(v->vq.p);
	free(v->aq.p);
	avcodec_free_context(&v->vc);
	fastmem_release(v->fast);
	v->fast = NULL;
	vpcm_close(v->a.dec);
	close_input(v);
	free(v->over.kept);
	av_packet_free(&v->pkt);
	av_frame_free(&v->frame);
	av_frame_free(&v->last);
	vscale_free(&v->map);
	free(v->changes);
	free(v->neutral);
	free(v->back.px);
	free(v->ready.px);
	free(v->a.pend);
	if (v->fd >= 0)
		close(v->fd);
	for (int i = 0; i < IO_WINDOWS; i++)
		free(v->win[i].data);
	free(v->path);
	pthread_cond_destroy(&v->cv);
	pthread_mutex_destroy(&v->mu);
	free(v);
	ff_release();
}

static int open_file(struct video *v) {
	struct stat sb;

	v->fd = open(v->path, O_RDONLY);
	if (v->fd < 0)
		return -errno;
	if (fstat(v->fd, &sb) == 0)
		v->size = sb.st_size;
	v->pkt = av_packet_alloc();
	v->frame = av_frame_alloc();
	v->last = av_frame_alloc();
	/* Whole-sector reads into a cache-line-aligned window can go directly
	   through SD DMA. An unaligned window needs a bounce buffer and copy. */
	bool wins = true;
	for (int i = 0; i < IO_WINDOWS; i++)
		wins = (v->win[i].data = aligned_alloc(32, IO_BUF)) && wins;
	if (!wins || !v->pkt || !v->frame || !v->last || !q_init(&v->vq) || !q_init(&v->aq))
		return -ENOMEM;
	return open_streams(v, v->path);
}

int video_open(const char *path, const struct video_config *cfg, struct video **out) {
	int err;

	*out = NULL;
	if (!path || !cfg)
		return -EINVAL;
	if ((err = ff_hold()))
		return err;
	struct video *v = calloc(1, sizeof(*v));
	if (!v) {
		ff_release();
		return -ENOMEM;
	}
	v->cfg = *cfg;
	v->vs = v->as = -1;
	v->fd = -1;
	v->floor_ms = -1;
	v->key_ms = v->key_gap = -1;
	pthread_mutex_init(&v->mu, NULL);
	pthread_cond_init(&v->cv, NULL);
	if (!(v->path = strdup(path))) {
		release(v);
		return -ENOMEM;
	}
	pthread_attr_t attr;
	struct sched_param sp = {.sched_priority = cfg->prio ? cfg->prio : PRIO_DEFAULT};
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	err = pthread_create(&v->th, &attr, engine_main, v);
	if (err) {
		/* The host without real-time rights: the default scheduling. */
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		err = pthread_create(&v->th, &attr, engine_main, v);
	}
	pthread_attr_destroy(&attr);
	if (err) {
		release(v);
		return -err;
	}
#if FW89_VIDEO_CPU
	pthread_setname_np(v->th, "video");
#endif
	pthread_mutex_lock(&v->mu);
	while (!v->opened)
		pthread_cond_wait(&v->cv, &v->mu);
	err = v->open_err;
	pthread_mutex_unlock(&v->mu);
	if (err) {
		pthread_join(v->th, NULL);
		release(v);
		return err;
	}
	v->thread_ok = true;
	*out = v;
	return 0;
}

void video_close(struct video *v) {
	if (!v)
		return;
	if (v->thread_ok) {
		pthread_mutex_lock(&v->mu);
		v->quit = true;
		pthread_cond_broadcast(&v->cv);
		pthread_mutex_unlock(&v->mu);
		/* A decoder waiting in audiod's feed is not the engine; the engine never waits long. */
		pthread_join(v->th, NULL);
	}
	release(v);
}

void video_get_info(struct video *v, struct video_info *out) {
	pthread_mutex_lock(&v->mu);
	*out = v->info;
	pthread_mutex_unlock(&v->mu);
}

int video_sound_error(struct video *v) {
	pthread_mutex_lock(&v->mu);
	int err = v->sound_err;
	pthread_mutex_unlock(&v->mu);
	return err;
}

void video_set_view(struct video *v, int box_w, int box_h, int turns, int *w, int *h) {
	int fw, fh;

	pthread_mutex_lock(&v->mu);
	int sw = (v->info.w + (1 << v->info.lowres) - 1) >> v->info.lowres;
	int sh = (v->info.h + (1 << v->info.lowres) - 1) >> v->info.lowres;
	vscale_fit(sw, sh, v->info.sar_num, v->info.sar_den, box_w, box_h, turns & 1, &fw, &fh);
	if (fw != v->view_w || fh != v->view_h || (turns & 1) != v->view_turns) {
		v->view_box_w = box_w;
		v->view_box_h = box_h;
		v->view_turns = turns & 1;
		v->view_w = fw;
		v->view_h = fh;
		v->view_gen++;
		pthread_cond_broadcast(&v->cv);
	}
	pthread_mutex_unlock(&v->mu);
	*w = fw;
	*h = fh;
}

static int command(struct video *v, bool play) {
	pthread_mutex_lock(&v->mu);
	v->rung_paused = v->rung && !play;
	v->rung = false;
	v->want_play = play;
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
	return 0;
}

int video_play(struct video *v) {
	return command(v, true);
}

int video_pause(struct video *v) {
	return command(v, false);
}

int video_seek(struct video *v, uint32_t ms) {
	pthread_mutex_lock(&v->mu);
	if (v->info.duration_ms && ms > v->info.duration_ms)
		ms = v->info.duration_ms;
	v->seek_req = true;
	v->seek_ms = ms;
	v->pos_ms = ms;
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
	return 0;
}

enum video_state video_state(struct video *v) {
	pthread_mutex_lock(&v->mu);
	enum video_state s = v->state;
	if (s == VIDEO_ENDED || s == VIDEO_FAILED)
		measure_finish(v);
	if (s == VIDEO_PAUSED && v->want_play)
		s = VIDEO_PLAYING;
	pthread_mutex_unlock(&v->mu);
	return s;
}

uint32_t video_position(struct video *v) {
	pthread_mutex_lock(&v->mu);
	uint32_t ms = v->pos_ms;
	pthread_mutex_unlock(&v->mu);
	return ms;
}

int video_frame(struct video *v, uint16_t *dst, int stride, uint32_t *seq) {
	int r = 0;

	pthread_mutex_lock(&v->mu);
	if (v->ready.px && v->seq != *seq && v->ready.w == v->view_w && v->ready.h == v->view_h) {
		PLAY_BEGIN(v, copy);
		uint32_t t0 = GFX_NOW();
		for (int y = 0; y < v->ready.h && v->ready.vuy; y++)
			vscale_vuy_to_rgb565((const uint32_t *)v->ready.px + (size_t)y * v->ready.w, v->ready.w,
			        dst + (size_t)y * stride);
		for (int y = 0; y < v->ready.h && !v->ready.vuy; y++)
			memcpy(dst + (size_t)y * stride, (const uint16_t *)v->ready.px + (size_t)y * v->ready.w,
			        (size_t)v->ready.w * 2);
		PLAY_END(v, PT_COPY, copy);
		GFX_ADD(v->ready.vuy ? GFX_VIDEO_CONV : GFX_VIDEO_COPY, t0,
		        (uint32_t)(v->ready.w * v->ready.h));
		*seq = v->seq;
		measure_frame(v, *seq, false, false);
		r = 1;
	}
	pthread_mutex_unlock(&v->mu);
	return r;
}

void video_set_vuy(struct video *v, bool on) {
	pthread_mutex_lock(&v->mu);
	v->want_vuy = on;
	pthread_mutex_unlock(&v->mu);
}

void video_view_size(struct video *v, int *w, int *h) {
	pthread_mutex_lock(&v->mu);
	*w = v->view_w;
	*h = v->view_h;
	pthread_mutex_unlock(&v->mu);
}

int video_over(struct video *v, const uint16_t *mask, int x, int y, int w, int h) {
	v->over.mask = mask;
	v->over.x = x;
	v->over.y = y;
	v->over.w = w;
	v->over.h = h;
	return 0;
}

static uint32_t *over_row(const struct video *v, const struct buf *b, int row) {
	return (uint32_t *)b->px + (size_t)(v->over.y + row) * b->w + v->over.x;
}

static int over_draw(struct video *v, const struct buf *b) {
	if (!v->over.mask)
		return 0;
	int w = v->over.w, h = v->over.h;
	if (v->over.x < 0 || v->over.y < 0 || w <= 0 || h <= 0 || v->over.x + w > b->w ||
	        v->over.y + h > b->h)
		return -EAGAIN;
	size_t need = (size_t)w * h * sizeof(*v->over.kept);
	if (v->over.cap < need) {
		free(v->over.kept);
		v->over.kept = malloc(need);
		v->over.cap = v->over.kept ? need : 0;
		if (!v->over.kept)
			return -EAGAIN;
	}
	for (int i = 0; i < h; i++) {
		uint32_t *px = over_row(v, b, i);
		memcpy(v->over.kept + (size_t)i * w, px, (size_t)w * sizeof(*px));
		vscale_vuy_over(px, v->over.mask + (size_t)i * w, w);
	}
	return 0;
}

static void over_undo(struct video *v, const struct buf *b) {
	size_t w = v->over.mask ? (size_t)v->over.w : 0;
	for (int i = 0; w && i < v->over.h; i++)
		memcpy(over_row(v, b, i), v->over.kept + i * w, w * sizeof(uint32_t));
}

int video_frame_direct(struct video *v, uint32_t *seq,
        int (*send)(void *ctx, const void *px, int w, int h, bool vuy), void *ctx) {
	pthread_mutex_lock(&v->mu);
	if (!v->ready.px || v->seq == *seq || v->ready.w != v->view_w || v->ready.h != v->view_h) {
		pthread_mutex_unlock(&v->mu);
		return 0;
	}
	/* An RGB-only caller can borrow any converted picture. While changing
	   to VUY, composite the previous limited-range RGB frame as before. */
	if (v->want_vuy && !v->ready.vuy && !v->ready.full_range &&
	        v->vc->codec_id != AV_CODEC_ID_MSVIDEO1 &&
	        v->vc->codec_id != AV_CODEC_ID_MJPEG) {
		pthread_mutex_unlock(&v->mu);
		return -EAGAIN;
	}
	if (v->over.mask && !v->ready.vuy) {
		pthread_mutex_unlock(&v->mu);
		return -EAGAIN;
	}
	struct buf b = v->ready;
	uint32_t n = v->seq;
	v->lent = b.px;
	if (v->awaiting_ui)
		pthread_cond_broadcast(&v->cv);
#if VIDEO_TIMING
	unsigned segment = v->pt.active ? v->measure.segments : 0;
#endif
	pthread_mutex_unlock(&v->mu);
#if VIDEO_TIMING
	uint32_t start = segment ? play_now() : 0;
#endif
	int r = over_draw(v, &b);
	if (!r) {
		r = send(ctx, b.px, b.w, b.h, b.vuy);
		over_undo(v, &b);
	}
#if VIDEO_TIMING
	uint32_t elapsed = segment ? play_now() - start : 0;
#endif
	pthread_mutex_lock(&v->mu);
	v->lent = NULL;
#if VIDEO_TIMING
	if (segment && v->pt.active && segment == v->measure.segments)
		play_add(&v->pt, PT_DIRECT, elapsed);
#endif
	if (r >= 0)
		measure_frame(v, n, true, b.vuy);
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
	if (r < 0)
		return r;
	*seq = n;
	return 1;
}

void video_get_stats(struct video *v, struct video_stats *out) {
	pthread_mutex_lock(&v->mu);
	*out = v->stats;
	pthread_mutex_unlock(&v->mu);
}
