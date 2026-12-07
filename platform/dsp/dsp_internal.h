/* SPDX-License-Identifier: MIT */
/* Shared between the DSP manager's files. */
#pragma once

#include <stdbool.h>

#include <platform/dsp.h>

#include "personality.h"

/* Command IDs: the bsp's names (commands.h, bsp rom/dsp/0801.md); 36, 49 and 50 by number. */
enum {
	DSP_CMD_DCONF_AUX = 25,
	DSP_CMD_PW_DOWN = 31,
	DSP_CMD_READ_DSP = 33,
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
};

/* Shared word of the PCM buffer, D:D6DB, and the flag that hands a block over. */
#define DSP_PCM_BUFFER   0x6DBu
#define DSP_PCM_FLAG     (1u << 8)
#define DSP_PCM_IRQ_LINE 1u

const struct dsp_personality *dsp_current_personality(void);
void dsp_pcm_stats(struct dsp_pcm_stats *stats);
/* Attaches the block request interrupt. */
int dsp_pcm_init(void);

/*
 * Keeps the DSP running for a user (PCM output, a command): wakes it if it was powered down, and
 * dsp_power_down() refuses with -EBUSY until every hold is released.
 */
int dsp_power_hold(void);
void dsp_power_release(void);
