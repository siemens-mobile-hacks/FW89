/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/audio.h>
#include <nj2me/nj.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

enum action {
	NONE,
	SAVE,
	LOAD
};
struct game {
	struct arm_loop *blocks;
	bool tools;
	nj_vm *parked;
	nj_u4 offsets[1024], count, index, length;
	nj_u1 *baseline;
	unsigned tool;
	nj_bt_local local;
	nj_bt_device peer[8];
	int peers;
	unsigned mv;
	bool scan, bluetooth;
	nj_u4 last_scan, last_update;
	fw89_audio_stream *feed;
	int rate, channels, tone_idx, tone_count;
	nj_u4 next_tone;
	nj_audio_tone *tones;
	bool network;
	struct connection *sockets;
	pthread_mutex_t mutex;
	bool stop, done, failed, paused, dirty, cheats, restore;
	enum action action;
	int screen_w, screen_h;
	int vibration, width, height, speed, fps, heap, device, midlet;
	char path[512], font[512], root[64], result[80], notice[48];
	uint16_t *pixels, *frame;
	nj_event keys[32];
	unsigned head, tail;
};
void *nano_worker(void *arg);
void nano_release(struct game *g);
void nano_network(nj_port *port);
void nano_disconnect(struct game *g);
nj_u4 nano_ms(void *arg);
void nano_audio(nj_port *port);
void nano_audio_tick(struct game *g, nj_u4 now);
void nano_audio_end(struct game *g);
void nano_update(struct game *g);
void nano_device(nj_port *port);
