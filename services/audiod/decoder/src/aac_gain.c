/* SPDX-License-Identifier: MIT */
/* AAC-LC stereo volume for a headset without AVRCP absolute volume. */
#include "audiod/helix.h"

#include <stdlib.h>
#include <string.h>
#include <libhelix-aac/aacdec.h>
#include <libhelix-aac/coder.h>

struct aac_gain {
	PSInfoBase psi;
	uint8_t raw[1536 + 4];
};

/* One global_gain unit scales amplitude by 2^(1/4). Round at the four
 * half steps in the upper octave of the Q15 volume curve. */
static unsigned attenuation(unsigned gain) {
	unsigned n = 0;
	while (gain < 16384) {
		gain *= 2;
		n += 4;
	}
	return n + (gain < 30048) + (gain < 25268) + (gain < 21247) + (gain < 17867);
}

/* The first field in each individual_channel_stream is global_gain. Helix
 * walks the variable-length sections and spectrum to find the next field.
 * No dequantization, stereo processing or synthesis is needed. */
static bool channel(AACDecInfo *d, unsigned ch, unsigned steps, unsigned char **p, int *off,
        int *left) {
	uint8_t *at = *p;
	unsigned shift = 8 - *off;
	if (*left < 16 || DecodeNoiselessData(d, p, off, left, ch) || *left < 8)
		return false;
	PSInfoBase *psi = d->psInfoBase;
	const ICSInfo *ics = &psi->icsInfo[psi->commonWin ? 0 : ch];
	unsigned bands = ics->maxSFB * ics->numWinGroup;
	if (bands > MAX_SF_BANDS || psi->gainControlInfo[ch].gainControlDataPresent ||
	        psi->pulseInfo[ch].pulseDataPresent)
		return false;
	bool active = false;
	for (unsigned i = 0; i < bands; i++) {
		unsigned book = psi->sfbCodeBook[ch][i];
		if (!book || book >= 14) /* zero or intensity relative to the other channel */
			continue;
		/* Spectral scale factors start at zero, noise energy at -100. */
		int sf = psi->scaleFactors[ch][i] + (book == 13 ? 100 : 0);
		if (book == 12 || sf < (int)steps || sf > 255)
			return false;
		active = true;
	}
	if (active) {
		unsigned word = (at[0] << 8) | at[1];
		if (((word >> shift) & 255) < steps)
			return false;
		word -= steps << shift;
		at[0] = word >> 8;
		at[1] = word;
	}
	return true;
}

size_t aac_gain_apply(struct aac_gain **ctx, unsigned rate, uint16_t gain,
        const uint8_t **data, size_t bytes) {
	if (!bytes || bytes > 1536 || (rate != 44100 && rate != 48000) || gain > 32768)
		return 0;
	if (!gain) {
		/* One common-window channel pair with no bands, followed by ID_END. */
		static const uint8_t mute[] = {0x21, 0, 0, 0, 0, 0x1c};
		*data = mute;
		return sizeof(mute);
	}
	unsigned steps = attenuation(gain);
	if (!steps)
		return bytes;
	if (!*ctx && !(*ctx = calloc(1, sizeof(**ctx))))
		return 0;
	struct aac_gain *s = *ctx;
	s->psi.sampRateIdx = rate == 44100 ? 4 : 3;
	AACDecInfo d = {.psInfoBase = &s->psi, .currBlockID = AAC_ID_INVALID};
	memcpy(s->raw, *data, bytes);
	memset(s->raw + bytes, 0, 4);
	unsigned char *p = s->raw;
	/* Include one guard byte for the reader when starting mid-byte.
	 * Every field, including ID_END, must still finish before it. */
	int off = 0, left = (bytes + 1) * 8;
	bool pair = false;
	while (left >= 11) {
		unsigned id = ((p[0] << 8) | p[1]) >> (13 - off) & 7;
		if (id == AAC_ID_END) {
			if (!pair || left > 18)
				return 0;
			*data = s->raw;
			return bytes;
		}
		if ((id != AAC_ID_CPE && id != AAC_ID_FIL) ||
		        DecodeNextElement(&d, &p, &off, &left) || left < 8)
			return 0;
		if (id == AAC_ID_FIL) {
			if (d.fillCount && (d.fillBuf[0] >> 4) >= 11)
				return 0; /* dynamic range or enhanced AAC */
			continue;
		}
		if (pair || (s->psi.commonWin && s->psi.msMaskPresent == 3) ||
		        !channel(&d, 0, steps, &p, &off, &left) ||
		        !channel(&d, 1, steps, &p, &off, &left))
			return 0;
		pair = true;
	}
	return 0;
}
