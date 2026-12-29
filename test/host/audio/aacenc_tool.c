/* SPDX-License-Identifier: MIT */
/* services/audiod/encoder on the host: raw signed 16-bit PCM in, ADTS out (for FFmpeg), with the
   heap peak.
     aacenc_tool IN.raw RATE CHANNELS BITRATE OUT.aac [PEAK ... | --fixed BPS | --gain Q15]
   Each optional peak holds for one second, the last until the end. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audiod/aacenc.h"
#ifdef FW89_HELIX
#include "audiod/helix.h"
#endif
#include "memcount.h"

static void adts(uint8_t *h, const uint8_t asc[2], size_t len) {
	unsigned index = (asc[0] & 7u) << 1 | asc[1] >> 7, channels = asc[1] >> 3 & 15u;
	size_t n = len + 7;
	h[0] = 0xFF;
	h[1] = 0xF1;
	h[2] = (uint8_t)(1u << 6 | index << 2 | channels >> 2);
	h[3] = (uint8_t)((channels & 3u) << 6 | (unsigned)(n >> 11));
	h[4] = (uint8_t)(n >> 3);
	h[5] = (uint8_t)((n & 7u) << 5 | 0x1F);
	h[6] = 0xFC;
}

int main(int argc, char **argv) {
	if (argc < 6) {
		fprintf(stderr, "usage: aacenc_tool IN.raw RATE CHANNELS BPS OUT.aac "
		        "[PEAK ... | --fixed BPS | --gain Q15]\n");
		return 2;
	}
	unsigned rate = (unsigned)atoi(argv[2]), channels = (unsigned)atoi(argv[3]);
	FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[5], "wb");
	if (!in || !out)
		return 1;
	memcount_reset_peak();
	struct aacenc *e = aacenc_open(rate, channels, (unsigned)atoi(argv[4]));
	if (!e) {
		fprintf(stderr, "aacenc_tool: open failed\n");
		return 1;
	}
	uint8_t asc[2], au[2 * AACENC_FRAME_MAX + 7];
	aacenc_config(e, asc);
	int16_t pcm[2 * AACENC_FRAME];
	unsigned frames = 0;
	unsigned frame_limit = 0;
	bool fixed = argc == 8 && !strcmp(argv[6], "--fixed");
	bool adjust = argc == 8 && !strcmp(argv[6], "--gain");
#ifdef FW89_HELIX
	struct aac_gain *volume = NULL;
#else
	if (adjust)
		return 2;
#endif
	if (fixed) {
		frame_limit = 651;
		if (!aacenc_limit(e, frame_limit, (unsigned)atoi(argv[7]))) {
			aacenc_close(e);
			return 1;
		}
	}
	size_t bytes = 0;
	for (;;) {
		size_t got = fread(pcm, 2 * channels, AACENC_FRAME, in);
		if (!got)
			break;
		for (size_t i = got * channels; i < AACENC_FRAME * channels; i++)
			pcm[i] = 0;
		unsigned arg = 6 + frames * AACENC_FRAME / rate;
		if (!fixed && !adjust && arg < (unsigned)argc && (unsigned)atoi(argv[arg]) != frame_limit) {
			frame_limit = (unsigned)atoi(argv[arg]);
			if (!aacenc_limit(e, frame_limit, 0)) {
				fprintf(stderr, "aacenc_tool: unsupported frame size %u\n", frame_limit);
				aacenc_close(e);
				return 1;
			}
		}
		long n = aacenc_frame(e, pcm, au + 7, sizeof(au) - 7);
		if (n < 0 || (frame_limit && (unsigned long)n > frame_limit)) {
			fprintf(stderr, "aacenc_tool: frame %u: %ld\n", frames, n);
			aacenc_close(e);
			return 1;
		}
		if (n) {
#ifdef FW89_HELIX
			if (adjust) {
				const uint8_t *payload = au + 7;
				n = aac_gain_apply(&volume, rate, (uint16_t)atoi(argv[7]), &payload, n);
				if (!n)
					return 1;
				if (payload != au + 7)
					memcpy(au + 7, payload, n);
			}
#endif
			adts(au, asc, (size_t)n);
			fwrite(au, 1, (size_t)n + 7, out);
			bytes += (size_t)n;
		}
		frames++;
	}
	size_t peak = memcount_peak();
#ifdef FW89_HELIX
	free(volume);
#endif
	aacenc_close(e);
	fclose(in);
	fclose(out);
	printf("aacenc_tool: %u frames, %zu bytes, config %02x%02x, heap peak %zu, left %zu\n", frames,
	        bytes, asc[0], asc[1], peak, memcount_current());
	return memcount_current() ? 1 : 0;
}
