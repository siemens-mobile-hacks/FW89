/* SPDX-License-Identifier: MIT */
/*
 * SGOLD2's microphone: the stock's PCM recorder (doc/hw/dsp-audio-el71.md, "Microphone"). The
 * routing script's sound-recorder request powers the uplink, VM_CMD mode 0x0010 starts the mask
 * ROM's recorder, which collects eight 160-sample frames, copies them to D:D6DB and sets COM flag 6;
 * at 16 kHz the next frame comes after 10 ms. The samples are the converter's own, 8 or 16 kHz.
 */
#include <errno.h>

#include <hal/dsp.h>
#include <platform/audio_route.h>

#include "dsp_internal.h"
#include "mic_internal.h"

#define VM_PCM_REC 0x0010u
#define VM_WORDS   1280u
#define BLOCKS     3u /* 240 ms at 16 kHz for a reader that is held up */

static uint16_t ring[BLOCKS * VM_WORDS];
static uint64_t times[BLOCKS];

static const struct mic_port port = {.flag = 1u << 6, .buffer = DSP_PCM_BUFFER, .words = VM_WORDS,
        .samples = VM_WORDS, .late_us = 6000, .blocks = BLOCKS, .ring = ring, .time = times};
const struct mic_port *mic_port = &port;

static int vm_command(uint16_t mode) {
	const uint16_t words[7] = {mode, 0x7FFF, 0, 0, 0, 0, 0};
	return dsp_audio_command(DSP_PIPE_PCM, DSP_CMD_DCONF_AUX, words, 7);
}

bool mic_port_rate(unsigned int rate) {
	return rate == DSP_MIC_NARROW || rate == DSP_MIC_WIDE;
}

/* The recorder drops frames while the flag is set, so there is never a younger block. */
bool mic_port_block(struct mic_block *b) {
	*b = (struct mic_block){.at = port.buffer};
	return hal_dsp_flags() & port.flag;
}

void mic_port_taken(void) {
	hal_dsp_flags_clear(port.flag);
}

int mic_port_hold(void) {
	return dsp_power_hold();
}

void mic_port_release(void) {
	dsp_power_release();
}

int mic_port_route(unsigned int rate, enum audio_output input) {
	const struct audio_route_config cfg = {
	        .output = input, .rate = rate, .channels = 1, .step = 2};
	return audio_route_open(AUDIO_ROUTE_RECORD, &cfg);
}

int mic_port_start(void) {
	return vm_command(VM_PCM_REC);
}

void mic_port_stop(bool command) {
	if (command)
		vm_command(0);
	mic_port_taken();
	audio_route_close(AUDIO_ROUTE_RECORD);
}
