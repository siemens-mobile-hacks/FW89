/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool speaker_open(void);
void speaker_reset(void);
void speaker_idle(void);
bool speaker_streaming(void);
int speaker_command(const uint8_t *p, size_t n, uint8_t out[20], bool media);
void speaker_packet(const uint8_t *p, size_t n);
unsigned speaker_rate(void);
/* Drops the sound of a stream that stays open, until its player goes on. */
void speaker_hold(void);
void speaker_resume(void);
