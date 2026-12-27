/* SPDX-License-Identifier: MIT */
/* What the microphone's shared part (mic.c) needs from a DSP family. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <platform/dsp.h>

struct mic_port {
	uint16_t flag;                 /* the COM flag of a finished block */
	unsigned int buffer, words;    /* the block in shared RAM */
	unsigned int samples, late_us; /* it stands for, and how late one is after a lost frame */
	unsigned int rate;             /* of the samples; 0: the one dsp_mic_start() was given */
	unsigned int blocks;           /* in the ring */
	uint16_t *ring;                /* blocks x words */
	uint64_t *time;                /* each one's interrupt: its last sample's time */
};
extern const struct mic_port *mic_port;

/* A finished block: its shared word, how many younger ones wait and how many before it are gone. */
struct mic_block {
	unsigned int at, younger, lost;
};
/* The interrupt takes blocks until it returns false; mic_port_taken() gives each one back. */
bool mic_port_block(struct mic_block *b);
void mic_port_taken(void);

/* Chooses mic_port for what dsp_mic_start() was asked for; false: not on this DSP. */
bool mic_port_rate(unsigned int rate);
/* Keeps the DSP awake for a recording. */
int mic_port_hold(void);
void mic_port_release(void);
/* The way from the microphone; mic_port_stop() closes it, also after a failure. */
int mic_port_route(unsigned int rate, enum audio_output input);
int mic_port_start(void);
/* command false: the recorder never ran or the DSP was restarted. */
void mic_port_stop(bool command);

/* Up to cap words of one block, as dsp_mic_read(). */
int mic_read(uint16_t *words, size_t cap, uint32_t *age_us, unsigned int timeout_ms);
