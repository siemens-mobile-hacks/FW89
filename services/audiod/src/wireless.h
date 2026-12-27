/* SPDX-License-Identifier: MIT */
/*
 * A Bluetooth headset or a PC as audiod's output, the same on every phone: the sink's rate, its sound
 * sent ahead of time (lead.h), AAC frames passed on as they are, the gain and the log line. out_dsp.c
 * and out_sgold.c have the phone's own outputs, and what a DSP can do for a sink. The output thread
 * calls these, except the sink's rate and limit, the gain, wireless_local() and wireless_ahead_ms().
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audiod/decoder.h"
#include "player.h"

#ifdef FW89_BLUETOOTH
/* player_out_ops of the same names: the ringing's sound goes past the sink. */
void wireless_local(void *ctx, bool on);
unsigned wireless_rate(void);
unsigned wireless_aac_limit(void);
uint16_t wireless_gain(unsigned level, uint16_t trim);
/* The same for the last level: an acknowledgement can move attenuation to the sink between two
 * changes of the volume. */
uint16_t wireless_gain_now(void);

/* The output starts at RATE: 1 to the sink, 0 to the phone's own as there is none, -EINVAL if the
 * sink has another rate. */
int wireless_start(unsigned rate, bool live);
/* player_out_ops.wireless_start: only to the sink, -ENOTCONN without one of that rate. */
int wireless_start_only(void *ctx, unsigned rate);
void wireless_stop(void);
/* The rate of the sink the output was started on, 0: the phone's own output. */
unsigned wireless_on(void);
/* The next start goes on with the same sound, from other hands. */
void wireless_goes_on(void);

size_t wireless_block(void);
bool wireless_full(void);
uint32_t wireless_ahead_ms(void);
int wireless_write(const int16_t *s, size_t n);
/* SBC subbands instead of samples. */
int wireless_write_bands(const int16_t *s, size_t n);
/* player_out_ops.history. */
void wireless_history(void *ctx, const int16_t *pcm);

/* Whether the sink takes a track's AAC frames as they are, from now to wireless_aac_end(). */
bool wireless_aac_start(void);
bool wireless_aac(void);
int wireless_write_aac(const struct dec_direct_granule *g);
void wireless_aac_end(void);

void wireless_report(const struct player_levels *lv);
/* Time a DSP took for the sink, for the report. */
void wireless_dsp_time(uint64_t ns);
uint64_t wireless_now(void);
#else
/* The SGOLD RAM image. */
static inline int wireless_start(unsigned rate, bool live) {
	(void)rate, (void)live;
	return 0;
}

static inline unsigned wireless_on(void) {
	return 0;
}

static inline size_t wireless_block(void) {
	return 0;
}

static inline int wireless_write(const int16_t *s, size_t n) {
	(void)s, (void)n;
	return -1;
}

static inline void wireless_stop(void) {
}

static inline void wireless_report(const struct player_levels *lv) {
	(void)lv;
}
#endif
