/* SPDX-License-Identifier: MIT */
/*
 * The DSP manager (doc/architecture.md section 6, "Audio"; decisions D12, D22, D23): boots the
 * stock startup stream the image carries (D12, D124), runs commands on the three pipes and plays
 * PCM. audiod is its user; the debug commands `fw89 tone` and `fw89 dsp-info` use it too.
 *
 * Functions return 0 or a negative errno. Not from interrupt context.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <platform/audio_route.h>
#include <platform/codec_filter.h>

#define DSP_PIPES       3
#define DSP_PIPE_PARAMS 27

/*
 * The three command pipes. Each pipe's command words are one slot with one owner at a time, from
 * the command until its reply is read: a thread (dsp_command*, served in turn) or the frame
 * interrupt (dsp_irq_*, which never waits and gets -EBUSY while a thread has the slot). So any
 * pipe may mix both, but a thread's command on a pipe the interrupt uses every frame delays it:
 * long commands go on DSP_PIPE_CONFIG.
 */
enum dsp_pipe {
	DSP_PIPE_RESERVED = 0, /* layer 1's frame interrupt (platform/gsm-l1), its set-up, and the
	                          manager's READ_DSP checks at boot and wake-up */
	DSP_PIPE_CONFIG = 1,   /* threads only: configuration and FW89's own DSP clients (FLAC, MIDI) */
	DSP_PIPE_PCM = 2,      /* PCM configuration (threads) and layer 1's cipher key (interrupt) */
};

#ifdef CONFIG_DEBUG_FEATURES
/* Optional STM timing of configuration-pipe commands 32–35 and 53–59.
 * One controller calls start (also resets), stop, then print. Thread only.
 * Times include preemption. Run and compare a control without start. */
void dsp_profile_start(void);
void dsp_profile_stop(void);
void dsp_profile_print(FILE *out);
#endif

struct dsp_pipe_stats {
	uint32_t sent;
	uint32_t rejected;
	uint32_t timeouts;
	uint32_t max_us; /* longest time to completion */
	uint32_t late;                /* flag cleared before the DSP took the command */
	uint16_t last_id, last_reply; /* the last rejected command and what word 0 held */
};

struct dsp_pcm_stats {
	uint32_t blocks;    /* blocks from the writer */
	uint32_t silence;   /* silence blocks sent at the start and the end */
	uint32_t underruns; /* requests answered with silence while playing */
	uint32_t requests;  /* DSP block requests */
	uint32_t pending;   /* requests left because the DSP hadn't taken the last block (flag 8) */
	uint32_t direct;    /* blocks the DSP filled from its own FIFO (direct output) */
	uint32_t direct_max_us; /* longest time from a request to the DSP's answer */
	uint16_t direct_gain;   /* the last gain given to the DSP, Q14 (0x4000: unity) */
	uint32_t taken;         /* blocks taken back before the DSP asked for them */
	uint32_t low;           /* fewest blocks queued at a request since dsp_pcm_low_reset(), once the
	                         * ring was full; UINT32_MAX: none yet */
};

/* Why the DSP was taken for hung (D123). */
enum dsp_restart_reason {
	DSP_RESTART_NONE,
	DSP_RESTART_TIMEOUTS, /* DSP_HANG_TIMEOUTS commands in a row unanswered */
	DSP_RESTART_IRQ,      /* a command from the frame interrupt unanswered that many timeouts long */
	DSP_RESTART_WAKE,     /* no answer after the clock came back on */
	DSP_RESTART_IDLE,     /* IDLE unanswered */
};

#define DSP_HANG_TIMEOUTS 3u

struct dsp_info {
	int state; /* 0 running, else the boot error (negative errno) */
	bool powered_down;
	bool gated;           /* powered down without the DSP stopping by itself */
	bool held;            /* somebody needs it running */
	uint32_t free_ms;     /* since the last one ended */
	bool hung;            /* taken for hung, restarted at the next hold or command */
	uint32_t hangs;
	uint32_t restarts;    /* hangs recovered by booting the stream again */
	enum dsp_restart_reason reason; /* of the last hang */
	uint16_t mask;        /* mask ROM ID read at reset */
	uint16_t stream_mask; /* the mask the stock index names */
	uint32_t stream_bytes;
	uint32_t stream_from; /* stock firmware address the stream was copied from */
	uint16_t records;
	uint32_t words;
	uint8_t sha256[32];
	bool sha256_accepted;
	uint32_t boot_us;
	const char *personality;
	unsigned int volume; /* the personality's starting step */
	struct dsp_pipe_stats pipes[DSP_PIPES];
	struct dsp_pcm_stats pcm;
};

/*
 * Boots the DSP: reads the stock stream, checks the mask ID and the stream's hash against the
 * board's list, sends it and waits for the stream to answer. On failure logs one line naming the
 * reason and leaves the DSP stopped; later calls return the same error.
 */
int dsp_init(void);
void dsp_get_info(struct dsp_info *info);

/*
 * Sends a command on a pipe and waits for it to complete. *reply gets pipe word 0 (−id when
 * accepted). Returns -EIO when the DSP rejected it, -ETIMEDOUT when it didn't answer.
 * Callers of one pipe are served in turn. A powered-down DSP is woken first and kept awake until
 * the command completes.
 */
int dsp_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n);
/* Layer 1 setup and shutdown, in a thread. IDLE shares the DSP with the PCM player. */
int dsp_l1_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n);
/* The same, also copying back the first n_out parameter words (the reply data). */
int dsp_command_reply(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n,
        uint16_t *out, size_t n_out);

/*
 * Layer 1's commands (doc/architecture.md section 6) go out from the frame interrupt without
 * waiting: dsp_irq_send() writes the command and pulses the interrupt, dsp_irq_pending() tells
 * whether the DSP took it and dsp_irq_reply() reads its answer. The DSP must be awake for the
 * whole session: hold it with dsp_power_hold(). A busy slot (the interrupt's own command not yet
 * answered, or a thread's command in it: dsp_irq_pending() is true for both) is -EBUSY, and the
 * caller tries again later. The reply stays readable after a thread has used the slot.
 */
int dsp_irq_send(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n);
bool dsp_irq_pending(enum dsp_pipe pipe);
/* 0 once the DSP took the command (−id in the pipe), -EIO if it refused it, -EBUSY if pending. */
int dsp_irq_reply(enum dsp_pipe pipe);

/*
 * Stock DSP work that uses the XRAM FW89's own DSP code works in (doc/hw/dsp-memory-map.md fact
 * 26: a traffic channel), marked by its owner from any context, claim before its first command.
 * Meanwhile FW89's DSP decoders leave frames to the ARM's, and a frame they were decoding when a
 * claim came is decoded again on the ARM. Claims count.
 */
void dsp_xram_claim(void);
void dsp_xram_release(void);

/*
 * Stock DSP work that uses the shared words FW89's own DSP code stages its data in (0x380-0x55F:
 * the packet channel's records, doc/hw/gsm-l1-dsp.md facts 38 and 41, doc/hw/dsp-memory-map.md
 * fact 28). Claimed by its owner from any context before it writes there; from then on FW89's
 * DSP code sends no more commands that use the words, and its frames go to the ARM's decoders.
 * The owner writes the words only once dsp_staging_busy() is false (a command sent before the
 * claim is still running otherwise). Claims count.
 */
void dsp_staging_claim(void);
void dsp_staging_release(void);
bool dsp_staging_busy(void);

/* Debug access to the DSP's memories (READ_DSP, READ_PROG, WRITE_DSP): D-space or P-space words. */
int dsp_mem_read(bool prog, uint16_t address, uint16_t *out, size_t n);
int dsp_mem_write(uint16_t address, const uint16_t *in, size_t n);

/* Idles the DSP and stops its clock: -EBUSY while PCM plays or somebody holds it. The next hold or
   dsp_wake() brings it back as it was. */
int dsp_power_down(void);
int dsp_wake(void);

/*
 * Hang recovery (D123). A DSP that leaves DSP_HANG_TIMEOUTS commands in a row unanswered, leaves
 * the frame interrupt's command unanswered as long, doesn't answer after its clock comes back on
 * or doesn't answer IDLE is taken for hung: two log lines say why and what was running, the
 * commands fail at once (-EIO; the interrupt's -EBUSY) and the next hold or command boots the
 * stream again (reset, records, BRANCH) instead. What anybody set up on the DSP before is gone
 * then; the holds stay counted. FW89's codecs and the PCM player set themselves up again.
 *
 * The other DSP user, layer 1, is told through fn:
 *   DSP_EVENT_HUNG       at the hang, from any context (also the frame interrupt): no waiting,
 *                        no DSP calls; at most a note for a thread.
 *   DSP_EVENT_RESTARTED  after the boot, in the thread whose hold or command booted it, no DSP
 *                        lock held: layer 1 restarts its session (its set-up commands, its
 *                        claims), and a call it carried is lost.
 *   DSP_EVENT_DEAD       the boot failed: the DSP stays off (dsp_get_info().state < 0).
 * One subscriber; NULL removes it.
 */
enum dsp_restart_event { DSP_EVENT_HUNG, DSP_EVENT_RESTARTED, DSP_EVENT_DEAD };
void dsp_on_restart(void (*fn)(void *ctx, enum dsp_restart_event event,
                            enum dsp_restart_reason why),
        void *ctx);
/* For a user the DSP stopped asking or answering: pings it, and a hung one is restarted. 0 when it
 * answers (again), else a negative errno. Thread, no DSP lock held. */
int dsp_check(void);
bool dsp_is_hung(void); /* until its restart. Any context */
const char *dsp_restart_reason_name(enum dsp_restart_reason why);
/* Debug images: the DSP stops answering (interrupts off in a loop in its idle loop), for the
   recovery's test. */
int dsp_debug_hang(void);
/* Debug images on SGOLD: FW89's PCM recorder gives no frame, for the fallback's test. */
void dsp_debug_mic_mute(bool on);
/*
 * Before dsp_init(): gates the clock of the DSP nobody booted, the stock's idle state
 * (doc/hw/dsp-boot.md fact 13), for charge-only mode. dsp_init() clocks it again. -EBUSY once
 * dsp_init() ran, -ENOTSUP where FW89 doesn't gate the DSP clock (PMB8875).
 */
int dsp_park(void);
/*
 * Keeps the DSP awake across several commands or a session: each hold pairs with a release, and
 * a held DSP is not powered down in between (so its state survives). -ENODEV before dsp_init(). On
 * SGOLD the hold boots the DSP too, and the last release stops it at once.
 */
int dsp_power_hold(void);
void dsp_power_release(void);
/* At most one hold, layer 1's own: sound, a codec or a command in flight has another. Any context. */
bool dsp_l1_alone(void);
/* SGOLD, frame interrupt: layer 1 leaves the DSP alone until its next command, which ends the rest. Its hold
 * then doesn't keep the clock on (doc/hw/sgold-s66-dsp.md "The DSP's clock"). True while that is off. */
bool dsp_l1_rest(bool rest);

/* PCM output. Rates 16000, 22050, 24000, 32000, 44100 and 48000 (D22, D108); 1 or 2 channels, stereo interleaved with the
 * left channel first. -ENOTSUP if the personality has no graph for the combination. */
struct dsp_pcm_config {
	unsigned int rate;
	unsigned int channels;
	enum audio_output output;
	unsigned int volume; /* AUDIO_VOLUME_MUTE .. AUDIO_VOLUME_STEPS */
	/* Blocks queued ahead of the DSP, 4 (also for 0) to DSP_PCM_DEPTH_MAX: 32 blocks are 232 ms of
	 * 44.1 kHz stereo, a stock buffer (doc/hw/stock-playback.md). Fewer keep the delay short. */
	unsigned int depth;
};
#define DSP_PCM_DEPTH_MAX 32u

/* Configures the DSP and the analogue path; playback starts with the first full block. */
int dsp_pcm_start(const struct dsp_pcm_config *config);
/* Samples per block (the DSP's buffer length in 16-bit words). */
size_t dsp_pcm_block_words(void);
/*
 * Queues n 16-bit samples (interleaved when stereo), waiting while the ring is full.
 * -ETIMEDOUT if the DSP stops asking for blocks.
 */
int dsp_pcm_write(const int16_t *samples, size_t n);
/* Samples written that the DSP hasn't asked for yet. */
size_t dsp_pcm_queued(void);
/* Takes back up to max of them, the newest first and in whole blocks, except the two next ones:
 * a pause, a seek or another volume is then heard at once although the ring is deep. Returns how
 * many. The writer's own thread calls it. */
size_t dsp_pcm_take_back(size_t max);
void dsp_pcm_low_reset(void);
int dsp_pcm_volume(unsigned int step);
/*
 * Direct output (doc/mp3-dsp.md "Direct output"): after dsp_pcm_start() and before any write,
 * the DSP plays MP3 granules or AAC-LC frames it synthesizes itself, with channels (1 or 2) of
 * its own, at Q15 gain (32768: unity; the PMIC step stays dsp_pcm_volume()'s). Each granule
 * plays frames [head, head + frames) of its job's output; a NULL job plays frames of silence, or
 * with again frames of the last job's output (an AAC frame's second half). A granule waits while
 * the DSP's FIFO is full. Errors: the DSP can't run the job (-ENOTSUP, or the synthesis
 * stopped); the stream then only stops.
 */
/* FW89's synthesis jobs on the DSP (dsp_mp3_granule(), dsp_aac_frame() below). */
enum dsp_synth { DSP_SYNTH_MP3, DSP_SYNTH_AAC, DSP_SYNTHS };
struct dsp_direct_granule {
	enum dsp_synth codec;
	uint16_t *job;
	size_t words;
	unsigned int head, frames;
	bool again;
	bool flac; /* append the FLAC group already in the job buffer */
};
/* After direct start, before any samples. Five Q13 taps per band, feedback negated. */
int dsp_pcm_direct_eq(const int16_t *taps, unsigned bands);
int dsp_pcm_direct_start(unsigned int channels, uint16_t gain);
int dsp_pcm_direct_granule(const struct dsp_direct_granule *g, unsigned *cookie);
int dsp_pcm_direct_gain(uint16_t gain);
/* Switches the running stream from direct output to dsp_pcm_write() without stopping it: what the
 * FIFO holds plays out first. -EBUSY before the player has started. */
int dsp_pcm_direct_end(void);
/* Whether granules can run now: false while a traffic channel holds the XRAM or a packet channel
 * the staging words they go through (doc/hw/dsp-memory-map.md facts 26 and 28). */
bool dsp_pcm_direct_ready(void);

/* Matching-rate synthesis to SBC. One granule plus up to 127 buffered
 * frames yields at most five complete 128-pair stereo frames. Returns
 * band words, or a negative error. Stop with NULL to discard the tail. */
#define DSP_BT_BANDS 1280
int dsp_pcm_bt_start(unsigned channels, uint16_t gain);
int dsp_pcm_bt_granule(const struct dsp_direct_granule *g, unsigned *cookie, int16_t *bands);
int dsp_pcm_bt_stop(int16_t *bands);
/* The frames of the granules before the last failure, or so far, that gave no subbands yet. They
 * are dropped, so that dsp_pcm_bt_stop() has none left. */
size_t dsp_pcm_bt_left(void);
/* Plays out what is queued, then silence, and stops (the stock stop sequence). */
int dsp_pcm_stop(void);
/* Stops the stream for good (switch-off): a later dsp_pcm_start() returns -ESHUTDOWN. Safe while
 * another thread is writing. */
int dsp_pcm_shutdown(void);
bool dsp_pcm_running(void);
/* The volume step playback runs at, 0 when stopped. */
unsigned int dsp_pcm_step(void);

/*
 * The microphone (platform/dsp/mic.c): on SGOLD2 mono PCM from the stock's PCM recorder at the converter's
 * own rate (doc/hw/dsp-audio-el71.md, "Microphone"). One user at a time (-EBUSY); the routing
 * script's record request, so not during a call (-EBUSY). The DSP hands over 1280 samples at a
 * time, 80 ms at 16 kHz. dsp_mic_read() waits up to timeout_ms for the next ones: up to cap
 * samples of one such block (the count is returned) and how long ago the last of them was
 * recorded; -EIO after a DSP restart (D123).
 */
#define DSP_MIC_NARROW 8000u
#define DSP_MIC_WIDE   16000u
struct dsp_mic_stats { /* of the current or last recording */
	uint32_t starts, rate;
	uint32_t blocks;                   /* that the DSP handed over */
	uint32_t late;                     /* of them, those that came a lost frame too late */
	uint32_t lost;                     /* of them, those the reader left no room for */
	uint32_t timeouts;                 /* reads without a block */
	uint32_t min_step_us, max_step_us; /* between two blocks */
	uint32_t max_copy_us;              /* the longest copy, in the interrupt */
};
/* AUDIO_HEADSET: the plugged headset's microphone, else the phone's own. */
int dsp_mic_start(unsigned int rate, enum audio_output input);
int dsp_mic_read(int16_t *pcm, size_t cap, uint32_t *age_us, unsigned int timeout_ms);
/* SGOLD, whose PCM recorder is a routine of FW89's own in the DSP (platform/dsp/sgold_mic.c), has the mask
 * ROM's AMR recorder too: dsp_mic_start(DSP_MIC_AMR), then one frame of 20 ms of 8 kHz sound at a time, its
 * bytes as in an .amr file from the header on. The number of words or an error as above. */
#define DSP_MIC_AMR         1u
#define DSP_MIC_AMR_WORDS   17u
#define DSP_MIC_AMR_SAMPLES 160u
int dsp_mic_read_amr(uint16_t frame[DSP_MIC_AMR_WORDS], uint32_t *age_us, unsigned int timeout_ms);
int dsp_mic_stop(void);
void dsp_mic_get_stats(struct dsp_mic_stats *out);

/*
 * MIDI on the DSP's wavetable synth, as the stock plays it (doc/hw/dsp-midi.md). The instrument
 * bank is the image's own copy, bundled from the fullflash (RAM payloads too). lib/midi turns files
 * into frames; this sends them. MIDI and PCM share the DSP's audio path and request interrupt, so
 * one of them plays at a time (-EBUSY).
 */
#define DSP_MIDI_FRAME_WORDS 256 /* 4 lanes of 64 words, one lane per 5 ms */

struct dsp_midi_bank {
	const uint16_t *table; /* the instrument table, read by the ARM only */
	size_t table_words;
	const uint16_t *waves; /* the wave data, downloaded to the DSP at each start */
	size_t wave_words;
	uintptr_t at; /* where the table was found */
	bool stock;   /* the stock firmware's bank (its SHA-256) */
	const uint8_t *drum_pans; /* of the keys 35-81; NULL: none in the image */
};

/* The bundled bank, looked up at the first call and kept, as is its absence (-ENOENT). */
int dsp_midi_bank(struct dsp_midi_bank *bank);
/* Configures the synth, downloads the waves and starts with frame as the first 20 ms. */
int dsp_midi_start(enum audio_output output, unsigned int volume, const uint16_t *frame);
/* Queues the next frame, waiting while eight are queued. -ETIMEDOUT if the DSP stops asking. */
int dsp_midi_write(const uint16_t *frame);
int dsp_midi_volume(unsigned int step);
/* Silences every voice (the stock's five voices-off frames) and stops (the stock stop). */
int dsp_midi_stop(void);
bool dsp_midi_running(void);

/*
 * FW89's FLAC decoder on the DSP (doc/audiod-decoders.md "FLAC on the DSP"): the subframes of one
 * frame, which the caller has found and CRC-checked, to 16-bit PCM the way dr_flac converts it.
 * Only on boards whose personality allows FW89 DSP code (the EL71 and E71); the code is loaded at
 * boot and after each wake-up that resets the DSP.
 */
struct dsp_flac_frame {
	const uint8_t *data; /* the whole frame, from the sync code to the CRC-16 */
	uint32_t len;
	uint16_t header_len; /* bytes before the first subframe */
	uint16_t blocksize;
	uint8_t assignment; /* channel assignment code: 0 mono, 1 stereo, 8-10 decorrelated stereo */
	uint8_t channels;
	uint8_t bps; /* 4..16 */
};

/* Frames longer than this go to the ARM decoder. */
#define DSP_FLAC_MAX_FRAME 19192u

struct dsp_flac_stats {
	uint32_t direct; /* complete frames without ARM PCM readback */
	uint32_t frames;  /* decoded on the DSP */
	uint32_t refused; /* not taken (too long, unsupported) or failed on the DSP */
	uint32_t slices;  /* FLAC_RUN commands */
	uint64_t samples; /* PCM samples delivered, channels counted */
	uint64_t busy_us; /* time in dsp_flac_decode() */
	uint64_t wait_us; /* of which in FLAC_RUN commands, asleep until the DSP is done */
	uint32_t max_slice_us; /* longest wait for one group of FLAC_RUN commands */
};

bool dsp_flac_available(void);
/* Decodes one frame into pcm (blocksize * channels samples): the frame count, or a negative
 * errno (-ENOTSUP for what the DSP code doesn't take); the caller decodes the frame itself then. */
typedef int (*dsp_flac_sink)(void *ctx, unsigned head, unsigned frames);
long dsp_flac_direct(const struct dsp_flac_frame *f, unsigned skip, dsp_flac_sink sink, void *ctx);
long dsp_flac_decode(const struct dsp_flac_frame *f, int16_t *pcm);
void dsp_flac_get_stats(struct dsp_flac_stats *out, bool reset);
/* Reads the loaded code back: the number of words that differ from it, or a negative errno. */
long dsp_flac_check_code(void);

/*
 * MP3 and AAC-LC synthesis on the DSP (doc/mp3-dsp.md, doc/aac-dsp.md): runs one granule's or
 * frame's job (the decoder's audiod/mp3_synth.h or audiod/aac_synth.h) and reads back its samples
 * words of PCM. The driver sets bit 0 of job[0] when the DSP's synthesis state starts afresh.
 * *cookie ties that state to one stream: 0 starts a new one, and the call stores the value to
 * pass next. Negative errno: the job didn't run (-ENOTSUP while a traffic channel or the packet
 * mode holds the DSP's memory). job NULL: only whether a job would run now, 0 or -ENOTSUP.
 * slices counts the transfers; wait_us and max_slice_us time the jobs on the DSP.
 */
struct dsp_synth_stats {
	uint32_t granules, fallback, errors, slices; /* granules: jobs (AAC: frames) */
	uint32_t readback, direct; /* jobs whose PCM came back to the ARM, or went to direct output */
	uint64_t busy_us, wait_us;
	uint32_t max_slice_us;
	uint32_t retries; /* rejected commands repeated (doc/mp3-dsp.md "Rejected commands") */
};
bool dsp_synth_available(enum dsp_synth c);
bool dsp_mp3_available(void);
int dsp_mp3_granule(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned *cookie);
void dsp_mp3_get_stats(struct dsp_synth_stats *out, bool reset);
bool dsp_aac_available(void);
int dsp_aac_frame(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned *cookie);
void dsp_aac_get_stats(struct dsp_synth_stats *out, bool reset);

/* Interleaved stereo: 128 new sample pairs and the preceding 72 pairs.
 * Initialize cookie to zero for a new stream or discontinuity.
 * Returns false for ARM fallback. Output is two planes of 128 subbands. */
bool dsp_sbc_analyze(const int16_t *pcm, const int16_t *history,
                     int16_t *bands, unsigned *cookie);

void dsp_codec_filters_enable(bool enabled);

/* Per-channel upsampling, 2..6 phases of 64 taps. in includes 63 samples
 * of history before count new samples. Return the input count completed,
 * so the caller can resume on the ARM at the next whole phase group. */
struct dsp_fir_stats {
	uint32_t samples, fallback, errors, slices;
	uint32_t pitch_nb, pitch_wb, aac_corr; /* successful subframes and TNS vectors */
	uint64_t busy_us;
};
unsigned dsp_fir_upsample(const int16_t *taps, unsigned phases, const int16_t *in,
        unsigned count, int16_t *out, unsigned stride);
void dsp_fir_get_stats(struct dsp_fir_stats *out);

/* Elapsed time for admitted jobs. Busy counts immediate ARM fallbacks. */
struct dsp_sbc_stats {
	uint32_t frames, fallback, errors, max_us, reused, busy;
	uint64_t elapsed_us;
};
void dsp_sbc_get_stats(struct dsp_sbc_stats *out);
