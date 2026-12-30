/* SPDX-License-Identifier: MIT */
/* The vorbisdec library's other entry point, for a demuxer that supplies individual packets.
   The export name versions this private interface. Each open owns a separate decoder. */
#pragma once

#include <stdint.h>

struct dec_vorbis_stream;

struct dec_vorbis_packets {
	/* Xiph-laced headers. Returns NULL for invalid headers or allocation failure. */
	struct dec_vorbis_stream *(*open)(
	        const uint8_t *data, int bytes, int *channels, uint32_t *rate);
	/* Submit one packet, returning the number of frames to read or a negative error. */
	int (*submit)(struct dec_vorbis_stream *s, const uint8_t *data, int bytes);
	/* Read up to frames interleaved 16-bit frames, in Vorbis channel order. */
	int (*read)(struct dec_vorbis_stream *s, int16_t *pcm, int frames);
	void (*flush)(struct dec_vorbis_stream *s);
	void (*close)(struct dec_vorbis_stream *s);
};

extern const struct dec_vorbis_packets dec_vorbis_packets_v1;
