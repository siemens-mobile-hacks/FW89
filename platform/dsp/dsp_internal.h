/* SPDX-License-Identifier: MIT */
/* Shared between the DSP manager's files. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/os.h>

#include <platform/dsp.h>

#include "personality.h"

/* Command IDs: the bsp's names (commands.h, bsp rom/dsp/0801.md); 36, 49 and 50 by number. */
enum {
	DSP_CMD_IDLE = 14,
	DSP_CMD_DCONF_AUX = 25,
	DSP_CMD_MIDI_WAVES = 28, /* a chunk of the synth's wave data (doc/hw/dsp-midi.md fact 4) */
	DSP_CMD_PW_DOWN = 31,
	DSP_CMD_WRITE_DSP = 32,
	DSP_CMD_READ_DSP = 33,
	DSP_CMD_WRITE_PROG = 34,
	DSP_CMD_READ_PROG = 35,
	DSP_CMD_36 = 36,
	DSP_CMD_DCONF_2S = 37,
	DSP_CMD_DSET_VOL = 40,
	DSP_CMD_DSET_SCAL = 41,
	DSP_CMD_DSET_MIC_MODE = 42,
	DSP_CMD_DCONF_JTAB = 43,
	DSP_CMD_DCONF_LIB = 44,
	DSP_CMD_DCONF_PCMA = 45,
	DSP_CMD_49 = 49,
	DSP_CMD_50 = 50,
	/* FW89's own (dsp/flac/flac.asm) */
	DSP_CMD_FLAC_FRAME = 53,
	DSP_CMD_FLAC_RUN = 54,
	DSP_CMD_FIR = 57,
};

/* Shared word of the PCM buffer, D:D6DB, and the flag that hands a block over. */
#define DSP_PCM_BUFFER   0x6DBu
#define DSP_PCM_FLAG     (1u << 8)
#define DSP_PCM_IRQ_LINE 1u

const struct dsp_personality *dsp_current_personality(void);

/* A command, logged when it fails (pcm.c; midi.c and routing.c use it too). */
int dsp_audio_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n);

/* midi.c: the request interrupt is the synth's while MIDI plays (true: handled). */
bool dsp_midi_request(void);
/* mic.c: INT_TOMCU3 is the PCM recorder's while the microphone runs (true: handled). */
bool dsp_mic_request(void);
int dsp_midi_init(void);
/* Stops MIDI for good (switch-off, with dsp_pcm_shutdown()). */
int dsp_midi_shutdown(void);
void dsp_pcm_stats(struct dsp_pcm_stats *stats);
/* Attaches the block request interrupt. */
int dsp_pcm_init(void);

/*
 * Keeps the DSP running for a user (PCM output, a command): wakes it if it was powered down, and
 * dsp_power_down() refuses with -EBUSY until every hold is released.
 */
int dsp_power_hold(void);
void dsp_power_release(void);

/* Hang recovery (D123): restarts so far. Users that keep state on the DSP compare it with the
 * count they set it up at. */
uint32_t dsp_restart_count(void);
/* For a writer the DSP stopped asking: pings it on the reserved pipe, and a hung one is restarted.
 * 0 when it answers (again), else a negative errno. Thread, no DSP lock held. */
int dsp_check(void);

/*
 * A command without the power hold, which the caller has. done: see pipe_send_ex() in
 * manager.c.
 */
int dsp_pipe_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n,
        uint16_t *out, size_t n_out, hal_sem_t *done);

/* The number of dsp_xram_claim() calls since boot; *claimed: one is held now. */
uint32_t dsp_xram_epoch(bool *claimed);

/* Around each command of FW89's DSP code that uses the staging words, from writing them to
 * reading the reply: false (nothing to leave) while dsp_staging_claim() holds them. */
bool dsp_staging_enter(void);
void dsp_staging_leave(void);

/* FW89's DSP FLAC decoder (flac.c): set-up once the DSP runs (-ENOTSUP when the personality
 * doesn't take FW89 code), and loading its code after each boot or reset; the latter with the
 * power lock held. */
int dsp_flac_init(void);
void dsp_flac_load(void);

/* Shared by FW89's DSP codecs: all use INT_TOMCU2 and the same XRAM. Boot and wake invalidate
 * the synthesis worker, tables and state. */
extern hal_mutex_t dsp_codec_lock;
extern hal_sem_t dsp_codec_done;
int dsp_write_prog(uint16_t address, const uint16_t *data, size_t n);
/* P:1A5E..1E85 holds one program at a time. Hold the codec lock and power,
 * publish NONE before the first write and the owner only after all writes
 * succeed. During boot/reset the power lock excludes codec users. */
enum dsp_overlay { DSP_OVERLAY_NONE, DSP_OVERLAY_FLAC, DSP_OVERLAY_MP3, DSP_OVERLAY_AAC };
bool dsp_overlay_resident(enum dsp_overlay id);
void dsp_overlay_replace(enum dsp_overlay id);
/* reset: a DSP boot, the worker and every codec's tables are gone; else FLAC's XRAM was used. */
void dsp_synth_invalidate(bool reset);
/* Direct output (pcm.c, doc/mp3-dsp.md): the worker appends job PCM words [from, from + count)
 * to its FIFO (count zeros for a NULL job, with again count words of the last job's PCM) and
 * answers block requests from it with INT_TOMCU3. */
#define DSP_DIRECT_IRQ_LINE 3u
/* Whether a job of c (DSP_SYNTHS: any codec) can run now: no traffic channel holds the XRAM and
 * no packet channel the staging words. */
bool dsp_synth_direct_ready(enum dsp_synth c);
/* The packet channel holds the staging words (dsp_staging_claim()). */
bool dsp_staging_claimed(void);
int dsp_synth_flac_append(unsigned from, unsigned count);
int dsp_synth_direct_begin(unsigned channels, uint16_t gain);
/* A command, so the DSP's idle loop runs the worker. The second one is for dsp_sbc_block()'s
 * request, which has the codec lock, power and staging words. */
int dsp_synth_direct_poke(void);
int dsp_synth_direct_poke_held(void);
/* The subbands of one block request (fir.c, dsp/sbc/block.asm): the worker analyzes one or two
 * frames of 128 stereo samples before it answers. request makes the block request and waits for its
 * answer. bands: 256 words a frame. cookie: 0 at the start of a stream. */
int dsp_sbc_block(unsigned frames, int (*request)(void *), void *arg, int16_t *bands,
        unsigned *cookie);
int dsp_synth_direct_job(enum dsp_synth c, uint16_t *job, size_t words, unsigned from,
        unsigned count, bool again, unsigned *cookie);
/* FLAC's XRAM holds part of the FIFO: its jobs wait for the ARM meanwhile. */
bool dsp_pcm_direct_active(void);
void dsp_fir_reset(void);
void dsp_filter_invalidate(void);
int dsp_synth_eq(const int16_t *taps, unsigned bands);
/* The IRQ handler tries another command, posting the completion semaphore
 * when the group ends. Submit with the codec lock, power and staging held.
 * All count commands share an ID and take width consecutive parameter words.
 * Each command writes its results to a separate part of the staging area. */
bool dsp_codec_next(void);
int dsp_codec_group(uint16_t id, const uint16_t *params, unsigned width, unsigned count);
/* FLAC repeats one continuation until a refill, drain or frame boundary.
 * The thread reads the final reply and accounts for all issued commands. */
bool dsp_flac_continue(unsigned base, unsigned channels, bool last);
int dsp_flac_group(const uint16_t *params, uint16_t *reply, unsigned channels, unsigned *issued);
bool dsp_codecs_ready(void);
/* Codec lock held: after a restart (D123) the codecs' code, tables and failure latches are
 * forgotten, and set up again at their next use. stale: a restart came since. */
void dsp_codecs_sync(void);
bool dsp_codecs_stale(void);
