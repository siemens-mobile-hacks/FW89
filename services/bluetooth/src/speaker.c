/* SPDX-License-Identifier: MIT */
/* AVDTP acceptor and A2DP SBC sink. Only the controller worker touches the decoder. */
#include "speaker.h"
#include "link.h"
#include "remote.h"
#include "sbc_encoder.h"
#include <bluetooth/audio.h>
#include <errno.h>
#include <stdatomic.h>
#include <string.h>

enum {
	IDLE,
	CONFIGURED,
	OPEN,
	STREAMING
};
enum {
	SEID = 1 << 2,
	MAX_POOL = 53,
	/* A2DP's middle quality. A joint stereo stream of 53 is nearly all that the SGOLD phones' UART
	 * carries, and broke off; the bands it is finer in aren't heard at 16 kHz. */
	MONO_POOL = 35
};
static const uint8_t caps[] = {1, 0, 7, 6, 0, 0, 0x3f, 0xff, 2, MAX_POOL};
static struct {
	unsigned state;
	bool held;
	uint8_t config[4];
	sbc_t decoder;
} sink;
static atomic_uint rate;
static int (*output)(unsigned, unsigned, const int16_t *, size_t);
static bool mono_output;

static uint8_t max_pool(void) {
	return mono_output ? MONO_POOL : MAX_POOL;
}

void bt_speaker_handler(int (*write)(unsigned, unsigned, const int16_t *, size_t), bool mono) {
	output = write;
	mono_output = mono;
}

unsigned speaker_rate(void) {
	return atomic_load(&rate);
}

bool speaker_open(void) {
	return sink.state >= OPEN;
}

bool speaker_streaming(void) {
	return sink.state == STREAMING;
}

/* A sender may stop sending packets without suspending the stream. Release
 * audiod while idle, leaving the transport ready for the next packet. */
void speaker_idle(void) {
	if (speaker_streaming()) {
		output(0, 0, NULL, 0);
		sbc_reset(&sink.decoder);
		remote_stream(false);
	}
}

static void suspend(void) {
	speaker_idle();
	sink.state = OPEN;
	sink.held = false;
}

void speaker_hold(void) {
	if (speaker_streaming()) {
		suspend();
		sink.held = true;
	}
}

void speaker_resume(void) {
	if (sink.held) {
		sink.held = false;
		sink.state = STREAMING;
	}
}

void speaker_reset(void) {
	speaker_idle();
	sink.state = IDLE;
	sink.held = false;
	atomic_store(&rate, 0);
}

static bool one(unsigned bits) {
	return bits && !(bits & (bits - 1));
}

static bool configure(const uint8_t *cfg) {
	if (!one(cfg[0] & 0xf0) || (cfg[0] & 0xc0) || !one(cfg[0] & 15) || !one(cfg[1] & 0xf0) ||
	        !one(cfg[1] & 12) || !one(cfg[1] & 3) || cfg[2] < 2 || cfg[2] > cfg[3] ||
	        cfg[3] > max_pool())
		return false;
	memcpy(sink.config, cfg, 4);
	atomic_store(&rate, cfg[0] & 0x10 ? 48000 : 44100);
	return true;
}

int speaker_command(const uint8_t *p, size_t n, uint8_t out[20], bool media) {
	if (n < 2 || (p[0] & 15))
		return -EPROTO;
	out[0] = p[0] | 2;
	out[1] = p[1];
	unsigned error = 0x31;     /* bad state */
	if (p[1] == 1 && n == 2) { /* Discover */
		out[2] = SEID | (sink.state != IDLE ? 2 : 0);
		out[3] = 8; /* audio sink */
		return 4;
	}
	if (n < 3 || p[2] != SEID)
		error = 0x12;
	else if ((p[1] == 2 || p[1] == 12 || (p[1] == 4 && sink.state != IDLE)) && n == 3) {
		memcpy(out + 2, caps, sizeof(caps));
		out[1 + sizeof(caps)] = max_pool();
		if (p[1] == 4)
			memcpy(out + 8, sink.config, 4);
		return 2 + sizeof(caps);
	} else if (p[1] == 3 && sink.state == IDLE) { /* SetConfiguration */
		if (n == 14 && p[3] >= 4 && p[3] < 252 && !(p[3] & 3) && !memcmp(p + 4, caps, 6) &&
		        configure(p + 10)) {
			sink.state = CONFIGURED;
			return 2;
		}
		error = 0x29;
	} else if (p[1] == 5 && sink.state == OPEN) { /* Reconfigure */
		if (n == 11 && !memcmp(p + 3, caps + 2, 4) && configure(p + 7))
			return 2;
		error = 0x29;
	} else if (n == 3) {
		if (p[1] == 6 && sink.state == CONFIGURED) {
			sink.state = OPEN;
			return 2;
		}
		if (p[1] == 7 && media && sink.state == OPEN && output) {
			sbc_reset(&sink.decoder);
			sink.held = false;
			sink.state = STREAMING;
			bt_link_update(BT_CONNECTED, NULL);
			return 2;
		}
		if (p[1] == 9 && speaker_open()) {
			suspend();
			return 2;
		}
		if ((p[1] == 8 && speaker_open()) || p[1] == 10) {
			speaker_reset();
			bt_link_update(BT_CONFIGURING, NULL);
			return 2;
		}
	}
	out[0] |= 1;
	unsigned i = 2;
	if (p[1] == 3 || p[1] == 5)
		out[i++] = 7;
	if (p[1] == 7 || p[1] == 9)
		out[i++] = n >= 3 ? p[2] : 0;
	out[i++] = error;
	return i;
}

/* Convert the SBC frame header to the A2DP codec fields. Bitpool may vary per frame. */
static unsigned frame_size(const uint8_t *p, size_t n) {
	struct sbc_frame f;
	if (n < SBC_PROBE_SIZE || sbc_probe(p, &f) || f.msbc)
		return 0;
	unsigned format = (0x80 >> f.freq) | (8 >> f.mode);
	unsigned encoding = (0x100 >> (f.nblocks / 4)) | (f.nsubbands == 8 ? 4 : 8) |
	                    (f.bam == SBC_BAM_LOUDNESS ? 1 : 2);
	if (format != sink.config[0] || encoding != sink.config[1] || f.bitpool < sink.config[2] ||
	        f.bitpool > sink.config[3])
		return 0;
	return sbc_get_frame_size(&f);
}

void speaker_packet(const uint8_t *p, size_t n) {
	if (sink.state != STREAMING || n < 13 || (p[0] >> 6) != 2)
		return;
	size_t pos = 12 + 4 * (p[0] & 15);
	if (p[0] & 0x20) {
		unsigned pad = p[n - 1];
		if (!pad || pad >= n)
			return;
		n -= pad;
	}
	if (p[0] & 0x10) {
		if (pos + 4 > n)
			return;
		pos += 4 + 4 * ((p[pos + 2] << 8) | p[pos + 3]);
	}
	/* Every negotiated frame fits the receive MTU. Drop fragmented or incomplete packets. */
	if (pos >= n || !p[pos] || p[pos] > 15)
		return;
	unsigned count = p[pos++], sizes[15];
	size_t end = pos;
	for (unsigned i = 0; i < count; i++) {
		sizes[i] = frame_size(p + end, n - end);
		if (!sizes[i] || sizes[i] > n - end)
			return;
		end += sizes[i];
	}
	if (end != n)
		return;
	for (unsigned i = 0; i < count; i++) {
		struct sbc_frame f;
		int16_t pcm[2 * SBC_MAX_SAMPLES];
		bool half = mono_output && sink.config[1] & 4;
		if (half ? bt_sbc_decode_half(&sink.decoder, p + pos, sizes[i], &f, pcm)
		         : sbc_decode(&sink.decoder, p + pos, sizes[i], &f, pcm, 2, pcm + 1, 2))
			return;
		pos += sizes[i];
		unsigned frames = f.nblocks * f.nsubbands;
		if (!half && f.mode == SBC_MODE_MONO)
			for (unsigned j = 0; j < frames; j++)
				pcm[2 * j + 1] = pcm[2 * j];
		int rc = half ? output(speaker_rate() / 2, 1, pcm, frames / 2)
		              : output(speaker_rate(), 2, pcm, frames);
		if (rc && rc != -EAGAIN) {
			/* A call or another player has taken the output. Wait for a new Start, or until
			 * the sender's player goes on. */
			remote_outdone();
			speaker_hold();
			return;
		}
		remote_stream(true);
	}
}
