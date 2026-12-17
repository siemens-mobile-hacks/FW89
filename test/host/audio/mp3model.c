/* SPDX-License-Identifier: MIT */
/* Stands in for the DSP of mp3-dsp (doc/mp3-dsp.md): mp3_synth_run() with its own state, which
 * dsp/mp3/synth.asm matches word for word, and the driver's reset and cookie handling. */
#include <stdint.h>

#include <audiod/decoder.h>
#include <audiod/mp3_dsp.h>
#include <audiod/mp3_synth.h>

static struct mp3_synth dsp;
static unsigned count, dequant, refuse, serial;

static int granule(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned *cookie) {
	(void)samples;
	if (refuse && (count + 1) % refuse == 0) {
		count++;
		return -1;
	}
	count++;
	if (job[MP3_JOB_FLAGS] & MP3_JOB_DEQUANT)
		dequant++;
	if (*cookie != serial || !serial) {
		job[MP3_JOB_FLAGS] |= MP3_JOB_RESET;
		*cookie = ++serial;
	}
	return mp3_synth_run(&dsp, job, words, pcm) < 0 ? -1 : 0;
}

void mp3model_init(unsigned refuse_every) {
	refuse = refuse_every;
	dec_mp3_dsp_init(granule);
	dec_register(&dec_backend_mp3_dsp);
}

unsigned mp3model_count(void) {
	return count;
}

unsigned mp3model_dequant(void) {
	return dequant;
}
