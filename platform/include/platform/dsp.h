/* SPDX-License-Identifier: MIT */
/*
 * The DSP manager (doc/architecture.md section 6, "Audio"; decisions D12, D22, D23): boots the
 * stock startup stream from FW89's stock region, runs commands on the three pipes and plays
 * PCM. audiod (T5.2) is its user; the debug commands `fw89 tone` and `fw89 dsp-info` use it too.
 *
 * Functions return 0 or a negative errno. Not from interrupt context.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <platform/audio_route.h>

#define DSP_PIPES       3
#define DSP_PIPE_PARAMS 27

/* What the architecture gives each pipe. */
enum dsp_pipe {
	DSP_PIPE_RESERVED = 0, /* the stock code's own use: layer 1's (platform/gsm-l1) and FW89's READ_DSP checks and decoders */
	DSP_PIPE_CONFIG = 1,
	DSP_PIPE_PCM = 2,
};

struct dsp_pipe_stats {
	uint32_t sent;
	uint32_t rejected;
	uint32_t timeouts;
	uint32_t max_us; /* longest time to completion */
};

struct dsp_pcm_stats {
	uint32_t blocks;    /* blocks from the writer */
	uint32_t silence;   /* silence blocks sent at the start and the end */
	uint32_t underruns; /* requests answered with silence while playing */
	uint32_t requests;  /* DSP block requests */
};

struct dsp_info {
	int state; /* 0 running, else the boot error (negative errno) */
	bool powered_down;
	bool gated;           /* powered down by clock gating (PW_DOWN refused) */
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
/* The same, also copying back the first n_out parameter words (the reply data). */
int dsp_command_reply(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n,
        uint16_t *out, size_t n_out);

/*
 * Layer 1's commands (doc/architecture.md section 6) go out from the frame interrupt without
 * waiting: dsp_irq_send() writes the command and pulses the interrupt, dsp_irq_pending() tells
 * whether the DSP took it and dsp_irq_reply() reads its answer. The DSP must be awake for the
 * whole session: hold it with dsp_power_hold(). Pipe 0 is layer 1's alone; pipe 2 is shared with
 * the PCM configuration, so a busy pipe is -EBUSY and the caller tries again later.
 */
int dsp_irq_send(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n);
bool dsp_irq_pending(enum dsp_pipe pipe);
/* 0 once the DSP took the command (−id in the pipe), -EIO if it refused it, -EBUSY if pending. */
int dsp_irq_reply(enum dsp_pipe pipe);

/* Standby power-down (PW_DOWN, or the clock gated when PW_DOWN is refused) when no playback
   runs: -EBUSY while PCM plays or a command is in progress. The wake-up (reset, FAST, BRANCH). */
int dsp_power_down(void);
int dsp_wake(void);
/*
 * Keeps the DSP awake across several commands or a session: each hold pairs with a release, and
 * a held DSP is not powered down in between (so its state survives). -ENODEV before dsp_init().
 */
int dsp_power_hold(void);
void dsp_power_release(void);

/* PCM output. Rates 32000, 44100 and 48000 (D22); 1 or 2 channels, stereo interleaved with the
 * left channel first. -ENOTSUP if the personality has no graph for the combination. */
struct dsp_pcm_config {
	unsigned int rate;
	unsigned int channels;
	enum audio_output output;
	unsigned int volume; /* AUDIO_VOLUME_MUTE .. AUDIO_VOLUME_STEPS */
};

/* Configures the DSP and the analogue path; playback starts with the first full block. */
int dsp_pcm_start(const struct dsp_pcm_config *config);
/* Samples per block (the DSP's buffer length in 16-bit words). */
size_t dsp_pcm_block_words(void);
/*
 * Queues n 16-bit samples (interleaved when stereo), waiting while both buffers are full.
 * -ETIMEDOUT if the DSP stops asking for blocks.
 */
int dsp_pcm_write(const int16_t *samples, size_t n);
int dsp_pcm_volume(unsigned int step);
/* Plays out what is queued, then silence, and stops (the stock stop sequence). */
int dsp_pcm_stop(void);
/* Stops the stream for good (switch-off): a later dsp_pcm_start() returns -ESHUTDOWN. Safe while
 * another thread is writing. */
int dsp_pcm_shutdown(void);
bool dsp_pcm_running(void);
/* The volume step playback runs at, 0 when stopped. */
unsigned int dsp_pcm_step(void);

/*
 * FW89's FLAC decoder on the DSP (doc/audiod-decoders.md "FLAC on the DSP"): the subframes of one
 * frame, which the caller has found and CRC-checked, to 16-bit PCM the way dr_flac converts it.
 * Only on boards whose personality allows FW89 DSP code (the EL71); the code is loaded at boot and
 * after each wake-up that resets the DSP.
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
	uint32_t frames;  /* decoded on the DSP */
	uint32_t refused; /* not taken (too long, unsupported) or failed on the DSP */
	uint32_t slices;  /* FLAC_RUN commands */
	uint64_t samples; /* PCM samples delivered, channels counted */
	uint64_t busy_us; /* time in dsp_flac_decode() */
	uint64_t wait_us; /* of which in FLAC_RUN commands, asleep until the DSP is done */
	uint32_t max_slice_us;
};

bool dsp_flac_available(void);
/* Decodes one frame into pcm (blocksize * channels samples): the frame count, or a negative
 * errno (-ENOTSUP for what the DSP code doesn't take); the caller decodes the frame itself then. */
long dsp_flac_decode(const struct dsp_flac_frame *f, int16_t *pcm);
void dsp_flac_get_stats(struct dsp_flac_stats *out, bool reset);
